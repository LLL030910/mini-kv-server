#include "tcp_connection.h"
#include <cassert>
#include <fcntl.h>
#include <io_utils.h>
#include <iostream>
#include <sys/socket.h>
#include <system_error>

void test_connection_read() {
    EventLoop loop;

    int fds[2];
    if ((socketpair(AF_UNIX, SOCK_STREAM, 0, fds)) == -1)
        throw std::system_error(errno, std::generic_category(), "socketpair");

    UniqueFd sender(fds[0]);
    UniqueFd receiver(fds[1]);

    TcpConnection tcp_conn(loop, std::move(receiver));
    // 验证 TcpConnection 已经设置非阻塞
    int flags = fcntl(tcp_conn.fd(), F_GETFL);
    assert(flags != -1);
    assert(flags & O_NONBLOCK);

    std::string received;
    tcp_conn.set_message_callback([&received](TcpConnection &, Buffer &buf) {
        if (!buf.empty()) {
            received.append(buf.peek(), buf.readable_bytes());
            buf.retrieve_all();
        }
    });

    tcp_conn.start();

    std::string payload(50000, 'A');
    ssize_t sent = send(sender.get(), payload.data(), payload.size(), 0);
    assert(sent == 50000);

    int n = loop.loop_once(1000);
    assert(n == 1);
    assert(received == payload);

    std::cout << "PASS: connection read\n";
}

void test_connection_send() {
    // 1. 创建 EventLoop
    EventLoop loop;
    // 2. 创建 socketpair
    int fds[2];
    if ((socketpair(AF_UNIX, SOCK_STREAM, 0, fds)) == -1)
        throw std::system_error(errno, std::generic_category(), "socketpair");
    // 3. 使用 UniqueFd 接管两个 fd
    UniqueFd sender(fds[0]);
    UniqueFd receiver(fds[1]);

    // 4. 构造 TcpConnection
    TcpConnection tcp_conn(loop, std::move(receiver));
    // 5. 调用 start()
    tcp_conn.start();
    // 6. 调用 tcp_conn.send("Hello World")
    tcp_conn.send("Hello World");
    // 7. 另一端 recv
    char buf[1024];
    ssize_t m = recv(sender.get(), buf, sizeof(buf), 0);
    // 8. 验证接收数据为 "Hello World"
    assert(std::string(buf, m) == "Hello World");

    std::cout << "PASS: connection send\n";
}

void test_send_order() {
    // 1. 创建 EventLoop
    EventLoop loop;
    // 2. 创建 socketpair
    int fds[2];
    if ((socketpair(AF_UNIX, SOCK_STREAM, 0, fds)) == -1)
        throw std::system_error(errno, std::generic_category(), "socketpair");
    // 3. 使用 UniqueFd 接管两个 fd
    UniqueFd sender(fds[0]);
    UniqueFd receiver(fds[1]);
    set_nonblocking(sender.get());

    // 4. 构造 TcpConnection
    TcpConnection tcp_conn(loop, std::move(receiver));
    // 5. 调用 start()
    tcp_conn.start();
    // 6. 调用 tcp_conn.send("Hello World")
    tcp_conn.send("HELLO");
    tcp_conn.send("WORLD");

    // 另一端循环 recv，直到读取 10 字节
    char buf[1024];
    std::string received;
    while (true) {
        ssize_t m = recv(sender.get(), buf, sizeof(buf), 0);
        if (m == -1)
            break;
        else
            received.append(buf, m);
    }

    assert(received == "HELLOWORLD");

    std::cout << "PASS: connection send order\n";
}

