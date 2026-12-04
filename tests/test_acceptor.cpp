#include "acceptor.h"
#include "io_utils.h"
#include <arpa/inet.h>
#include <cassert>
#include <fcntl.h>
#include <iostream>
#include <sys/socket.h>

UniqueFd connect_to_server(std::uint16_t port) {
    // 1. 创建 TCP socket
    int sock = socket(AF_INET, SOCK_STREAM, 0);

    if (sock == -1) {
        throw std::system_error(errno, std::generic_category(), "socket");
    }

    // 2. RAII 接管 socket
    UniqueFd fd(sock);

    // 3. 初始化服务器地址
    sockaddr_in server_addr{};
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(port);
    server_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    // 4. 建立 TCP 连接
    if (connect(fd.get(), reinterpret_cast<const sockaddr *>(&server_addr),
                sizeof(server_addr)) == -1) {
        throw std::system_error(errno, std::generic_category(), "connect");
    }

    // 5. 返回 socket 所有权
    return fd;
}

void test_single_connection() {
    EventLoop loop;
    Acceptor acceptor(loop, 8080);

    int connection_count = 0;
    std::vector<UniqueFd> connections;

    acceptor.set_new_connection_callback([&](UniqueFd fd) {
        // 增加连接计数
        connection_count++;
        // 保存 UniqueFd
        connections.push_back(std::move(fd));
        // 验证移动后的 fd
        assert(fd.get() == -1);
    });

    assert(loop.channel_count() == 0);
    acceptor.start();

    assert(acceptor.listening());
    assert(loop.channel_count() == 1);

    // : 创建客户端并建立连接
    UniqueFd client_fd = connect_to_server(8080);

    // : 验证此时 connection_count == 0
    assert(connection_count == 0);

    // : 执行 loop.loop_once(1000)
    loop.loop_once(1000);

    // : 验证连接数量
    assert(connection_count == 1);
    assert(connection_count == 1);
    assert(connections.size() == 1);

    //  验证服务端连接 socket 有效
    int flags = fcntl(connections[0].get(), F_GETFL);

    assert(flags != -1);
    assert(flags & O_NONBLOCK);

    std::cout << "PASS: single connection\n";
}

void test_multiple_connections() {
    EventLoop loop;
    Acceptor acceptor(loop, 8080);

    int connection_count = 0;
    std::vector<UniqueFd> connections;

    // 设置新连接回调
    acceptor.set_new_connection_callback([&](UniqueFd fd) {
        // 增加连接计数
        connection_count++;
        // 保存 UniqueFd
        connections.push_back(std::move(fd));
        // 验证移动后的 fd
        assert(fd.get() == -1);
    });

    acceptor.start();

    // 创建三个客户端，并完成连接
    // 注意：三个客户端都需要保持存活
    UniqueFd client_fd1 = connect_to_server(8080);
    UniqueFd client_fd2 = connect_to_server(8080);
    UniqueFd client_fd3 = connect_to_server(8080);

    assert(connection_count == 0);

    int nready = loop.loop_once(1000);

    // 验证 nready
    assert(nready == 1);

    // 验证 connection_count
    assert(connection_count == 3);

    // 验证 connections.size()
    assert(connections.size() == 3);

    // 验证 loop.channel_count()
    assert(loop.channel_count() == 1);

    // 再次调用 loop_once(0)
    int n = loop.loop_once(0);
    // 验证没有剩余就绪事件
    assert(n == 0);

    std::cout << "PASS: multiple connections\n";
}

void test_nonblocking_connection() {
    EventLoop loop;
    Acceptor acceptor(loop, 8080);

    std::vector<UniqueFd> connections;

    // 设置回调函数
    acceptor.set_new_connection_callback([&](UniqueFd fd) {
        // 保存 UniqueFd
        connections.push_back(std::move(fd));
        // 验证移动后的 fd
        assert(fd.get() == -1);
    });

    acceptor.start();

    // 创建客户端
    UniqueFd client_fd = connect_to_server(8080);

    // 执行一次事件循环
    int nready = loop.loop_once(1000);
    assert(nready == 1);

    assert(connections.size() == 1);

    int fd = connections[0].get();

    // 使用 fcntl 验证 O_NONBLOCK
    int flags = fcntl(fd, F_GETFL);
    assert(flags != -1);
    assert(flags & O_NONBLOCK);

    char buf[1024];

    // 在客户端没有发送数据时调用 recv()

    ssize_t m = recv(fd, buf, sizeof(buf), 0);
    std::cout << "m :" << m << std::endl;

    // 验证 recv 返回 -1
    assert(m == -1);

    // 验证 errno 为 EAGAIN 或 EWOULDBLOCK
    assert(errno == EAGAIN || errno == EWOULDBLOCK);

    std::cout << "PASS: nonblocking connection\n";
}

