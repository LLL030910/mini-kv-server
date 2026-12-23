#include <sys/socket.h>

#include <cassert>
#include <cerrno>
#include <iostream>
#include <string>
#include <system_error>

#include "io_utils.h"
#include "tcp_connection.h"

void test_output_buffer_growth() {
    // 1. 创建 EventLoop
    EventLoop loop;

    // 2. 创建 socketpair
    int fds[2];
    if ((socketpair(AF_UNIX, SOCK_STREAM, 0, fds)) == -1)
        throw std::system_error(errno, std::generic_category(), "socketpair");

    // 3. 使用 UniqueFd 管理两个 fd
    //    分别命名为 server 和 client
    UniqueFd server(fds[0]);
    UniqueFd client(fds[1]);

    // 4. 使用 server 构造 TcpConnection
    TcpConnection conn(loop, std::move(server));

    // 5. 将服务器端 socket 的 SO_SNDBUF 设置为 4096
    int sndbuf = 4096;

    if (setsockopt(conn.fd(), SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf)) ==
        -1) {
        throw std::system_error(errno, std::generic_category(), "setsockopt");
    }

    // 6. 调用 conn.start()
    conn.start();

    // 7. 创建一个大小为 1 MiB 的字符串 payload
    //    使用字符 'A' 填充
    std::string payload(1 * 1024 * 1024, 'A');

    // 8. 循环 10 次
    //    每次调用 conn.send(payload)
    //    每次打印当前发送次数
    //    每次打印 conn.pending_output_bytes()
    for (int i = 0; i < 10; i++) {
        conn.send(payload);
        std::cout << "[send] : " << i + 1
                  << " pending output bytes: " << conn.pending_output_bytes()
                  << std::endl;
    }

    // 9. 验证存在积压数据
    assert(conn.pending_output_bytes() > 0);

    // 10. 打印测试成功信息
    std::cout << "test output buffer growth PASS\n";
}

void test_output_buffer_hard_limit() {
    // 1. 创建 EventLoop、socketpair、UniqueFd
    EventLoop loop;

    int fds[2];
    if ((socketpair(AF_UNIX, SOCK_STREAM, 0, fds)) == -1)
        throw std::system_error(errno, std::generic_category(), "socketpair");

    UniqueFd server(fds[0]);
    UniqueFd client(fds[1]);

    // 2. 创建 TcpConnection
    TcpConnection conn(loop, std::move(server));

    int sndbuf = 4096;

    // 3. 设置 SO_SNDBUF = 4096
    if (setsockopt(conn.fd(), SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf)) ==
        -1) {
        throw std::system_error(errno, std::generic_category(), "setsockopt");
    }

    // 4. 定义 close_count = 0
    int close_count = 0;

    // 5. 设置 close_callback
    //    每次执行时 close_count++
    conn.set_close_callback([&close_count](TcpConnection&) { close_count++; });

    // 6. 调用 conn.start()
    conn.start();

    // 7. 创建 1 MiB 的 payload
    std::string payload(1 * 1024 * 1024, 'A');

    // 8. 循环发送，最多发送 10 次
    //    每次打印 pending_output_bytes()
    //    每次打印 closed()
    //    如果连接已经关闭，退出循环
    for (int i = 0; i < 10; i++) {
        conn.send(payload);
        std::cout << "[send] : " << i + 1
                  << " pending output bytes: " << conn.pending_output_bytes()
                  << std::endl;
        if (conn.closed()) break;
    }

    // 9. 验证连接已经关闭
    assert(conn.closed());

    // 10. 验证 fd() == -1
    assert(conn.fd() == -1);

    // 11. 验证 close_count == 1
    assert(close_count == 1);

    assert(!conn.started());
    assert(loop.channel_count() == 0);

    // 12. 验证积压数据没有超过 8 MiB
    assert(conn.pending_output_bytes() <= 8 * 1024 * 1024);

    // 13. 打印 PASS
    std::cout << "test output buffer hard limit PASS\n";
}