void test_backpressure_recovery() {
    EventLoop loop;

    // 1. 创建 socketpair
    int fds[2];
    if ((socketpair(AF_UNIX, SOCK_STREAM, 0, fds)) == -1)
        throw std::system_error(errno, std::generic_category(), "socketpair");

    // 2. 使用 UniqueFd 管理两个 fd
    UniqueFd server(fds[0]);
    UniqueFd client(fds[1]);

    // 3. 构造 TcpConnection
    TcpConnection tcp_conn(loop, std::move(server));

    // 4. 缩小 TcpConnection 对应 socket 的 SO_SNDBUF
    int sndbuf = 4096;

    if (setsockopt(tcp_conn.fd(), SOL_SOCKET, SO_SNDBUF, &sndbuf,
                   sizeof(sndbuf)) == -1) {
        throw std::system_error(errno, std::generic_category(), "setsockopt");
    }

    // 5. 设置客户端为非阻塞
    set_nonblocking(client.get());

    // 6. 创建 2 MiB payload
    std::string payload(2 * 1024 * 1024, 'A');

    // 7. tcp_conn.start()
    tcp_conn.start();

    // 8. tcp_conn.send(payload)
    tcp_conn.send(payload);

    // 9. 验证 pending_output_bytes() > 0
    std::cout << "Pending bytes: " << tcp_conn.pending_output_bytes() << '\n';
    assert(tcp_conn.pending_output_bytes() > 0);

    // 10. 客户端恢复读取
    char buf[8192];
    std::string received;

    // 11. 循环 recv + loop.loop_once(10)
    while (received.size() < payload.size()) {

        while (true) {
            ssize_t n = recv(client.get(), buf, sizeof(buf), 0);

            if (n > 0) {
                received.append(buf, static_cast<std::size_t>(n));
                continue;
            }

            if (n == 0) {
                // 对端关闭写端
                break;
            }

            if (errno == EINTR) {
                continue;
            }

            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }

            throw std::system_error(errno, std::generic_category(), "recv");
        }
        loop.loop_once(10);
    }

    // 12. 验证数据完整性
    assert(received == payload);

    // 13. 验证 output_buffer_ 清空
    assert(tcp_conn.pending_output_bytes() == 0);

    // 14. 验证 EPOLLOUT 已取消
    assert(loop.loop_once(0) == 0);

    std::cout << "PASS: backpressure recovery\n";
}

void test_connection_half_close() {
    EventLoop loop;

    // 1. 创建 socketpair
    int fds[2];
    if ((socketpair(AF_UNIX, SOCK_STREAM, 0, fds)) == -1)
        throw std::system_error(errno, std::generic_category(), "socketpair");

    // 2. 使用 UniqueFd 管理两个 fd
    UniqueFd server(fds[0]);
    UniqueFd client(fds[1]);

    // 3. 构造 TcpConnection
    TcpConnection tcp_conn(loop, std::move(server));

    tcp_conn.set_message_callback([](TcpConnection &conn, Buffer &buf) {
        std::string message(buf.peek(), buf.readable_bytes());

        buf.retrieve_all();

        conn.send("ACK:" + message);
        std::cout << "ACK:" << message << std::endl;
    });

    tcp_conn.start();

    send(client.get(), "HELLO", 5, 0);
    shutdown(client.get(), SHUT_WR);

    loop.loop_once(1000);

    char buf[1024];

    std::string received;

    while (received.size() < 9) {
        ssize_t n = recv(client.get(), buf, sizeof(buf), 0);

        if (n > 0) {
            received.append(buf, static_cast<std::size_t>(n));
            continue;
        }

        if (n == 0)
            break;

        if (errno == EINTR)
            continue;

        throw std::system_error(errno, std::generic_category(), "recv");
    }

    assert(received == "ACK:HELLO");

    assert(tcp_conn.closed());
    assert(tcp_conn.fd() == -1);

    std::cout << "PASS: connection half close\n";
}

