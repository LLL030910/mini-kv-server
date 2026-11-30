#include "client.h"
#include "command_handler.h"
#include "io_utils.h"
#include "kv_store.h"
#include "tcp_server.h"

#include <cerrno>
#include <iostream>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <system_error>
#include <unordered_map>

void add_event(int epfd, int fd, uint32_t events) {
    // 创建 epoll_event
    epoll_event ev{};
    // 设置 events 和 data.fd
    ev.events = events;
    ev.data.fd = fd;
    // 调用 EPOLL_CTL_ADD
    if (epoll_ctl(epfd, EPOLL_CTL_ADD, fd, &ev) == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_ctl ADD");
    }
}

void modify_event(int epfd, int fd, uint32_t events) {
    // 创建 epoll_event
    epoll_event ev{};
    // 设置 events 和 data.fd
    ev.events = events;
    ev.data.fd = fd;
    // 调用 EPOLL_CTL_MOD
    if (epoll_ctl(epfd, EPOLL_CTL_MOD, fd, &ev) == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_ctl MOD");
    }
}

void remove_event(int epfd, int fd) {
    // 调用 EPOLL_CTL_DEL
    if (epoll_ctl(epfd, EPOLL_CTL_DEL, fd, nullptr) == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_ctl DEL");
    }
}

std::uint32_t desired_events(const Client &client) {
    std::uint32_t events = 0;

    if (!client.peer_eof)
        events |= EPOLLIN;

    if (!client.output_buffer.empty())
        events |= EPOLLOUT;

    return events;
}

void update_events(int epfd, Client &client) {
    // 1: 调用 desired_events 计算期望事件
    uint32_t desired = desired_events(client);

    // 2:
    // 判断期望事件是否与 registered_events 一致
    // 一致则直接返回
    if (desired == client.registered_events)
        return;

    // 3:
    // 调用 modify_event
    modify_event(epfd, client.fd.get(), desired);

    // 4:
    // 更新 registered_events
    client.registered_events = desired;
}

void close_client(int epfd, int fd, std::unordered_map<int, Client> &clients) {
    auto it = clients.find(fd);
    if (it != clients.end()) {
        remove_event(epfd, fd);
        clients.erase(it);
        std::cout << "Client " << fd
                  << " disconnected, total clients: " << clients.size() << '\n';
    }
}

void handle_accept(int epfd, TcpServer &server,
                   std::unordered_map<int, Client> &clients) {
    while (true) {
        // 1: 调用 accept_connection()
        UniqueFd client_fd = server.accept_connection();
        // 2: 如果 fd 无效，break
        if (client_fd.get() == -1)
            break;
        // 3: 设置新客户端为非阻塞模式
        set_nonblocking(client_fd.get());

        // 4: 保存 fd 的整数值
        int fd = client_fd.get();

        // 5: 将 UniqueFd 移动到 clients 中
        auto [it, inserted] = clients.try_emplace(fd, std::move(client_fd));

        if (!inserted) {
            throw std::logic_error("Duplicate client fd");
        }

        // 6: 获取刚刚插入的 Client 对象
        auto &client = it->second;

        // 7: 调用 add_event，注册 EPOLLIN
        add_event(epfd, fd, EPOLLIN);

        // 8: 更新 Client 的 registered_events
        client.registered_events = EPOLLIN;

        // 9: 打印客户端连接日志
        std::cout << "New client connected: fd = " << fd << std::endl;
        std::cout << "Total clients: " << clients.size() << std::endl;
    }
}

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

bool handle_read(Client &client, KVStore &store) {
    char buf[4096];

    while (true) {
        // 1: 调用 recv
        ssize_t n = recv(client.fd.get(), buf, sizeof(buf), 0);
        // 2: n > 0
        // 调用 process_input
        // return true
        if (n > 0) {
            process_input(client, store, buf, static_cast<std::size_t>(n));
            // 读取一次成功后就返回事件循环
            return true;
        }
        // 3: n == 0
        // 设置 peer_eof = true
        // return true
        else if (n == 0) {
            client.peer_eof = true;
            return true;
        } else {
            // 4: EINTR 则 continue
            if (errno == EINTR)
                continue;
            // 5: EAGAIN 或 EWOULDBLOCK
            // return true
            else if (errno == EAGAIN || errno == EWOULDBLOCK)
                return true;
            // 6: 其他错误
            // 打印错误信息
            // return false
            else {
                std::cerr << "Client " << client.fd.get() << " recv error: "
                          << std::generic_category().message(errno) << '\n';
                return false;
            }
        }
    }
}

int main() {
    TcpServer server(8080);
    server.start();

    set_nonblocking(server.listen_fd());

    KVStore store;
    std::unordered_map<int, Client> clients;

    // 1:
    // 创建 epoll 实例
    // 错误检查
    // 使用 UniqueFd 管理 epfd
    int raw_epfd = epoll_create1(EPOLL_CLOEXEC);
    if (raw_epfd == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_create1");
    }
    UniqueFd epfd(raw_epfd);

    // 2:
    // 使用 add_event 注册监听 Socket
    // 监听 EPOLLIN
    add_event(epfd.get(), server.listen_fd(), EPOLLIN);

    constexpr int MAX_EVENTS = 64;
    epoll_event events[MAX_EVENTS];

    while (true) {
        // 3:
        // 调用 epoll_wait
        // timeout 设置为 -1
        int n = epoll_wait(epfd.get(), events, MAX_EVENTS, -1);

        // 4:
        // 如果返回 -1
        // EINTR 则 continue
        // 否则抛出异常
        if (n == -1) {
            if (errno == EINTR)
                continue;
            throw std::system_error(errno, std::generic_category(),
                                    "epoll_wait");
        }

        // 5:
        // 遍历返回的所有就绪事件
        for (int i = 0; i < n; i++) {
            int fd = events[i].data.fd;
            uint32_t revents = events[i].events;

            if (fd == server.listen_fd()) {
                // 判断 EPOLLERR | EPOLLHUP
                // 出现异常则抛出异常
                if (revents & (EPOLLERR | EPOLLHUP)) {
                    throw std::runtime_error("Listen socket error");
                }

                // 如果包含 EPOLLIN
                // 调用 handle_accept
                if (revents & EPOLLIN) {
                    handle_accept(epfd.get(), server, clients);
                }
                continue;
            } else {
                // 1. 查找对应 Client
                auto it = clients.find(fd);

                if (it == clients.end())
                    continue;

                Client &client = it->second;

                // 1. 异常挂断处理
                if (revents & (EPOLLERR | EPOLLHUP)) {
                    close_client(epfd.get(), fd, clients);
                    continue;
                }

                // 2. 读事件
                if ((revents & EPOLLIN) && !client.peer_eof) {
                    if (!handle_read(client, store)) {
                        close_client(epfd.get(), fd, clients);
                        continue;
                    }
                }

                // 3. 写事件
                if (revents & EPOLLOUT) {
                    if (!handle_write(client)) {
                        close_client(epfd.get(), fd, clients);
                        continue;
                    }
                }

                // 4. 正常关闭条件
                if (client.peer_eof && client.output_buffer.empty()) {
                    close_client(epfd.get(), fd, clients);
                    continue;
                }

                // 5. 动态更新监听事件
                update_events(epfd.get(), client);
            }
        }
    }
}