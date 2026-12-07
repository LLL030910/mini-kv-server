#include "tcp_connection.h"
#include "io_utils.h"
#include <iostream>
#include <stdexcept>
#include <sys/socket.h>
#include <unistd.h>

TcpConnection::TcpConnection(EventLoop &loop, UniqueFd fd)
    : loop_(loop), fd_(std::move(fd)), channel_(fd_.get()) {
    if (fd_.get() < 0) {
        throw std::invalid_argument("invalid connection fd");
    }
    set_nonblocking(fd_.get());
}

TcpConnection::~TcpConnection() { stop(); }

void TcpConnection::start() {
    if (closed_)
        throw std::logic_error("connection already closed");
    if (started_)
        return;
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
    if (!started_)
        return;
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
    if (closed_)
        return;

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
    if (closed_)
        return;

    char buf[4096];
    while (true) {
        // 1: 调用 recv
        ssize_t n = recv(fd_.get(), buf, sizeof(buf), 0);

        // 2: n > 0
        if (n > 0) {
            input_buffer_.append(buf, static_cast<std::size_t>(n));
            // 读取成功后继续读取，直到EAGAIN
            continue;
        }
        // 3: n == 0 设置 peer_eof = true
        else if (n == 0) {
            peer_eof_ = true;
            break;
        } else {
            // 4: EINTR 则 continue
            if (errno == EINTR)
                continue;
            // 5: EAGAIN 或 EWOULDBLOCK
            else if (errno == EAGAIN || errno == EWOULDBLOCK)
                break;
            // 6: 其他错误  打印错误信息
            else {
                std::cerr << "Client " << fd_.get() << " recv error: "
                          << std::generic_category().message(errno) << '\n';
                handle_close();
                return;
            }
        }
    }

    // 缓冲区中有数据，并且设置了业务回调
    if (!input_buffer_.empty() && message_callback_) {
        message_callback_(*this, input_buffer_);
    }
    // 在message_callback_中可能调用send,发送失败可能调用handle_close
    if (closed_)
        return;
    if (peer_eof_) {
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
}

void TcpConnection::handle_write() {
    // std::cerr << "[handle_write] enter, pending="
    //           << output_buffer_.readable_bytes() << '\n';
    if (closed_)
        return;

    while (!output_buffer_.empty()) {

        // 1：使用 send() 发送 output_buffer
        // 使用 peek()、readable_bytes()
        // flags 使用 MSG_NOSIGNAL
        ssize_t n = ::send(fd_.get(), output_buffer_.peek(),
                           output_buffer_.readable_bytes(), MSG_NOSIGNAL);

        // 2：如果 n > 0
        // 使用 retrieve(n) 移除成功发送的数据
        // 继续尝试发送
        if (n > 0) {
            output_buffer_.retrieve(static_cast<size_t>(n));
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
            if (errno == EINTR)
                continue;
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
        // std::cerr << "[handle_write] buffer empty, peer_eof=" << peer_eof_
        //           << '\n';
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

void TcpConnection::send(const std::string &data) {
    if (data.empty())
        return;

    if (!started_)
        throw std::logic_error("tcp connection not started");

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
        output_buffer_.append(data.data() + written, data.size() - written);

        // 3. 开启 EPOLLOUT
        if (!channel_.is_writing()) {
            channel_.enable_writing();
            loop_.update_channel(channel_);
        }
    }
}

std::size_t TcpConnection::pending_output_bytes() const {
    return output_buffer_.readable_bytes();
}
