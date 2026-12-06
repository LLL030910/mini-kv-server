#include "reactor_server.h"
#include <arpa/inet.h>
#include <cassert>
#include <filesystem>
#include <iostream>
#include <sys/socket.h>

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

void test_single_connection() {
    ReactorServer server(8080);

    server.start();

    assert(server.connection_count() == 0);

    UniqueFd client_fd = create_client(8080);

    // 4：验证此时 connection_count() == 0
    assert(server.connection_count() == 0);

    // 5：调用 server.loop_once(1000)
    int n = server.loop_once(1000);
    std::cout << "Ready events: " << n << '\n';
    std::cout << "Connection count: " << server.connection_count() << '\n';

    // 6：验证 connection_count() == 1
    assert(server.connection_count() == 1);

    // 7：关闭客户端 socket
    client_fd.reset();

    // 8：调用 server.loop_once(1000)
    server.loop_once(1000);

    // 9：验证 connection_count() == 0
    assert(server.connection_count() == 0);

    std::cout << "PASS: single connection\n";
}

void test_multiple_connections() {
    ReactorServer server(8080);
    server.start();

    assert(server.connection_count() == 0);

    // 1：创建三个客户端
    // client1、client2、client3
    UniqueFd client1 = create_client(8080);
    UniqueFd client2 = create_client(8080);
    UniqueFd client3 = create_client(8080);

    // 2：验证 connection_count() == 0
    assert(server.connection_count() == 0);

    // 3：调用 server.loop_once(1000)
    server.loop_once(1000);

    // 4：验证 connection_count() == 3
    assert(server.connection_count() == 3);

    // 5：关闭 client2
    client2.reset();

    // 6：调用 server.loop_once(1000)
    server.loop_once(1000);

    // 7：验证 connection_count() == 2
    assert(server.connection_count() == 2);

    // 8：关闭 client1 和 client3
    client1.reset();
    client3.reset();

    // 9：调用 loop_once 处理关闭事件
    server.loop_once(1000);

    // TODO 10：验证 connection_count() == 0
    assert(server.connection_count() == 0);

    std::cout << "PASS: multiple connections\n";
}

