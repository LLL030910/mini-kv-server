#include "reactor_server.h"
#include <arpa/inet.h>
#include <cassert>
#include <filesystem>
#include <iostream>
#include <set>
#include <sys/socket.h>
#include <thread>

UniqueFd create_client(std::uint16_t port) {
    // 1：创建客户端 socket
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock == -1) {
        throw std::system_error(errno, std::generic_category(), "socket");
    }

    UniqueFd client_fd(sock);

    // 2：初始化 sockaddr_in
    // 127.0.0.1:8080
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    addr.sin_port = htons(port);

    if ((connect(client_fd.get(), reinterpret_cast<const sockaddr *>(&addr),
                 sizeof(addr))) == -1)
        throw std::system_error(errno, std::generic_category(), "connect");

    // 5：返回 UniqueFd
    return client_fd;
}

std::string receive_exact(int fd, std::size_t len) {
    // 1：定义接收缓冲区
    char buf[1024];
    std::string received;
    while (received.size() < len) {
        ssize_t m =
            recv(fd, buf, std::min(sizeof(buf), len - received.size()), 0);
        if (m > 0) {
            received.append(buf, static_cast<std::size_t>(m));
            continue;
        }
        if (m == 0) {
            throw std::runtime_error("unexpected EOF");
        }
        if (errno == EINTR) {
            continue;
        }
        throw std::system_error(errno, std::generic_category(), "recv");
    }
    return received;
}

std::size_t count_open_fds() {
    std::size_t count = 0;
    for (const auto &entry :
         std::filesystem::directory_iterator("/proc/self/fd")) {
        ++count;
    }
    return count;
}

void wait_connection_count(ReactorServer &server, std::size_t expected) {
    using namespace std::chrono;

    auto deadline = steady_clock::now() + seconds(3);

    while (server.connection_count() != expected) {
        if (steady_clock::now() >= deadline) {
            throw std::runtime_error("connection count timeout");
        }

        server.loop_once(10);
    }
}

// 增加客户端接收超时，避免 recv 永远阻塞
void set_client_timeout(int fd) {
    timeval timeout{};
    timeout.tv_sec = 3;

    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) ==
        -1) {

        throw std::system_error(errno, std::generic_category(),
                                "setsockopt SO_RCVTIMEO");
    }
}

void test_multithread_echo() {
    constexpr int client_count = 6;

    // 记录每个客户端的业务回调线程
    std::mutex mutex;

    std::array<std::vector<std::thread::id>, client_count> records;

    const auto main_thread_id = std::this_thread::get_id();

    ReactorServer server(8080, 3);

    // 1. 注册业务回调
    server.set_message_callback([&](TcpConnection &conn, Buffer &buffer) {
        std::string msg(buffer.peek(), buffer.readable_bytes());

        buffer.retrieve_all();

        {
            std::lock_guard<std::mutex> lock(mutex);

            for (char ch : msg) {
                std::size_t index = ch - 'A';

                records.at(index).push_back(std::this_thread::get_id());
            }
        }

        conn.send(msg);
    });

    server.start();

    // 2. 依次创建 6 个客户端
    std::vector<UniqueFd> clients;

    for (int i = 0; i < client_count; ++i) {
        clients.push_back(create_client(8080));

        set_client_timeout(clients.back().get());

        wait_connection_count(server, i + 1);
    }

    assert(server.connection_count() == 6);

    // 3. 每个客户端发送两轮消息
    for (int round = 0; round < 2; ++round) {

        // 先让所有客户端发送
        for (int i = 0; i < client_count; ++i) {
            char ch = 'A' + i;

            ssize_t n;
            do {
                n = send(clients[i].get(), &ch, 1, MSG_NOSIGNAL);
            } while (n == -1 && errno == EINTR);

            if (n != 1) {
                throw std::runtime_error("send failed");
            }
        }

        // 再让所有客户端接收
        for (int i = 0; i < client_count; ++i) {
            std::string expected(1, 'A' + i);

            auto received = receive_exact(clients[i].get(), 1);

            assert(received == expected);
        }
    }

    // 4. 验证线程归属
    {
        std::lock_guard<std::mutex> lock(mutex);

        std::set<std::thread::id> io_threads;

        for (int i = 0; i < client_count; ++i) {
            assert(records[i].size() == 2);

            // 同一个连接始终由同一个线程处理
            assert(records[i][0] == records[i][1]);

            // 业务回调不在主线程中执行
            assert(records[i][0] != main_thread_id);

            io_threads.insert(records[i][0]);

            std::cout << "Client " << i + 1 << " -> Thread " << records[i][0]
                      << '\n';
        }

        // 确实使用了三个 I/O 线程
        assert(io_threads.size() == 3);

        // 验证 Round-Robin
        assert(records[0][0] == records[3][0]);
        assert(records[1][0] == records[4][0]);
        assert(records[2][0] == records[5][0]);
    }

    // 5. 关闭所有客户端
    clients.clear();

    wait_connection_count(server, 0);

    assert(server.connection_count() == 0);

    server.stop();

    std::cout << "PASS: multithread echo\n";
}

void test_multithread_cleanup() {
    ReactorServer server(8080, 3);

    server.start();

    constexpr int count = 100;

    std::size_t before = count_open_fds();

    for (int i = 0; i < count; ++i) {

        UniqueFd client = create_client(8080);

        wait_connection_count(server, 1);

        client.reset();

        wait_connection_count(server, 0);
    }

    std::size_t after = count_open_fds();

    std::cout << "Before: " << before << '\n';
    std::cout << "After: " << after << '\n';

    assert(before == after);

    assert(server.connection_count() == 0);

    server.stop();

    std::cout << "PASS: multithread cleanup\n";
}

void test_multithread_stop() {
    std::size_t before = count_open_fds();

    {
        ReactorServer server(8080, 3);

        server.start();

        std::vector<UniqueFd> clients;

        // 1. 创建六个客户端
        for (int i = 0; i < 6; ++i) {
            clients.push_back(create_client(8080));

            set_client_timeout(clients.back().get());

            wait_connection_count(server, i + 1);
        }

        assert(server.connection_count() == 6);

        // 2. 客户端保持连接，主动停止服务器
        server.stop();

        // 3. 验证连接集合已经清空
        assert(server.connection_count() == 0);

        // 4. 验证客户端收到 EOF
        for (auto &client : clients) {
            char ch;

            ssize_t n;
            do {
                n = recv(client.get(), &ch, 1, 0);
            } while (n == -1 && errno == EINTR);

            assert(n == 0);
        }

        // 5. 验证重复停止安全
        server.stop();

    } // 客户端和 ReactorServer 全部析构

    // 6. 检查资源是否全部释放
    std::size_t after = count_open_fds();

    assert(before == after);

    std::cout << "Before: " << before << '\n';
    std::cout << "After: " << after << '\n';

    std::cout << "PASS: multithread stop\n";
}

int main() {
    test_multithread_echo();
    test_multithread_cleanup();
    test_multithread_stop();
}