void test_high_water_mark() {
    // 1. 创建 EventLoop、socketpair、UniqueFd
    EventLoop loop;

    int fds[2];
    if ((socketpair(AF_UNIX, SOCK_STREAM, 0, fds)) == -1)
        throw std::system_error(errno, std::generic_category(), "socketpair");

    UniqueFd server(fds[0]);
    UniqueFd client(fds[1]);

    // 2. 创建 TcpConnection
    TcpConnection conn(loop, std::move(server));

    int sndbuf = 4096;

    // 3. 设置 SO_SNDBUF = 4096
    if (setsockopt(conn.fd(), SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf)) ==
        -1) {
        throw std::system_error(errno, std::generic_category(), "setsockopt");
    }

    // 4. 调用 conn.start()
    conn.start();

    // 5. 验证初始状态 reading_paused() == false
    assert(!conn.reading_paused());

    // 6. 创建 1 MiB payload
    std::string payload(1 * 1024 * 1024, 'A');

    // 7. 循环发送 6 次
    //    每次打印发送次数
    //    每次打印 pending_output_bytes()
    //    每次打印 reading_paused()
    //    每次打印 closed()
    for (int i = 0; i < 6; i++) {
        conn.send(payload);
        std::cout << "[send] : " << i + 1
                  << " pending output bytes: " << conn.pending_output_bytes()
                  << " reading_paused: " << conn.reading_paused()
                  << " closed(): " << conn.closed() << std::endl;
    }

    // 8. 验证 reading_paused() == true
    assert(conn.reading_paused());

    // 9. 验证 closed() == false
    assert(!conn.closed());

    // 10. 验证 pending_output_bytes() >= 4 MiB
    assert(conn.pending_output_bytes() >= 4 * 1024 * 1024);

    // 11. 验证 conn.fd() >= 0
    assert(conn.fd() > 0);

    // 12. 打印 PASS
    std::cout << "test high water mark PASS\n";
}

void test_low_water_mark_recovery() {
    // 1. 创建 EventLoop、socketpair、UniqueFd
    EventLoop loop;

    int fds[2];
    if ((socketpair(AF_UNIX, SOCK_STREAM, 0, fds)) == -1)
        throw std::system_error(errno, std::generic_category(), "socketpair");

    UniqueFd server(fds[0]);
    UniqueFd client(fds[1]);

    // 2. 创建 TcpConnection
    TcpConnection conn(loop, std::move(server));

    int sndbuf = 4096;

    // 3. 设置 SO_SNDBUF = 4096
    if (setsockopt(conn.fd(), SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf)) ==
        -1) {
        throw std::system_error(errno, std::generic_category(), "setsockopt");
    }

    // 4. 设置客户端为非阻塞模式
    set_nonblocking(client.get());

    // 5. 调用 conn.start()
    conn.start();

    // 6. 创建 6 MiB 的 payload
    std::string payload(6 * 1024 * 1024, 'A');

    // 7. 调用 conn.send(payload)
    conn.send(payload);

    // 8. 验证已经触发高水位
    //    reading_paused() == true
    assert(conn.reading_paused());

    // 9. 验证连接没有关闭
    assert(!conn.closed());

    // 10. 模拟客户端恢复读取

    // 11. 循环执行
    //     客户端 recv()
    //     服务端 loop.loop_once(10)
    //     直到 reading_paused() == false
    char buf[8192];

    std::size_t received_bytes = 0;

    int rounds = 0;

    while (conn.reading_paused() && !conn.closed() && rounds < 5000) {
        // 1. 客户端循环 recv
        while (true) {
            ssize_t n = recv(client.get(), buf, sizeof(buf), 0);

            // 2. n > 0
            // 累加 received_bytes
            // 继续读取
            if (n > 0) {
                received_bytes += n;
                continue;
            } else if (n == 0) {
                throw std::runtime_error("unexpected EOF during recovery");
            } else {
                if (errno == EINTR)
                    continue;
                else if (errno == EAGAIN || errno == EWOULDBLOCK)
                    break;
                else
                    throw std::system_error(errno, std::generic_category(),
                                            "recv");
            }
        }

        // 7. 让服务端处理 EPOLLOUT 事件
        loop.loop_once(10);

        rounds++;
    }

    std::cout << "Received bytes: " << received_bytes << '\n';

    std::cout << "Pending bytes: " << conn.pending_output_bytes() << '\n';

    std::cout << "Reading paused: " << conn.reading_paused() << '\n';

    assert(!conn.reading_paused());
    assert(!conn.closed());
    assert(conn.fd() >= 0);
    assert(conn.pending_output_bytes() <= 2 * 1024 * 1024);

    // 16. 打印 PASS
    std::cout << "test low water mark recovery PASS\n";
}