void test_echo() {
    ReactorServer server(8080);

    // 1. 设置业务回调
    server.set_message_callback([](TcpConnection &conn, Buffer &buffer) {
        // 1：提取 buffer 中的所有数据
        // 使用 peek() 和 readable_bytes()
        std::string msg(buffer.peek(), buffer.readable_bytes());

        // 2：清空 input_buffer
        // 使用 retrieve_all()
        buffer.retrieve_all();

        // 3：调用 conn.send()
        // 将数据原样返回给客户端
        conn.send(msg);
    });

    server.start();

    // 2. 创建客户端
    UniqueFd client = create_client(8080);

    // 3. 处理新连接事件
    server.loop_once(1000);

    assert(server.connection_count() == 1);

    // 4. 客户端发送数据
    std::string message = "Hello Reactor";

    // 发送完整 message
    // 可以使用之前实现的 write_all()
    ssize_t sent = send(client.get(), message.data(), message.size(), 0);
    assert(sent == message.size());

    // 5. 服务端处理网络读写事件
    server.loop_once(1000);

    // 6. 客户端接收响应
    // 读取数据，直到收到 message.size() 字节
    // 建议设置接收超时，避免测试一直阻塞
    char buf[1024];
    std::string received;
    while (received.size() < message.size()) {
        ssize_t m = recv(client.get(), buf, sizeof(buf), 0);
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

    // 7. 验证响应
    assert(received == message);

    // 8. 关闭客户端
    client.reset();

    server.loop_once(1000);

    assert(server.connection_count() == 0);

    std::cout << "PASS: echo\n";
}

void test_multiple_echo() {
    ReactorServer server(8080);

    // 1. 注册 Echo MessageCallback
    server.set_message_callback([](TcpConnection &conn, Buffer &buffer) {
        // 1：提取 buffer 中的所有数据
        // 使用 peek() 和 readable_bytes()
        std::string msg(buffer.peek(), buffer.readable_bytes());

        // 2：清空 input_buffer
        // 使用 retrieve_all()
        buffer.retrieve_all();

        // 3：调用 conn.send()
        // 将数据原样返回给客户端
        conn.send(msg);
    });

    server.start();

    // 2. 创建三个客户端
    UniqueFd client1 = create_client(8080);
    UniqueFd client2 = create_client(8080);
    UniqueFd client3 = create_client(8080);

    // 3. 处理连接建立事件
    // 验证 connection_count() == 3
    int n = server.loop_once(1000);
    std::cout << "n: " << n << std::endl;
    assert(server.connection_count() == 3);

    // 4. 三个客户端分别发送不同的数据
    // client1: "Hello Client 1"
    std::string msg1 = "Hello Client 1";
    // client2: "Hello Client 2"
    std::string msg2 = "Hello Client 2";
    // client3: "Hello Client 3"
    std::string msg3 = "Hello Client 3";
    send(client1.get(), msg1.data(), msg1.size(), 0);
    send(client2.get(), msg2.data(), msg2.size(), 0);
    send(client3.get(), msg3.data(), msg3.size(), 0);

    // 5. 调用 loop_once 处理数据
    n = server.loop_once(1000);
    std::cout << "n: " << n << std::endl;
    // 注意：不一定一轮就能处理全部就绪事件

    // 6. 分别调用 receive_exact()
    // 验证三个客户端都收到正确的响应
    std::string res1 = receive_exact(client1.get(), msg1.size());
    std::string res2 = receive_exact(client2.get(), msg2.size());
    std::string res3 = receive_exact(client3.get(), msg3.size());

    std::cout << "res1: " << res1 << std::endl;
    std::cout << "res2: " << res2 << std::endl;
    std::cout << "res3: " << res3 << std::endl;

    assert(res1 == msg1);
    assert(res2 == msg2);
    assert(res3 == msg3);

    // 7. 关闭 client2
    client2.reset();
    // 处理关闭事件
    server.loop_once(1000);
    // 验证 connection_count() == 2
    assert(server.connection_count() == 2);

    // 8. client1 和 client3 再次发送消息
    msg1 = "Client11";
    msg3 = "Client33";
    send(client1.get(), msg1.data(), msg1.size(), 0);
    send(client3.get(), msg3.data(), msg3.size(), 0);

    n = server.loop_once(1000);
    std::cout << "n: " << n << std::endl;
    // 验证它们仍然能够正常通信
    res1 = receive_exact(client1.get(), msg1.size());
    res3 = receive_exact(client3.get(), msg3.size());

    std::cout << "res1: " << res1 << std::endl;
    std::cout << "res3: " << res3 << std::endl;

    assert(res1 == msg1);
    assert(res3 == msg3);

    // 9. 关闭剩余客户端
    client1.reset();
    client3.reset();

    server.loop_once(1000);
    // 验证 connection_count() == 0
    assert(server.connection_count() == 0);

    std::cout << "PASS: multiple echo\n";
}

std::size_t count_open_fds() {
    std::size_t count = 0;
    for (const auto &entry :
         std::filesystem::directory_iterator("/proc/self/fd")) {
        ++count;
    }
    return count;
}
void test_connection_cleanup() {
    ReactorServer server(8080);
    server.start();

    constexpr int count = 100;

    std::size_t before = count_open_fds();

    for (int i = 0; i < count; ++i) {
        // 1：创建客户端
        UniqueFd client = create_client(8080);

        // 2：调用 loop_once 处理新连接
        server.loop_once(1000);

        // 3：验证 connection_count() == 1
        assert(server.connection_count() == 1);

        // 4：关闭客户端 socket
        client.reset();

        // 5：调用 loop_once 处理关闭事件
        server.loop_once(1000);

        // 6：验证 connection_count() == 0
        assert(server.connection_count() == 0);
    }

    std::size_t after = count_open_fds();

    std::cout << "Before: " << before << '\n';
    std::cout << "After: " << after << '\n';

    assert(server.connection_count() == 0);
    assert(before == after);

    std::cout << "PASS: connection cleanup\n";
}
int main() {
    test_single_connection();
    test_multiple_connections();
    test_echo();
    test_multiple_echo();
    test_connection_cleanup();
}
