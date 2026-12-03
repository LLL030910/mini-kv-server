#include "event_loop.h"
#include "io_utils.h"
#include <cassert>
#include <fcntl.h>
#include <iostream>
#include <sys/socket.h>

void drain_read(int fd, std::string &received) {
    char buf[4];
    while (true) {
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n > 0) {
            std::cout << "recv: " << std::string(buf, n) << '\n';
            received.append(buf, static_cast<std::size_t>(n));
        } else if (n == 0) {
            return;
        } else {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return;
            }
            throw std::system_error(errno, std::generic_category(), "recv");
        }
    }
}

void test_channel_registration() {
    // 1. 创建 socketpair
    // 使用 UniqueFd 管理两个 socket
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }
    UniqueFd receiver(fds[0]);
    UniqueFd sender(fds[1]);

    // 2. 创建 EventLoop
    EventLoop loop;

    // 3. 创建 Channel
    // 绑定 receiver 的 fd
    // 启用 EPOLLIN 和 EPOLLET
    Channel channel(receiver.get());
    channel.enable_reading();
    channel.enable_et();

    // 4. 验证初始 channel_count() == 0
    assert(loop.channel_count() == 0);

    // 5. 调用 add_channel()
    loop.add_channel(channel);

    // 6. 验证 channel_count() == 1
    // 验证 has_channel() == true
    assert(loop.channel_count() == 1);
    assert(loop.has_channel(channel.fd()));

    // 7. 尝试重复注册同一个 Channel
    // 验证是否抛出 std::logic_error
    bool caught = false;
    try {
        loop.add_channel(channel);
    } catch (const std::logic_error &) {
        caught = true;
    }
    assert(caught);
    assert(loop.channel_count() == 1);

    // 8. 创建另一个 Channel
    // 使用与原 Channel 相同的 fd
    // 尝试 update_channel()
    // 验证是否抛出 std::logic_error
    Channel channel2(receiver.get());
    caught = false;
    try {
        loop.update_channel(channel2);
    } catch (const std::logic_error &) {
        caught = true;
    }
    assert(caught);
    assert(loop.channel_count() == 1);
    // 尝试 remove_channel()
    // 验证是否抛出 std::logic_error
    caught = false;
    try {
        loop.remove_channel(channel2);
    } catch (const std::logic_error &) {
        caught = true;
    }
    assert(caught);
    assert(loop.channel_count() == 1);

    // 9. 正常移除原 Channel
    loop.remove_channel(channel);

    // 10. 验证 channel_count() == 0
    assert(loop.channel_count() == 0);
    // 验证 has_channel() == false
    assert(!loop.has_channel(channel.fd()));

    // 11. 验证 socket 仍然有效
    assert(fcntl(channel.fd(), F_GETFD) != -1);

    std::cout << "PASS: channel registration\n";
}

void test_add_channel_rollback() {
    // 1. 创建 EventLoop
    EventLoop loop;

    // 2. 创建 fd 为 -1 的 Channel
    Channel channel(-1);

    // 3. 启用读事件
    channel.enable_reading();

    // 4. 尝试调用 add_channel()
    // 捕获 std::system_error
    bool caught = false;
    try {
        loop.add_channel(channel);
    } catch (const std::system_error &e) {
        caught = true;
        // 5. 验证异常的错误码是否为 EBADF
        assert(e.code().value() == EBADF);
    }
    assert(caught);
    // 6. 验证 channel_count() == 0
    assert(loop.channel_count() == 0);

    // 7. 验证 has_channel(-1) == false
    assert(loop.has_channel(-1) == false);

    std::cout << "PASS: add channel rollback\n";
}

void test_single_channel() {
    // 1. 创建 socketpair
    // 使用 UniqueFd 管理 sender 和 receiver
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }
    UniqueFd receiver(fds[0]);
    UniqueFd sender(fds[1]);

    // 2. 设置 receiver 为非阻塞
    set_nonblocking(receiver.get());

    // 3. 创建 EventLoop
    EventLoop loop;

    // 4. 创建 Channel
    // 启用 EPOLLIN 和 EPOLLET
    Channel channel(receiver.get());
    channel.enable_reading();
    channel.enable_et();

    // 5. 定义两个变量
    std::string received;
    int read_count = 0;

    // 6. 注册读回调
    // read_count++
    // 调用 drain_read() 读取全部数据
    channel.set_read_callback([&received, &read_count, &channel]() {
        read_count++;
        drain_read(channel.fd(), received);
    });

    // 7. 调用 loop.add_channel()
    loop.add_channel(channel);

    // 8. sender 发送 HelloWorld
    ssize_t sent = send(sender.get(), "HelloWorld", 10, 0);
    assert(sent == 10);

    // 9. 调用 loop.loop_once(1000)
    int n = loop.loop_once(1000);

    // 10. 验证：
    // 返回的就绪事件数 == 1
    assert(n == 1);
    // received == "HelloWorld"
    assert(received == "HelloWorld");
    // read_count == 1
    assert(read_count == 1);

    // 11. 再次调用 loop.loop_once(0)
    n = loop.loop_once(0);
    // 验证返回值 == 0
    assert(n == 0);

    // 12. 移除 Channel
    loop.remove_channel(channel);

    std::cout << "PASS: single channel event loop\n";
}