void test_read_pause_and_resume() {
    // 1. 创建 EventLoop、socketpair、UniqueFd
    EventLoop loop;

    int fds[2];
    if ((socketpair(AF_UNIX, SOCK_STREAM, 0, fds)) == -1)
        throw std::system_error(errno, std::generic_category(), "socketpair");

    UniqueFd server(fds[0]);
    UniqueFd client(fds[1]);

    // 2. 创建 TcpConnection
    TcpConnection conn(loop, std::move(server));

    int sndbuf = 4096;

    // 3. 设置 SO_SNDBUF = 4096
    if (setsockopt(conn.fd(), SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf)) ==
        -1) {
        throw std::system_error(errno, std::generic_category(), "setsockopt");
    }

    // 4. 设置客户端为非阻塞
    set_nonblocking(client.get());

    // 5. 定义接收字符串 received
    std::string received;

    // 6. 设置 MessageCallback
    conn.set_message_callback([&received](TcpConnection& conn, Buffer& buf) {
        received.append(buf.peek(), buf.readable_bytes());
        buf.retrieve_all();
        std::cout << "[received]: " << received << std::endl;
    });

    // 7. 调用 conn.start()
    conn.start();

    // 8. 服务端发送 6 MiB 数据
    std::string payload(6 * 1024 * 1024, 'A');
    conn.send(payload);

    // 9. 验证已经暂停读取
    assert(conn.reading_paused());

    // 10. 客户端发送 "PING\n"
    ssize_t n = send(client.get(), "PING\n", 5, MSG_NOSIGNAL);
    assert(n == 5);

    // 11. 调用 loop.loop_once(10)
    loop.loop_once(10);

    // 12. 验证 received 仍然为空
    assert(received.empty());
    assert(conn.reading_paused());

    // 13. 客户端循环读取服务器响应
    //     同时执行 loop.loop_once(10)
    //     直到服务器恢复读取
    char buf[8192];

    std::size_t received_bytes = 0;

    int rounds = 0;
    while (conn.reading_paused() && !conn.closed() && rounds < 5000) {
        // 1. 客户端循环 recv
        while (true) {
            ssize_t n = recv(client.get(), buf, sizeof(buf), 0);

            // 2. n > 0
            // 累加 received_bytes
            // 继续读取
            if (n > 0) {
                received_bytes += n;
                continue;
            } else if (n == 0) {
                throw std::runtime_error("unexpected EOF during recovery");
            } else {
                if (errno == EINTR)
                    continue;
                else if (errno == EAGAIN || errno == EWOULDBLOCK)
                    break;
                else
                    throw std::system_error(errno, std::generic_category(),
                                            "recv");
            }
        }

        // 7. 让服务端处理 EPOLLOUT 事件
        loop.loop_once(10);

        rounds++;
    }

    // 14. 再执行事件循环
    //     直到服务端成功读取 PING
    for (int i = 0; i < 100 && received.size() < 5; ++i) {
        loop.loop_once(10);
    }

    // 15. 验证 received == "PING\n"
    assert(received == "PING\n");
    assert(!conn.reading_paused());
    assert(!conn.closed());

    // 16. 验证连接仍然正常

    // 17. 打印 PASS
    std::cout << "test read pause and resume PASS\n";
}

