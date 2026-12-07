#include "channel.h"
#include "epoll_poller.h"
#include "event_loop.h"
#include "io_utils.h"
#include "unique_fd.h"
#include <cassert>
#include <iostream>
#include <memory>
#include <sys/socket.h>
#include <system_error>

std::string receive_available(int fd) {
    // 1：定义接收缓冲区
    char buf[1024];
    std::string received;
    while (true) {
        ssize_t m = recv(fd, buf, sizeof(buf), 0);
        if (m > 0) {
            received.append(buf, static_cast<std::size_t>(m));
            continue;
        }
        if (m == 0) {
            break;
        }
        if (errno == EINTR) {
            continue;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK)
            break;
        throw std::system_error(errno, std::generic_category(), "recv");
    }
    return received;
}

void test_stale_epoll_event() {
    EpollPoller poller;

    int fds[2];

    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }

    UniqueFd old_receiver(fds[0]);
    UniqueFd old_sender(fds[1]);

    poller.add(old_receiver.get(), EPOLLIN);

    send(old_sender.get(), "Hello", 5, 0);
    int n = poller.wait(1000);
    std::cout << "epoll_wait return: " << n << std::endl;
    const epoll_event &event = poller.active_event(0);

    std::cout << "active event fd: " << event.data.fd << ", address: " << &event
              << std::endl;

    int old_receiver_fd = old_receiver.get();
    poller.remove(old_receiver.get());
    old_receiver.reset();

    int new_fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, new_fds) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }
    UniqueFd new_receiver(new_fds[0]);
    UniqueFd new_sender(new_fds[1]);

    std::cout << "old receiver fd: " << old_receiver_fd
              << ", new receiver fd: " << new_receiver.get() << std::endl;
    poller.add(new_receiver.get(), EPOLLIN);

    std::cout << "active event fd: " << poller.active_event(0).data.fd
              << ", address: " << &(poller.active_event(0)) << std::endl;
    assert(poller.wait(0) == 0);
}

void test_registration_id() {
    EpollPoller poller;

    int fds[2];

    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }

    UniqueFd receiver(fds[0]);
    UniqueFd sender(fds[1]);

    poller.add(receiver.get(), EPOLLIN, 1001);

    send(sender.get(), "Hello", 5, 0);

    int n = poller.wait(1000);
    std::cout << "active event u64: " << poller.active_event(0).data.u64
              << std::endl;
    poller.remove(receiver.get());
}

void test_modify_keeps_id() {
    EpollPoller poller;

    int fds[2];

    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }

    UniqueFd receiver(fds[0]);
    UniqueFd sender(fds[1]);

    uint64_t registration_id = 1001;
    poller.add(receiver.get(), EPOLLIN, registration_id);
    int n = poller.wait(0);
    assert(n == 0);

    poller.modify(receiver.get(), EPOLLIN | EPOLLOUT, registration_id);
    n = poller.wait(1000);
    assert(n == 1);
    assert(poller.active_event(0).events & EPOLLOUT);
    assert(poller.active_event(0).data.u64 == registration_id);

    poller.modify(receiver.get(), EPOLLIN, registration_id);
    n = poller.wait(0);
    assert(n == 0);

    send(sender.get(), "Hello", 5, 0);
    n = poller.wait(1000);
    assert(n == 1);
    assert(poller.active_event(0).events & EPOLLIN);
    assert(poller.active_event(0).data.u64 == registration_id);

    poller.remove(receiver.get());
    std::cout << "Pass modify keeps id\n";
}

void test_reregister_channel() {
    EventLoop loop;

    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }
    UniqueFd receiver(fds[0]);
    UniqueFd sender(fds[1]);

    set_nonblocking(receiver.get());

    int callback = 0;
    std::string received;
    Channel channel(receiver.get());
    channel.enable_reading();
    channel.enable_et();
    channel.set_read_callback([&callback, &channel, &received]() {
        char buf[4096];
        while (true) {
            ssize_t n = recv(channel.fd(), buf, sizeof(buf), 0);
            if (n > 0) {
                received.append(buf, n);
                continue;
            } else if (n == 0) {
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
                    std::cerr << "Client " << channel.fd() << " recv error: "
                              << std::generic_category().message(errno) << '\n';
                    return;
                }
            }
        }

        callback++;
    });

    loop.add_channel(channel);

    send(sender.get(), "Hello", 5, 0);
    loop.loop_once(1000);
    assert(callback == 1);
    assert(received == "Hello");

    loop.remove_channel(channel);

    send(sender.get(), "World", 5, 0);
    loop.loop_once(0);
    assert(callback == 1);

    loop.add_channel(channel);
    loop.loop_once(1000);
    assert(callback == 2);
    assert(received == "HelloWorld");

    loop.remove_channel(channel);
    assert(loop.channel_count() == 0);

    std::cout << "Pass reregister channel\n";
}

