#include "tcp_connection.h"

#include <sys/socket.h>
#include <unistd.h>

#include <iostream>
#include <stdexcept>

#include "io_utils.h"

TcpConnection::TcpConnection(EventLoop& loop, UniqueFd fd)
    : loop_(loop), fd_(std::move(fd)), channel_(fd_.get()) {
    if (fd_.get() < 0) {
        throw std::invalid_argument("invalid connection fd");
    }
    set_nonblocking(fd_.get());
}

TcpConnection::~TcpConnection() { stop(); }

void TcpConnection::start() {
    if (closed_) throw std::logic_error("connection already closed");
    if (started_) return;
    channel_.enable_reading();
    channel_.enable_et();

    channel_.set_read_callback([this]() { this->handle_read(); });
    channel_.set_write_callback([this]() { this->handle_write(); });
    channel_.set_close_callback([this]() { this->handle_close(); });
    channel_.set_error_callback([this]() { this->handle_close(); });

    loop_.add_channel(channel_);
    started_ = true;
}
void TcpConnection::stop() {
    if (!started_) return;
    loop_.remove_channel(channel_);
    started_ = false;
}

int TcpConnection::fd() const noexcept { return fd_.get(); }
bool TcpConnection::started() const noexcept { return started_; }
bool TcpConnection::closed() const noexcept { return closed_; }

void TcpConnection::set_message_callback(MessageCallback cb) {
    message_callback_ = std::move(cb);
}
void TcpConnection::set_close_callback(CloseCallback cb) {
    close_callback_ = std::move(cb);
}

void TcpConnection::handle_close() {
    // 1. 检查是否已经关闭，防止重复关闭
    if (closed_) return;

    // 2. 设置 closed_
    closed_ = true;

    // 3. 调用 stop()，移除 Channel
    stop();

    // 4. 通过 RAII 对象释放 socket
    fd_.reset();

    // 5. 执行 close_callback_，通知上层服务器
    if (close_callback_) {
        close_callback_(*this);
    }
}

void TcpConnection::handle_read() {
    // 如果收到 EOF 说明内核接收缓冲区已没有数据了
    if (closed_ || reading_paused_ || peer_eof_) return;

    char buf[64 * 1024];
    while (true) {
        // 1: 调用 recv
        ssize_t n = recv(fd_.get(), buf, sizeof(buf), 0);

        // 2: n > 0
        if (n > 0) {
            // 2.1 将 n 转换为 std::size_t 类型
            std::size_t received = static_cast<std::size_t>(n);

            // 2.2 获取当前输入缓冲区积压量
            std::size_t pending = pending_input_bytes();

            // 2.3 判断追加后是否会超过输入缓冲区硬上限
            if (pending > kMaxInputBufferSize ||
                received > kMaxInputBufferSize - pending) {
                // 2.4 如果超过上限
#ifndef NDEBUG
                std::cout << "[handle_read] input buffer limit exceeded"
                          << " pending=" << pending << " received=" << received
                          << std::endl;
#endif
                handle_close();
                return;
            }
            // 2.5 如果没有超过上限，将数据追加到 input_buffer_
            input_buffer_.append(buf, received);

            // 2.6 如果设置了 message_callback_  立即调用业务回调
            if (message_callback_) {
                message_callback_(*this, input_buffer_);
            }

            // 2.7 检查业务回调是否导致连接关闭
            if (closed_) return;

            // 2.8 检查业务回调是否触发输出背压
            if (reading_paused_) return;

            // 2.9 继续读取, 直到EAGAIN
            continue;
        }
        // 3: n == 0 设置 peer_eof = true
        else if (n == 0) {
            peer_eof_ = true;
            break;
        } else {
            // 4: EINTR 则 continue
            if (errno == EINTR) continue;
            // 5: EAGAIN 或 EWOULDBLOCK
            else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return;
            }
            // 6: 其他错误  打印错误信息
            else {
                std::cerr << "Client " << fd_.get() << " recv error: "
                          << std::generic_category().message(errno) << '\n';
                handle_close();
                return;
            }
        }
    }

    // 在message_callback_中可能调用send,发送失败可能调用handle_close
    if (closed_) return;

    // 只有收到 EOF 才会执行到这里
    // 禁止继续监听读事件
    channel_.disable_reading();

    if (!output_buffer_.empty()) {
        // 还有响应数据，继续等待 EPOLLOUT
        loop_.update_channel(channel_);
    } else {
        // 没有待发送数据，可以关闭连接
        handle_close();
    }
}