void test_pending_input_after_resume() {
    // 1. 创建 EventLoop、socketpair、UniqueFd
    EventLoop loop;

    int fds[2];
    if ((socketpair(AF_UNIX, SOCK_STREAM, 0, fds)) == -1)
        throw std::system_error(errno, std::generic_category(), "socketpair");

    UniqueFd server(fds[0]);
    UniqueFd client(fds[1]);

    // 2. 创建 TcpConnection
    TcpConnection conn(loop, std::move(server));

    int sndbuf = 4096;

    // 3. 设置 SO_SNDBUF = 4096
    if (setsockopt(conn.fd(), SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf)) ==
        -1) {
        throw std::system_error(errno, std::generic_category(), "setsockopt");
    }

    // 4. 设置客户端为非阻塞模式
    set_nonblocking(client.get());

    // 5. 定义两个命令执行次数
    int big_count = 0;
    int ping_count = 0;

    // 6. 定义业务回调执行次数
    int callback_count = 0;

    // 7. 创建 6 MiB payload
    std::string payload(6 * 1024 * 1024, 'A');

    // 8. 设置 MessageCallback
    conn.set_message_callback([&](TcpConnection& conn, Buffer& buf) {
        // 1. callback_count 自增
        callback_count++;

        // 2. 当连接没有关闭，并且没有暂停读取时
        //    循环处理完整命令
        while (!conn.closed() && !conn.reading_paused()) {
            // 3. 使用 peek_line() 获取命令
            auto command = buf.peek_line();

            // 4. 如果没有完整命令，退出循环
            if (!command.has_value()) break;

            // 5. 记录 consumed
            std::size_t consumed = command->size() + 1;

            // 6. 如果命令为 BIG
            //    big_count++
            //    消费当前命令
            //    调用 conn.send(payload)
            if (*command == "BIG") {
                big_count++;
                buf.retrieve(consumed);
                conn.send(payload);
                continue;
            }

            // 7. 如果命令为 PING
            //    ping_count++
            //    消费当前命令
            if (*command == "PING") {
                ping_count++;
                buf.retrieve(consumed);
                continue;
            }
            throw std::runtime_error("unknown command");
            // 8. 其他命令抛出异常
        }

        // 9. 打印 buffer.readable_bytes()
        std::cout << "[buffer readable bytes]: " << buf.readable_bytes()
                  << std::endl;
        if (callback_count == 1) {
            assert(buf.readable_bytes() == 5);
        } else if (callback_count == 2) {
            assert(buf.readable_bytes() == 0);
        }
    });

    // 9. 调用 conn.start()
    conn.start();

    // 10. 客户端一次发送 "BIG\nPING\n"
    send(client.get(), "BIG\nPING\n", 9, MSG_NOSIGNAL);

    // 11. 调用 loop.loop_once(10)
    loop.loop_once(10);

    // 12. 验证已经暂停读取
    //     big_count == 1
    //     ping_count == 0
    assert(big_count == 1);
    assert(ping_count == 0);

    // 13. 客户端恢复读取
    //     复用之前的 recv + loop_once 逻辑
    //     直到 reading_paused() == false
    char buf[8192];

    std::size_t received_bytes = 0;

    int rounds = 0;
    while (conn.reading_paused() && !conn.closed() && rounds < 5000) {
        // 1. 客户端循环 recv
        while (true) {
            ssize_t n = recv(client.get(), buf, sizeof(buf), 0);

            // 2. n > 0
            // 累加 received_bytes
            // 继续读取
            if (n > 0) {
                received_bytes += n;
                continue;
            } else if (n == 0) {
                throw std::runtime_error("unexpected EOF during recovery");
            } else {
                if (errno == EINTR)
                    continue;
                else if (errno == EAGAIN || errno == EWOULDBLOCK)
                    break;
                else
                    throw std::system_error(errno, std::generic_category(),
                                            "recv");
            }
        }

        // 7. 让服务端处理 EPOLLOUT 事件
        loop.loop_once(10);

        rounds++;
    }

    // 14. 再执行若干次事件循环
    for (int i = 0; i < 10; i++) {
        loop.loop_once(10);
    }

    // 15. 打印三个计数器
    std::cout << "[callback_count]: " << callback_count
              << " [big_count]: " << big_count
              << " [ping_count]: " << ping_count << std::endl;

    // 16. 验证 PING 是否得到执行
    assert(big_count == 1);
    assert(ping_count == 1);
    assert(callback_count == 2);

    assert(!conn.reading_paused());
    assert(!conn.closed());

    std::cout << "test pending input after resume PASS\n";
}