void test_stale_event_dispatch() {
    EventLoop loop;

    // socketpair A
    int fdsa[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fdsa) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }
    UniqueFd receiver_a(fdsa[0]);
    UniqueFd sender_a(fdsa[1]);

    // socketpair B
    int fdsb[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fdsb) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }
    UniqueFd receiver_b(fdsb[0]);
    UniqueFd sender_b(fdsb[1]);

    Channel channel_a(receiver_a.get());
    set_nonblocking(channel_a.fd());
    channel_a.enable_et();
    channel_a.enable_reading();

    Channel channel_b(receiver_b.get());
    set_nonblocking(channel_b.fd());
    channel_b.enable_et();
    channel_b.enable_reading();

    UniqueFd new_receiver;
    UniqueFd new_sender;

    std::unique_ptr<Channel> new_channel;

    int old_callback_count = 0;
    int new_callback_count = 0;

    bool replaced = false;

    std::string new_received;

    auto replace_channel = [&](Channel &victim, UniqueFd &victim_receiver) {
        // 1. 注销 victim
        loop.remove_channel(victim);

        // 2. 保存 victim 的原始 fd
        int victim_fd = victim.fd();

        // 3. reset() 关闭 victim_receiver
        victim_receiver.reset();

        // 4. 创建新的 socketpair
        int fds[2];
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == -1) {
            throw std::system_error(errno, std::generic_category(),
                                    "socketpair");
        }
        new_receiver = UniqueFd(fds[0]);
        new_sender = UniqueFd(fds[1]);

        // 5. 验证 new_receiver 复用了原来的 fd
        assert(new_receiver.get() == victim_fd);

        // 6. 设置 new_receiver 为非阻塞
        set_nonblocking(new_receiver.get());

        // 7. 创建 new_channel
        new_channel = std::make_unique<Channel>(new_receiver.get());
        // 8. 开启 EPOLLIN 和 EPOLLET
        new_channel->enable_et();
        new_channel->enable_reading();

        // 9. 设置读回调，增加 new_callback_count
        //    并读取数据直到 EAGAIN

        new_channel->set_read_callback([&]() {
            new_callback_count++;
            new_received = receive_available(new_channel->fd());
        });

        // 10. 注册 new_channel
        loop.add_channel(*new_channel);
    };

    channel_a.set_read_callback([&]() {
        ++old_callback_count;

        // 读取 A 的数据，直到 EAGAIN
        std::string received = receive_available(channel_a.fd());
        assert(received == "A");

        if (!replaced) {
            replaced = true;

            replace_channel(channel_b, receiver_b);
        }
    });

    channel_b.set_read_callback([&]() {
        ++old_callback_count;

        // 读取 B 的数据，直到 EAGAIN
        receive_available(channel_b.fd());

        if (!replaced) {
            replaced = true;

            replace_channel(channel_a, receiver_a);
        }
    });

    loop.add_channel(channel_a);
    loop.add_channel(channel_b);

    send(sender_a.get(), "A", 1, 0);
    send(sender_b.get(), "B", 1, 0);

    int n = loop.loop_once(1000);

    assert(n == 2);
    assert(replaced);
    assert(old_callback_count == 1);
    assert(new_callback_count == 0);
    assert(loop.channel_count() == 2);
    assert(new_received.empty());
    assert(new_receiver.get() >= 0);
    assert(new_sender.get() >= 0);

    ssize_t sent = send(new_sender.get(), "New", 3, 0);
    assert(sent == 3);

    n = loop.loop_once(1000);
    assert(n == 1);
    assert(old_callback_count == 1);
    assert(new_callback_count == 1);
    assert(new_received == "New");

    if (receiver_a.get() >= 0) {
        loop.remove_channel(channel_a);
    }

    if (receiver_b.get() >= 0) {
        loop.remove_channel(channel_b);
    }

    loop.remove_channel(*new_channel);
    assert(loop.channel_count() == 0);

    std::cout << "Pass stale event dispatch\n";
}

int main() {
    test_stale_epoll_event();
    test_registration_id();
    test_modify_keeps_id();
    test_reregister_channel();
    test_stale_event_dispatch();
}