#include "io_utils.h"
#include "tcp_server.h"

#include <cassert>
#include <cerrno>
#include <iostream>
#include <poll.h>
#include <system_error>

#include "client.h"
#include <sys/socket.h>
#include <unordered_map>
#include <vector>

#include "command_handler.h"
#include "kv_store.h"

void process_input(Client &client, KVStore &store, const char *data,
                   std::size_t len) {

    // 1：将本次接收的数据追加到 input_buffer
    client.input_buffer.append(data, len);

    while (true) {

        // 2：尝试提取一条完整命令
        auto command = client.input_buffer.retrieve_line();

        // 3：如果没有完整命令，退出循环
        if (!command.has_value())
            break;

        // 4：调用 handle_command，生成响应
        std::string response = handle_command(store, command.value());

        // 5：将响应追加到 output_buffer
        client.output_buffer.append(response.data(), response.length());
    }
}

// true 连接正常，可以继续使用
// false 发生不可恢复的发送错误，需要关闭连接
bool handle_write(Client &client) {
    while (!client.output_buffer.empty()) {

        // 1：使用 send() 发送 output_buffer
        // 使用 peek()、readable_bytes()
        // flags 使用 MSG_NOSIGNAL
        std::size_t pending = client.output_buffer.readable_bytes();
        ssize_t n = send(client.fd.get(), client.output_buffer.peek(),
                         client.output_buffer.readable_bytes(), MSG_NOSIGNAL);

        // 2：如果 n > 0
        // 使用 retrieve(n) 移除成功发送的数据
        // 继续尝试发送
        if (n > 0) {
            if (static_cast<std::size_t>(n) < pending) {
                std::cout << "Client " << client.fd.get()
                          << " partial write: " << n << "/" << pending << '\n';
            }
            client.output_buffer.retrieve(static_cast<size_t>(n));
            continue;
        }

        // 3：如果 n == 0
        // 打印错误，返回 false
        if (n == 0) {
            std::cout << "send return zero\n";
            return false;
        }

        if (n == -1) {
            // 4：如果 errno == EINTR
            // 继续重试
            if (errno == EINTR)
                continue;
            // 5：如果 errno == EAGAIN
            // 或 EWOULDBLOCK
            // 返回 true，等待下一次 POLLOUT
            else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                std::cout << "Client " << client.fd.get()
                          << " send EAGAIN, remaining: "
                          << client.output_buffer.readable_bytes()
                          << " bytes\n";
                return true;
            }
            // 6：其他错误
            // 打印错误，返回 false
            std::cerr << "Client " << client.fd.get() << " send error: "
                      << std::generic_category().message(errno) << '\n';

            return false;
        }
    }

    return true;
}

int main() {
    TcpServer server(8080);
    server.start();

    set_nonblocking(server.listen_fd());

    KVStore store;
    std::unordered_map<int, Client> clients;
    std::vector<pollfd> poll_fds;

    while (true) {

        // 1. 清空 poll_fds
        poll_fds.clear();

        // 2. 添加监听 Socket
        poll_fds.push_back({server.listen_fd(), POLLIN, 0});

        // 3. 添加所有客户端 Socket
        for (const auto &[fd, client] : clients) {
            short events = 0;

            // 1：如果 peer_eof == false
            // 添加 POLLIN
            if (!client.peer_eof)
                events |= POLLIN;

            // 2：如果 output_buffer 不为空
            // 添加 POLLOUT
            if (!client.output_buffer.empty())
                events |= POLLOUT;

            poll_fds.push_back({fd, events, 0});
        }

        // 4. 调用 poll
        int ret = poll(poll_fds.data(), poll_fds.size(), -1);

        // 5. 处理 poll 返回 -1 的情况
        if (ret == -1) {
            if (errno == EINTR) {
                continue;
            }
            throw std::system_error(errno, std::generic_category(), "poll");
        }

        // 6. 遍历 poll_fds
        for (const auto &pfd : poll_fds) {
            // 7. 跳过没有事件的 Socket
            if (pfd.revents == 0)
                continue;

            if (pfd.fd == server.listen_fd()) {
                if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
                    throw std::runtime_error("Listen socket error");
                }
                if (pfd.revents & POLLIN) {
                    // 8. 处理监听 Socket 事件
                    // 复用之前的 accept 循环
                    // 将新连接保存到 clients
                    while (true) {
                        UniqueFd client = server.accept_connection();
                        if (client.get() == -1)
                            break;
                        set_nonblocking(client.get());

                        int fd = client.get();
                        clients.try_emplace(fd, std::move(client));
                    }
                }

            } else {
                // 9. 查找对应 Client
                auto it = clients.find(pfd.fd);

                if (it == clients.end())
                    continue;
                Client &client = it->second;

                if (pfd.revents & (POLLERR | POLLNVAL)) {
                    std::cerr << "Client " << pfd.fd << " poll error\n";
                    clients.erase(it);
                    continue;
                }

                // 10. 处理客户端事件
                // recv、打印数据、处理 EOF 和错误
                if (!client.peer_eof && (pfd.revents & (POLLIN | POLLHUP))) {
                    char buf[4096];

                    ssize_t n = recv(client.fd.get(), buf, sizeof(buf), 0);
                    // ：根据 n 的不同情况进行处理
                    if (n > 0) {
                        process_input(client, store, buf,
                                      static_cast<std::size_t>(n));

                    } else if (n == 0) {
                        // std::cout << "Client " << pfd.fd << "
                        // disconnected\n"; clients.erase(pfd.fd);
                        // continue;
                        // 设置 peer_eof = true，不要立即erase
                        client.peer_eof = true;

                    } else {
                        if (errno != EINTR && errno != EAGAIN &&
                            errno != EWOULDBLOCK) {

                            std::cerr << "Client " << pfd.fd << " recv error: "
                                      << std::generic_category().message(errno)
                                      << '\n';

                            clients.erase(pfd.fd);
                            continue;
                        }
                    }
                }

                if (pfd.revents & POLLOUT) {
                    // 1：调用 handle_write(client)
                    if (!handle_write(client)) {
                        // 2：如果返回 false
                        // 删除对应 Client
                        // continue
                        clients.erase(pfd.fd);
                        continue;
                    }
                }
                if (client.peer_eof && (pfd.revents & POLLHUP)) {
                    if (!client.output_buffer.empty()) {
                        handle_write(client);
                    }
                    clients.erase(it);
                    continue;
                }

                // 判断是否满足正常关闭条件
                if (client.peer_eof && client.output_buffer.empty()) {
                    clients.erase(pfd.fd);
                }
            }
        }
    }
}