// 多次高低水位切换与响应顺序验证
void test_multiple_backpressure_cycles() {
    // 1. 创建 EventLoop、socketpair、UniqueFd
    EventLoop loop;

    int fds[2];
    if ((socketpair(AF_UNIX, SOCK_STREAM, 0, fds)) == -1)
        throw std::system_error(errno, std::generic_category(), "socketpair");

    UniqueFd server(fds[0]);
    UniqueFd client(fds[1]);

    // 2. 创建 TcpConnection
    TcpConnection conn(loop, std::move(server));

    int sndbuf = 4096;

    // 3. 设置 SO_SNDBUF = 4096
    if (setsockopt(conn.fd(), SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf)) ==
        -1) {
        throw std::system_error(errno, std::generic_category(), "setsockopt");
    }

    // 4. 设置客户端为非阻塞模式
    set_nonblocking(client.get());

    // 5. 创建三个不同的响应字符串
    std::string payloadA(5 * 1024 * 1024, 'A'), payloadB(5 * 1024 * 1024, 'B'),
        payloadC(5 * 1024 * 1024, 'C');

    // 6. 定义 callback_count
    int callback_count = 0;

    // 7. 定义 command_count
    int command_count = 0;

    // 8. 设置 MessageCallback
    conn.set_message_callback([&](TcpConnection& conn, Buffer& buf) {
        callback_count++;

        while (!conn.closed() && !conn.reading_paused()) {
            // 使用 peek_line() 获取命令
            auto command = buf.peek_line();

            // 如果没有完整命令，退出循环
            if (!command.has_value()) break;

            // 记录 consumed
            std::size_t consumed = command->size() + 1;

            if (*command == "BIG1") {
                command_count++;
                buf.retrieve(consumed);
                conn.send(payloadA);
                continue;
            } else if (*command == "BIG2") {
                command_count++;
                buf.retrieve(consumed);
                conn.send(payloadB);
                continue;
            } else if (*command == "BIG3") {
                command_count++;
                buf.retrieve(consumed);
                conn.send(payloadC);
                continue;
            } else if (*command == "PING") {
                command_count++;
                buf.retrieve(consumed);
                conn.send("PONG\n");
                continue;
            } else {
                // 其他命令抛出异常
                throw std::runtime_error("unknown command");
            }
        }
        std::cout << "[callback] count: " << callback_count
                  << " commands: " << command_count
                  << " input: " << buf.readable_bytes()
                  << " output: " << conn.pending_output_bytes()
                  << " paused: " << conn.reading_paused() << '\n';
    });

    // 9. conn.start()
    conn.start();

    // 10. 客户端一次发送全部四条命令
    std::string request = "BIG1\nBIG2\nBIG3\nPING\n";

    ssize_t n =
        send(client.get(), request.data(), request.size(), MSG_NOSIGNAL);

    assert(n == static_cast<ssize_t>(request.size()));

    // 11. 执行第一次事件循环
    loop.loop_once(10);

    // 12. 验证触发第一次背压
    assert(conn.reading_paused());
    assert(!conn.closed());
    assert(command_count == 1);

    // 13. 构造预期响应
    std::string expected;

    expected.reserve(payloadA.size() + payloadB.size() + payloadC.size() + 5);

    expected.append(payloadA);
    expected.append(payloadB);
    expected.append(payloadC);
    expected.append("PONG\n");

    // 14. 创建客户端接收缓冲区
    char buf[8192];

    std::string received;
    received.reserve(expected.size());

    int rounds = 0;

    // 15. 持续接收，直到所有响应接收完成
    while ((received.size() < expected.size() ||
            conn.pending_output_bytes() > 0) &&
           !conn.closed() && rounds < 20000) {
        // 保留你之前实现的 recv 循环
        // 将收到的数据追加到 received
        while (true) {
            ssize_t n = recv(client.get(), buf, sizeof(buf), 0);

            // 2. n > 0
            // 继续读取
            if (n > 0) {
                received.append(buf, n);
                continue;
            } else if (n == 0) {
                throw std::runtime_error("unexpected EOF during recovery");
            } else {
                if (errno == EINTR)
                    continue;
                else if (errno == EAGAIN || errno == EWOULDBLOCK)
                    break;
                else
                    throw std::system_error(errno, std::generic_category(),
                                            "recv");
            }
        }

        // 服务端处理事件
        loop.loop_once(10);

        rounds++;

        // 验证没有超过硬上限
        assert(conn.pending_output_bytes() <= 8 * 1024 * 1024);
    }

    // 16. 打印实验结果
    std::cout << "Callback count: " << callback_count << '\n';

    std::cout << "Command count: " << command_count << '\n';

    std::cout << "Expected bytes: " << expected.size() << '\n';

    std::cout << "Received bytes: " << received.size() << '\n';

    std::cout << "Pending bytes: " << conn.pending_output_bytes() << '\n';

    // 17. 验证响应内容与顺序
    assert(command_count == 4);
    assert(callback_count == 4);
    assert(received.size() == expected.size());
    assert(received == expected);

    // 18. 验证连接最终状态
    assert(conn.pending_output_bytes() == 0);
    assert(!conn.reading_paused());
    assert(!conn.closed());
    assert(conn.fd() >= 0);

    std::cout << "test multiple backpressure cycles PASS\n";
}