void test_connection_ownership() {
    EventLoop loop;
    Acceptor acceptor(loop, 8080);

    std::vector<UniqueFd> connections;

    acceptor.set_new_connection_callback([&](UniqueFd fd) {
        connections.push_back(std::move(fd));

        assert(fd.get() == -1);
    });

    acceptor.start();

    UniqueFd client_fd = connect_to_server(8080);

    int nready = loop.loop_once(1000);

    assert(nready == 1);
    assert(connections.size() == 1);

    int server_fd = connections[0].get();

    // 1：验证客户端 fd 有效
    assert(fcntl(client_fd.get(), F_GETFD) != -1);

    // 2：验证服务端 fd 有效
    assert(fcntl(server_fd, F_GETFD) != -1);

    // 3：客户端发送 "Hello"
    ssize_t sent = send(client_fd.get(), "Hello", 5, 0);
    assert(sent == 5);

    // 4：服务端接收完整的 "Hello"
    char buf[1024];
    ssize_t m = recv(server_fd, buf, sizeof(buf), 0);
    assert(m == 5);
    assert(std::string(buf, m) == "Hello");

    // 5：服务端发送 "World"
    sent = send(server_fd, "World", 5, 0);
    assert(sent == 5);

    // 6：客户端接收完整的 "World"
    m = recv(client_fd.get(), buf, sizeof(buf), 0);
    assert(m == 5);
    assert(std::string(buf, m) == "World");

    std::cout << "PASS: connection ownership\n";
}

void test_acceptor_stop() {
    EventLoop loop;
    Acceptor acceptor(loop, 8080);

    assert(!acceptor.listening());
    assert(loop.channel_count() == 0);

    acceptor.start();

    assert(acceptor.listening());
    assert(loop.channel_count() == 1);

    // 再次调用 start()
    // 验证不会重复注册 Channel
    acceptor.start();
    assert(loop.channel_count() == 1);

    // 调用 stop()
    acceptor.stop();
    // 验证 listening() == false
    assert(!acceptor.listening());
    // 验证 channel_count() == 0
    assert(loop.channel_count() == 0);

    // 再次调用 stop()
    // 验证不会抛出异常
    acceptor.stop();

    assert(!acceptor.listening());
    assert(loop.channel_count() == 0);

    // 重新调用 start()
    // 验证可以重新注册 Channel
    acceptor.start();
    assert(loop.channel_count() == 1);

    // 再次调用 stop()
    acceptor.stop();

    std::cout << "PASS: acceptor stop\n";
}

void test_acceptor_destructor() {
    EventLoop loop;

    {
        Acceptor acceptor(loop, 8080);

        acceptor.start();

        assert(acceptor.listening());
        assert(loop.channel_count() == 1);
    }

    // 验证 Acceptor 析构后
    // EventLoop 中没有残留 Channel
    assert(loop.channel_count() == 0);

    // 调用 loop.loop_once(0)
    int n = loop.loop_once(0);
    // 验证不存在就绪事件
    assert(n == 0);

    std::cout << "PASS: acceptor destructor\n";
}

void test_connection_after_stop() {
    EventLoop loop;
    Acceptor acceptor(loop, 8080);

    int connection_count = 0;

    std::vector<UniqueFd> connections;

    acceptor.set_new_connection_callback([&](UniqueFd fd) {
        ++connection_count;
        connections.push_back(std::move(fd));
    });

    acceptor.start();
    acceptor.stop();

    assert(!acceptor.listening());
    assert(loop.channel_count() == 0);

    UniqueFd client_fd = connect_to_server(8080);

    int n = loop.loop_once(0);
    assert(n == 0);
    assert(connection_count == 0);

    acceptor.start();

    assert(acceptor.listening());
    assert(loop.channel_count() == 1);

    n = loop.loop_once(1000);

    assert(n == 1);
    assert(connection_count == 1);
    assert(connections.size() == 1);

    std::cout << "PASS: connection after stop\n";
}
int main() {
    test_single_connection();
    test_multiple_connections();
    test_nonblocking_connection();
    test_connection_ownership();
    test_acceptor_stop();
    test_acceptor_destructor();
    test_connection_after_stop();
}