void test_multiple_channels() {
    // 1. 创建两组 socketpair
    // receiver_a、sender_a
    // receiver_b、sender_b
    int fds1[2], fds2[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds1) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }
    UniqueFd receiver_a(fds1[0]);
    UniqueFd sender_a(fds1[1]);
    set_nonblocking(receiver_a.get());
    // 2. 将两个 receiver 设置为非阻塞
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds2) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }
    UniqueFd receiver_b(fds2[0]);
    UniqueFd sender_b(fds2[1]);
    set_nonblocking(receiver_b.get());

    // 3. 创建一个 EventLoop
    EventLoop loop;

    // 4. 创建两个 Channel
    // 分别启用 EPOLLIN 和 EPOLLET
    Channel channel_a(receiver_a.get());
    Channel channel_b(receiver_b.get());
    channel_a.enable_reading();
    channel_a.enable_et();
    channel_b.enable_reading();
    channel_b.enable_et();

    // 5. 定义两个接收字符串和两个计数器
    std::string received_a, received_b;
    int read_count_a = 0, read_count_b = 0;

    // 6. 分别设置两个 Channel 的读回调
    channel_a.set_read_callback([&received_a, &read_count_a, &channel_a]() {
        read_count_a++;
        drain_read(channel_a.fd(), received_a);
    });
    channel_b.set_read_callback([&received_b, &read_count_b, &channel_b]() {
        read_count_b++;
        drain_read(channel_b.fd(), received_b);
    });

    // 7. 将两个 Channel 注册到同一个 EventLoop
    loop.add_channel(channel_a);
    loop.add_channel(channel_b);

    // 8. 验证 channel_count() == 2
    assert(loop.channel_count() == 2);

    // 9. sender_a 发送 "Hello A"
    // sender_b 发送 "Hello B"
    ssize_t sent = send(sender_a.get(), "Hello A", 7, 0);
    assert(sent == 7);
    sent = send(sender_b.get(), "Hello B", 7, 0);
    assert(sent == 7);

    // 10. 调用 loop_once()  允许有限次数的循环等待
    for (int round = 0; round < 5; ++round) {
        if (received_a == "Hello A" && received_b == "Hello B") {
            break;
        }
        loop.loop_once(1000);
    }

    // 11. 验证两个字符串内容正确
    assert(received_a == "Hello A");
    assert(received_b == "Hello B");
    // 两个读回调分别执行一次
    assert(read_count_a == 1);
    assert(read_count_b == 1);

    // 12. 验证 loop_once(0) == 0
    int n = loop.loop_once(0);
    assert(n == 0);

    // 13. 移除两个 Channel
    loop.remove_channel(channel_a);
    loop.remove_channel(channel_b);

    // 验证 channel_count() == 0
    assert(loop.channel_count() == 0);

    std::cout << "PASS: multiple channels\n";
}