void test_backpressure_with_half_close() {
    // 1. 创建 EventLoop、socketpair、UniqueFd
    EventLoop loop;

    int fds[2];
    if ((socketpair(AF_UNIX, SOCK_STREAM, 0, fds)) == -1)
        throw std::system_error(errno, std::generic_category(), "socketpair");

    UniqueFd server(fds[0]);
    UniqueFd client(fds[1]);

    // 2. 创建 TcpConnection
    TcpConnection conn(loop, std::move(server));

    int sndbuf = 4096;

    // 3. 设置 SO_SNDBUF = 4096
    if (setsockopt(conn.fd(), SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf)) ==
        -1) {
        throw std::system_error(errno, std::generic_category(), "setsockopt");
    }

    // 4. 设置客户端为非阻塞模式
    set_nonblocking(client.get());

    // 5. 创建三个不同的响应字符串
    std::string payloadA(5 * 1024 * 1024, 'A'), payloadB(5 * 1024 * 1024, 'B'),
        payloadC(5 * 1024 * 1024, 'C');

    // 6. 定义 callback_count
    int callback_count = 0;

    // 7. 定义 command_count
    int command_count = 0;

    // 8. 设置 MessageCallback
    conn.set_message_callback([&](TcpConnection& conn, Buffer& buf) {
        callback_count++;

        while (!conn.closed() && !conn.reading_paused()) {
            // 使用 peek_line() 获取命令
            auto command = buf.peek_line();

            // 如果没有完整命令，退出循环
            if (!command.has_value()) break;

            // 记录 consumed
            std::size_t consumed = command->size() + 1;

            if (*command == "BIG1") {
                command_count++;
                buf.retrieve(consumed);
                conn.send(payloadA);
                continue;
            } else if (*command == "BIG2") {
                command_count++;
                buf.retrieve(consumed);
                conn.send(payloadB);
                continue;
            } else if (*command == "BIG3") {
                command_count++;
                buf.retrieve(consumed);
                conn.send(payloadC);
                continue;
            } else if (*command == "PING") {
                command_count++;
                buf.retrieve(consumed);
                conn.send("PONG\n");
                continue;
            } else {
                // 其他命令抛出异常
                throw std::runtime_error("unknown command");
            }
        }
        std::cout << "[callback] count: " << callback_count
                  << " commands: " << command_count
                  << " input: " << buf.readable_bytes()
                  << " output: " << conn.pending_output_bytes()
                  << " paused: " << conn.reading_paused() << '\n';
    });

    // 9. conn.start()
    conn.start();

    // 10. 客户端一次发送全部四条命令
    std::string request = "BIG1\nBIG2\nBIG3\nPING\n";

    ssize_t n =
        send(client.get(), request.data(), request.size(), MSG_NOSIGNAL);

    assert(n == static_cast<ssize_t>(request.size()));

    if (shutdown(client.get(), SHUT_WR) == -1) {
        throw std::system_error(errno, std::generic_category(), "shutdown");
    }

    // 11. 执行第一次事件循环
    loop.loop_once(10);

    std::cout << "After first loop:\n";
    std::cout << "Command count: " << command_count << '\n';
    std::cout << "Pending bytes: " << conn.pending_output_bytes() << '\n';
    std::cout << "Reading paused: " << conn.reading_paused() << '\n';
    std::cout << "Closed: " << conn.closed() << std::endl;

    assert(!conn.closed());
    assert(conn.reading_paused());
    assert(command_count == 1);

    // 13. 构造预期响应
    std::string expected;

    expected.reserve(payloadA.size() + payloadB.size() + payloadC.size() + 5);

    expected.append(payloadA);
    expected.append(payloadB);
    expected.append(payloadC);
    expected.append("PONG\n");

    // 14. 创建客户端接收缓冲区
    char buf[8192];

    std::string received;
    received.reserve(expected.size());

    int rounds = 0;

    bool client_eof = false;

    // 15. 持续接收，直到所有响应接收完成
    while (!client_eof && rounds < 20000) {
        // 保留你之前实现的 recv 循环
        // 将收到的数据追加到 received
        while (true) {
            ssize_t n = recv(client.get(), buf, sizeof(buf), 0);

            // 2. n > 0 继续读取
            if (n > 0) {
                received.append(buf, n);
                continue;
            } else if (n == 0) {
                client_eof = true;
                break;
            } else {
                if (errno == EINTR)
                    continue;
                else if (errno == EAGAIN || errno == EWOULDBLOCK)
                    break;
                else
                    throw std::system_error(errno, std::generic_category(),
                                            "recv");
            }
        }

        // 服务端处理事件
        loop.loop_once(10);

        rounds++;

        // 验证没有超过硬上限
        assert(conn.pending_output_bytes() <= 8 * 1024 * 1024);
    }

    // 16. 打印实验结果
    std::cout << "Callback count: " << callback_count << '\n';

    std::cout << "Command count: " << command_count << '\n';

    std::cout << "Expected bytes: " << expected.size() << '\n';

    std::cout << "Received bytes: " << received.size() << '\n';

    std::cout << "Pending bytes: " << conn.pending_output_bytes() << '\n';

    // 17. 验证响应内容与顺序
    assert(command_count == 4);
    assert(callback_count == 4);
    assert(received.size() == expected.size());
    assert(received == expected);

    // 18. 验证连接最终状态
    assert(conn.pending_output_bytes() == 0);
    assert(conn.closed());
    assert(conn.fd() == -1);
    assert(client_eof);

    std::cout << "test backpressure with half close PASS\n";
}

int main() {
    // test_output_buffer_growth();
    test_output_buffer_hard_limit();
    test_high_water_mark();
    test_low_water_mark_recovery();
    test_read_pause_and_resume();
    test_pending_input_after_resume();
    test_multiple_backpressure_cycles();
    test_backpressure_with_half_close();

    std::cout << "All backpressure tests PASS\n";
}