void TcpConnection::handle_write() {
    if (closed_) return;

    while (!output_buffer_.empty()) {
        // 1：使用 send() 发送 output_buffer
        // 使用 peek()、readable_bytes()
        // flags 使用 MSG_NOSIGNAL
        ssize_t n = ::send(fd_.get(), output_buffer_.peek(),
                           output_buffer_.readable_bytes(), MSG_NOSIGNAL);

        // 2：如果 n > 0 使用 retrieve(n) 移除成功发送的数据
        if (n > 0) {
            // 2.1 消费已经成功发送的数据
            output_buffer_.retrieve(static_cast<size_t>(n));

            // 2.2 判断是否满足低水位恢复条件
            if (reading_paused_ && pending_output_bytes() <= kLowWaterMark) {
                // 2.3 恢复读取
                resume_reading();

                // 2.4 判断是否已经成功解除暂停状态
                // 2.5 判断 input_buffer_ 中是否还有数据
                // 2.6 判断是否设置了 message_callback_
                if (!reading_paused_ && !input_buffer_.empty() &&
                    message_callback_) {
                    // 2.7 主动调用 message_callback_
                    message_callback_(*this, input_buffer_);
                }

                // 8. 回调结束后检查连接是否已经关闭 (可能在回调中关闭连接)
                if (closed_) return;
            }

            continue;
        }

        // 3：如果 n == 0
        if (n == 0) {
            std::cout << "send return zero\n";
            handle_close();
            return;
        }

        if (n == -1) {
            // 4：如果 errno == EINTR
            // 继续重试
            if (errno == EINTR) continue;
            // 5：如果 errno == EAGAIN 或 EWOULDBLOCK
            // 等待下一次 POLLOUT
            else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                // std::cerr << "[handle_write] EAGAIN, pending="
                //           << output_buffer_.readable_bytes() << '\n';
                return;
            }
            // 6：其他错误
            // 打印错误，返回
            std::cerr << "Client " << fd_.get() << " send error: "
                      << std::generic_category().message(errno) << '\n';
            handle_close();
            return;
        }
    }
    if (output_buffer_.empty()) {
        if (peer_eof_) {
            handle_close();
            return;
        }

        if (channel_.is_writing()) {
            channel_.disable_writing();
            loop_.update_channel(channel_);
        }
    }
}

void TcpConnection::send(const std::string& data) {
    if (data.empty()) return;

    if (!started_) throw std::logic_error("tcp connection not started");

    std::size_t written = 0;

    // 1. 没有积压数据时，尝试立即发送
    if (output_buffer_.empty()) {
        while (true) {
            ssize_t n =
                ::send(fd_.get(), data.data(), data.size(), MSG_NOSIGNAL);

            if (n > 0) {
                written = static_cast<std::size_t>(n);
                break;
            }

            if (n == 0) {
                // 本次没有发送进展
                handle_close();
                return;
            }

            if (errno == EINTR) {
                continue;
            }

            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }

            std::cerr << "Client " << fd_.get() << " send error: "
                      << std::generic_category().message(errno) << '\n';

            handle_close();
            return;
        }
    }

    // 2. 保存所有尚未发送的数据
    if (written < data.size()) {
        // 2.1 计算本次需要追加的数据量 remaining
        std::size_t remaining = data.size() - written;

        // 2.2 获取当前已经积压的数据量 pending
        std::size_t pending = pending_output_bytes();

        // 2.3 判断追加后是否会超过硬上限
        if (pending > kMaxOutputBufferSize ||
            remaining > kMaxOutputBufferSize - pending) {
            // 2.4 如果超过上限
            //     打印提示信息
            //     调用 handle_close()
#ifndef NDEBUG
            std::cout << "[send] pending byte size great than 8MB" << std::endl;
#endif
            this->handle_close();
            return;
        } else {
            // 2.5 如果没有超过上限
            //     将剩余数据追加到 output_buffer_
            output_buffer_.append(data.data() + written, remaining);
        }

        // 3. 开启 EPOLLOUT
        if (!channel_.is_writing()) {
            channel_.enable_writing();
            loop_.update_channel(channel_);
        }

        // 4. 检查是否达到高水位
        // 4.1 获取最新积压数据量
        pending = pending_output_bytes();
        // 4.2 如果达到或超过 kHighWaterMark
        if (pending >= kHighWaterMark) {
            // 4.3 调用 pause_reading()
            pause_reading();
        }
    }
}

std::size_t TcpConnection::pending_output_bytes() const {
    return output_buffer_.readable_bytes();
}

std::size_t TcpConnection::pending_input_bytes() const {
    return input_buffer_.readable_bytes();
}

void TcpConnection::pause_reading() {
    // 1. 如果连接已经关闭，直接返回
    if (closed()) return;

    // 2. 如果已经暂停读取，直接返回
    if (reading_paused_) return;

    // 3. 设置 reading_paused_ = true
    //    即使收到 EOF，也需要暂停业务处理
    reading_paused_ = true;

    // 4. 如果尚未收到 EOF
    if (!peer_eof_) {
        // 5. 调用 channel_.disable_reading()
        channel_.disable_reading();
        // 6. 调用 loop_.update_channel(channel_)
        loop_.update_channel(channel_);
    }

    // 7. Debug 模式下打印当前积压字节数
#ifndef NDEBUG
    std::cout << "[pause_reading] pending bytes: " << pending_output_bytes()
              << " peer_eof: " << peer_eof_ << std::endl;
#endif
}

bool TcpConnection::reading_paused() const noexcept {
    // 返回当前暂停状态
    return reading_paused_;
}

void TcpConnection::resume_reading() {
    // 1. 如果已经关闭，直接返回
    if (closed()) return;

    // 2. 如果当前没有暂停读取，直接返回
    if (!reading_paused_) return;

    // 3. 设置 reading_paused_ = false
    //    允许继续处理 input_buffer_ 中已有的数据
    reading_paused_ = false;

    // 4. 如果尚未收到 EOF
    if (!peer_eof_) {
        // 5. 重新开启 EPOLLIN
        channel_.enable_reading();
        // 6. 调用 loop_.update_channel(channel_)
        loop_.update_channel(channel_);
    }

    // 7. Debug 模式下打印当前积压数据量
#ifndef NDEBUG
    std::cout << "[resume_reading] pending bytes: " << pending_output_bytes()
              << " peer_eof: " << peer_eof_ << '\n';
#endif
}

void TcpConnection::close() {
    // 1. 检查当前线程是否为连接所属 EventLoop 线程
    loop_.assert_in_loop_thread();

    // 2. 调用 handle_close()
    handle_close();
}