void test_update_channel() {
    // 1. 创建 socketpair
    // 使用 UniqueFd 管理两个 fd
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }
    UniqueFd receiver(fds[0]);
    UniqueFd sender(fds[1]);

    // 2. 设置 receiver 为非阻塞
    set_nonblocking(receiver.get());

    // 3. 创建 EventLoop 和 Channel
    EventLoop loop;
    Channel channel(receiver.get());

    // 4. 仅启用 EPOLLIN 和 EPOLLET
    channel.enable_reading();
    channel.enable_et();

    // 5. 定义 int write_count = 0;
    int write_count = 0;

    // 6. 注册写回调
    // 写回调中只执行 write_count++
    // 不需要实际调用 send()
    channel.set_write_callback([&write_count]() { write_count++; });

    // 7. 注册 Channel
    loop.add_channel(channel);

    // 8. 调用 loop_once(0)
    int n = loop.loop_once(0);
    // 验证 n == 0
    assert(n == 0);
    // 验证 write_count == 0
    assert(write_count == 0);

    // 9. 调用 channel.enable_writing()
    // 注意：暂时不调用 update_channel()
    channel.enable_writing();

    // 10. 调用 loop_once(0)
    n = loop.loop_once(0);
    // 验证 n == 0
    assert(n == 0);
    // 验证 write_count == 0
    assert(write_count == 0);

    // 11. 调用 loop.update_channel(channel)
    loop.update_channel(channel);

    // 12. 调用 loop_once(1000)
    n = loop.loop_once(0);
    // 验证 n == 1
    assert(n == 1);
    // 验证 write_count == 1
    assert(write_count == 1);

    // 13. 调用 channel.disable_writing()
    channel.disable_writing();
    // 调用 loop.update_channel(channel)
    loop.update_channel(channel);

    // 14. 调用 loop_once(0)
    n = loop.loop_once(0);
    // 验证 n == 0
    assert(n == 0);
    // 验证 write_count == 1
    assert(write_count == 1);

    // 15. 再次启用 EPOLLOUT
    channel.enable_writing();
    // 调用 loop.update_channel(channel)
    loop.update_channel(channel);

    // 16. 调用 loop_once(1000)
    n = loop.loop_once(0);
    // 验证 n == 1
    assert(n == 1);
    // 验证 write_count == 2
    assert(write_count == 2);

    // 17. 移除 Channel
    loop.remove_channel(channel);

    std::cout << "PASS: update channel\n";
}

void test_loop_quit() {
    // 1. 创建 socketpair
    // 设置 receiver 为非阻塞
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }
    UniqueFd receiver(fds[0]);
    UniqueFd sender(fds[1]);
    set_nonblocking(receiver.get());

    // 2. 创建 EventLoop 和 Channel
    // 启用 EPOLLIN 和 EPOLLET
    EventLoop loop;
    Channel channel(receiver.get());
    channel.enable_reading();
    channel.enable_et();

    // 3. 定义接收字符串和 read_count
    std::string received;
    int read_count = 0;

    // 4. 注册读回调
    // read_count++
    // drain_read()
    // loop.quit()
    channel.set_read_callback([&received, &read_count, &channel, &loop]() {
        read_count++;
        drain_read(channel.fd(), received);
        loop.quit();
    });

    // 5. 注册 Channel
    loop.add_channel(channel);

    // 6. sender 发送 "Hello"
    ssize_t sent = send(sender.get(), "Hello", 5, 0);
    assert(sent == 5);

    // 7. 调用 loop.loop()
    loop.loop();

    // 8. 验证 received == "Hello"
    assert(received == "Hello");
    // 验证 read_count == 1
    assert(read_count == 1);

    // 9. sender 再次发送 "World"
    sent = send(sender.get(), "World", 5, 0);
    assert(sent == 5);

    // 10. 再次调用 loop.loop()
    loop.loop();

    // 11. 验证 received == "HelloWorld"
    assert(received == "HelloWorld");
    // 验证 read_count == 2
    assert(read_count == 2);

    // 12. 移除 Channel
    loop.remove_channel(channel);

    std::cout << "PASS: loop quit and restart\n";
}

void test_loop_exception() {
    // 1. 创建 socketpair、EventLoop 和 Channel
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }
    UniqueFd receiver(fds[0]);
    UniqueFd sender(fds[1]);

    EventLoop loop;
    Channel channel(receiver.get());

    // 2. 设置 receiver 为非阻塞
    // 启用 EPOLLIN 和 EPOLLET
    set_nonblocking(receiver.get());
    channel.enable_reading();
    channel.enable_et();

    // 3. 注册一个会主动抛出异常的读回调
    // 先 drain_read()，再抛出 runtime_error
    std::string received;
    channel.set_read_callback([&received, &channel]() {
        drain_read(channel.fd(), received);
        throw std::runtime_error("callback failed");
    });

    // 4. 注册 Channel
    loop.add_channel(channel);

    // 5. sender 发送数据
    ssize_t sent = send(sender.get(), "Hello", 5, 0);
    assert(sent == 5);

    // 6. 调用 loop.loop()
    // 捕获 std::runtime_error
    // 验证确实捕获到异常
    bool caught = false;
    try {
        loop.loop();
    } catch (const std::runtime_error &e) {
        caught = true;
        assert(std::string(e.what()) == "callback failed");
    }
    assert(caught);

    // 7. 替换读回调
    // 新回调正常读取数据，并调用 quit()
    channel.set_read_callback([&received, &channel, &loop]() {
        drain_read(channel.fd(), received);
        loop.quit();
    });

    // 8. sender 再次发送数据
    sent = send(sender.get(), "World", 5, 0);
    assert(sent == 5);

    // 9. 再次调用 loop.loop()
    caught = false;
    try {
        loop.loop();
    } catch (const std::runtime_error &e) {
        caught = true;
    }
    assert(!caught);

    // 10. 验证新回调正常执行
    // 验证接收的数据正确
    assert(received == "HelloWorld");

    // 11. 移除 Channel
    loop.remove_channel(channel);

    std::cout << "PASS: loop exception recovery\n";
}