// 客户端半关闭时，服务端有 2 MiB 响应积压在 output_buffer_
// 中，必须等数据全部发送完成才能关闭连接。
void test_half_close_with_pending_output() {
    EventLoop loop;

    // 1. 创建 socketpair
    int fds[2];
    if ((socketpair(AF_UNIX, SOCK_STREAM, 0, fds)) == -1)
        throw std::system_error(errno, std::generic_category(), "socketpair");

    // 2. 使用 UniqueFd 管理两个 fd
    UniqueFd server(fds[0]);
    UniqueFd client(fds[1]);

    set_nonblocking(client.get());

    // 3. 构造 TcpConnection
    TcpConnection tcp_conn(loop, std::move(server));

    int sndbuf = 4096;

    if (setsockopt(tcp_conn.fd(), SOL_SOCKET, SO_SNDBUF, &sndbuf,
                   sizeof(sndbuf)) == -1) {
        throw std::system_error(errno, std::generic_category(), "setsockopt");
    }
    // 响应数据
    std::string response(2 * 1024 * 1024, 'A');
    tcp_conn.set_message_callback(
        [&response](TcpConnection &conn, Buffer &buf) {
            std::string message(buf.peek(), buf.readable_bytes());

            buf.retrieve_all();

            assert(message == "HELLO");

            conn.send(response);
        });
    tcp_conn.start();

    send(client.get(), "HELLO", 5, 0);
    shutdown(client.get(), SHUT_WR);

    int nready = loop.loop_once(1000);
    assert(nready > 0);
    assert(!tcp_conn.closed());
    assert(tcp_conn.pending_output_bytes() > 0);

    char buf[8192];

    std::string received;

    while (received.size() < response.size()) {
        // 1. 尽可能读取客户端接收缓冲区中的所有数据
        while (true) {
            ssize_t n = recv(client.get(), buf, sizeof(buf), 0);

            if (n > 0) {
                received.append(buf, static_cast<std::size_t>(n));
                continue;
            }

            if (n == 0) {
                if (received.size() == response.size()) {
                    break; // 数据完整，正常 EOF
                }

                throw std::runtime_error(
                    "server closed before response completed");
            }

            if (errno == EINTR)
                continue;

            if (errno == EAGAIN || errno == EWOULDBLOCK)
                break;

            throw std::system_error(errno, std::generic_category(), "recv");
        }

        if (received.size() >= response.size())
            break;

        // 2. 客户端暂时没有数据，交给 EventLoop 处理 EPOLLOUT
        loop.loop_once(10);
    }

    assert(received == response);

    assert(tcp_conn.closed());
    assert(tcp_conn.fd() == -1);

    std::cout << "PASS: half close with pending output\n";
}

void test_close_callback_once() {
    EventLoop loop;

    int fds[2];

    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }

    UniqueFd server(fds[0]);
    UniqueFd client(fds[1]);

    int close_count = 0;

    {
        TcpConnection conn(loop, std::move(server));

        int old_fd = conn.fd();

        conn.set_close_callback([&](TcpConnection &c) {
            ++close_count;

            assert(c.closed());
            assert(!c.started());
            assert(c.fd() == -1);
            assert(!loop.has_channel(old_fd));
        });

        conn.start();

        shutdown(client.get(), SHUT_WR);

        loop.loop_once(1000);

        assert(close_count == 1);
        assert(conn.closed());
        assert(loop.channel_count() == 0);

        loop.loop_once(0);

        assert(close_count == 1);
    }

    // TcpConnection 析构不会再次触发回调
    assert(close_count == 1);

    std::cout << "PASS: close callback once\n";
}

void test_destructor_without_close_callback() {
    EventLoop loop;

    int fds[2];

    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }

    UniqueFd server(fds[0]);
    UniqueFd client(fds[1]);

    int close_count = 0;

    {
        TcpConnection conn(loop, std::move(server));

        conn.set_close_callback([&](TcpConnection &c) { ++close_count; });

        // 7：调用 start()
        conn.start();

        // 8：验证 channel_count() == 1
        assert(loop.channel_count() == 1);
        assert(close_count == 0);
    }

    // 9：验证 close_count == 0
    assert(close_count == 0);

    // 10：验证 channel_count() == 0
    assert(loop.channel_count() == 0);

    // 11：在 client 端调用 recv()
    char buf[1024];
    ssize_t m = recv(client.get(), buf, sizeof(buf), 0);
    // 验证返回 0，说明服务端 socket 已关闭
    assert(m == 0);

    std::cout << "PASS: destructor without close callback\n";
}
int main() {
    test_connection_read();
    test_connection_send();
    test_send_order();
    test_backpressure_recovery();
    test_connection_half_close();
    test_half_close_with_pending_output();
    test_close_callback_once();
    test_destructor_without_close_callback();
}