void test_remove_channel_during_dispatch() {
    // 1. 创建两组 socketpair
    int fds1[2], fds2[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds1) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }
    UniqueFd receiver_a(fds1[0]);
    UniqueFd sender_a(fds1[1]);
    set_nonblocking(receiver_a.get());
    // 2. 将两个 receiver 设置为非阻塞
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds2) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }
    UniqueFd receiver_b(fds2[0]);
    UniqueFd sender_b(fds2[1]);
    set_nonblocking(receiver_b.get());

    // 3. 创建 EventLoop
    EventLoop loop;

    // 4. 创建 Channel A 和 Channel B
    // 启用 EPOLLIN 和 EPOLLET
    Channel channel_a(receiver_a.get());
    Channel channel_b(receiver_b.get());
    channel_a.enable_reading();
    channel_a.enable_et();
    channel_b.enable_reading();
    channel_b.enable_et();

    // 5. 定义接收字符串和回调计数器
    std::string received_a, received_b;
    int read_count_a = 0;
    int read_count_b = 0;

    // 6. 注册 A 的读回调
    // read_count_a++
    // drain_read()
    // 移除 Channel B
    channel_a.set_read_callback(
        [&received_a, &read_count_a, &channel_a, &loop, &channel_b]() {
            read_count_a++;
            drain_read(channel_a.fd(), received_a);
            if (loop.has_channel(channel_b.fd())) {
                loop.remove_channel(channel_b);
            }
        });

    // 7. 注册 B 的读回调
    // read_count_b++
    // drain_read()
    // 移除 Channel A
    channel_b.set_read_callback(
        [&received_b, &read_count_b, &channel_b, &loop, &channel_a]() {
            read_count_b++;
            drain_read(channel_b.fd(), received_b);
            if (loop.has_channel(channel_a.fd())) {
                loop.remove_channel(channel_a);
            }
        });

    // 8. 将两个 Channel 注册到 EventLoop
    loop.add_channel(channel_a);
    loop.add_channel(channel_b);

    // 9. 两个 sender 分别发送 "Hello A" 和 "Hello B"
    ssize_t sent = send(sender_a.get(), "Hello A", 7, 0);
    assert(sent == 7);
    sent = send(sender_b.get(), "Hello B", 7, 0);
    assert(sent == 7);

    // 10. 调用 loop.loop_once(1000)
    int n = loop.loop_once(1000);

    // 11. 验证返回值为 2
    assert(n == 2);

    // 12. 验证 read_count_a + read_count_b == 1
    assert(read_count_a + read_count_b == 1);

    if (read_count_b == 0) {
        assert(received_b.empty());
        drain_read(channel_b.fd(), received_b);
        assert(received_b == "Hello B");
    } else {
        assert(received_a.empty());
        drain_read(channel_a.fd(), received_a);
        assert(received_a == "Hello A");
    }

    // 13. 验证 channel_count() == 1
    assert(loop.channel_count() == 1);

    // 14. 验证两个 Channel 对应的 fd 仍然有效
    assert(fcntl(channel_a.fd(), F_GETFD) != -1);
    assert(fcntl(channel_b.fd(), F_GETFD) != -1);

    // 15. 验证 loop_once(0) == 0
    n = loop.loop_once(0);
    assert(n == 0);

    // 16. 移除剩余的 Channel
    if (loop.has_channel(channel_a.fd())) {
        loop.remove_channel(channel_a);
    } else {
        loop.remove_channel(channel_b);
    }

    // 17. 验证 channel_count() == 0
    assert(loop.channel_count() == 0);

    std::cout << "PASS: remove channel during dispatch\n";
}
int main() {
    test_channel_registration();
    test_add_channel_rollback();
    test_single_channel();
    test_multiple_channels();
    test_update_channel();
    test_loop_quit();
    test_loop_exception();
    test_remove_channel_during_dispatch();
}