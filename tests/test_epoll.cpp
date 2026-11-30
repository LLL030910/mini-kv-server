#include "io_utils.h"
#include "unique_fd.h"

#include <cassert>
#include <cerrno>
#include <iostream>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <system_error>
#include <unistd.h>

void test_epoll_basic() {
    // 1:
    // 创建两对 socketpair
    // 使用 UniqueFd 管理四个 fd
    int fds1[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds1) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }
    UniqueFd receiver1(fds1[0]);
    UniqueFd sender1(fds1[1]);

    int fds2[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds2) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }
    UniqueFd receiver2(fds2[0]);
    UniqueFd sender2(fds2[1]);

    // 2: 将两个 receiver 设置为非阻塞模式
    set_nonblocking(receiver1.get());
    set_nonblocking(receiver2.get());

    // 3:
    // 使用 epoll_create1 创建 epoll 实例
    // 使用 UniqueFd 管理 epfd
    int raw_epfd = epoll_create1(EPOLL_CLOEXEC);
    if (raw_epfd == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_create1");
    }
    UniqueFd epfd(raw_epfd);

    // 4:
    // 将两个 receiver 注册到 epoll 中
    // 监听 EPOLLIN
    epoll_event ev{};
    ev.events = EPOLLIN;
    ev.data.fd = receiver1.get();
    if (epoll_ctl(epfd.get(), EPOLL_CTL_ADD, receiver1.get(), &ev) == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_ctl ADD");
    }

    ev.events = EPOLLIN;
    ev.data.fd = receiver2.get();
    if (epoll_ctl(epfd.get(), EPOLL_CTL_ADD, receiver2.get(), &ev) == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_ctl ADD");
    }

    // 5:
    // 调用 epoll_wait，timeout 设置为 0
    // 验证没有数据时返回 0
    epoll_event events[8];
    int n = epoll_wait(epfd.get(), events, 8, 0);
    assert(n == 0);

    // 6:
    // 向 sender A 写入 "Hello"
    ssize_t sent = send(sender1.get(), "Hello", 5, 0);
    assert(sent == 5);

    // 7:
    // 再次调用 epoll_wait
    // 验证返回值为 1
    // 验证 data.fd 为 receiver A
    // 验证 events 包含 EPOLLIN
    n = epoll_wait(epfd.get(), events, 8, 0);
    assert(n == 1);
    assert(events[0].data.fd == receiver1.get());
    assert(events[0].events & EPOLLIN);

    // 8:
    // 使用 recv 读取 receiver A 的数据
    // 打印读取结果
    char buf[1024];
    ssize_t m = recv(receiver1.get(), buf, sizeof(buf), 0);
    assert(m == 5);
    assert(std::string(buf, m) == "Hello");

    // 9:
    // 再次调用 epoll_wait
    // 验证没有剩余事件
    n = epoll_wait(epfd.get(), events, 8, 1);
    assert(n == 0);

    // 10:
    // 分别向 sender A 和 sender B 写入数据
    // 验证两个 receiver 都可以被检测到
    send(sender1.get(), "Hello", 5, 0);
    send(sender2.get(), "Hello", 5, 0);
    n = epoll_wait(epfd.get(), events, 8, 1);
    assert(n == 2);

    bool found1 = false;
    bool found2 = false;

    for (int i = 0; i < n; ++i) {
        assert(events[i].events & EPOLLIN);
        if (events[i].data.fd == receiver1.get()) {
            found1 = true;
        } else if (events[i].data.fd == receiver2.get()) {
            found2 = true;
        }
    }
    assert(found1 && found2);

    std::cout << "Test Epoll pass\n";
}

void test_level_triggered() {
    std::cout << "\n=== LT Test ===\n";

    // 1:
    // 创建一对 socketpair
    // 使用 UniqueFd 管理 sender 和 receiver
    // 设置 receiver 为非阻塞模式
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }
    UniqueFd receiver(fds[0]);
    UniqueFd sender(fds[1]);

    set_nonblocking(receiver.get());

    // 2:
    // 创建 epoll 实例
    // 注册 receiver 的 EPOLLIN
    int raw_epfd = epoll_create1(EPOLL_CLOEXEC);
    if (raw_epfd == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_create1");
    }
    UniqueFd epfd(raw_epfd);
    epoll_event ev{};
    ev.events = EPOLLIN;
    ev.data.fd = receiver.get();
    if (epoll_ctl(epfd.get(), EPOLL_CTL_ADD, receiver.get(), &ev) == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_ctl ADD");
    }

    // 3:
    // sender 发送 "ABCDEFGHIJ"
    // 共 10 字节
    ssize_t sent = send(sender.get(), "ABCDEFGHIJ", 10, 0);
    assert(sent == 10);

    // 4:
    // 第一次 epoll_wait
    // 验证返回 1，包含 EPOLLIN
    epoll_event events[8];
    int n = epoll_wait(epfd.get(), events, 8, 0);
    assert(n == 1);
    assert(events[0].data.fd == receiver.get());
    assert(events[0].events & EPOLLIN);

    // 5:
    // 不调用 recv
    // 再次 epoll_wait
    // 验证仍然返回 1
    n = epoll_wait(epfd.get(), events, 8, 0);
    assert(n == 1);
    assert(events[0].data.fd == receiver.get());
    assert(events[0].events & EPOLLIN);

    // 6:
    // recv 仅读取 3 字节
    // 验证读取结果为 "ABC"
    char buf[1024];
    ssize_t m = recv(receiver.get(), buf, 3, 0);
    assert(m == 3);
    assert(std::string(buf, m) == "ABC");

    // 7:
    // 再次 epoll_wait
    // 验证仍然返回 1
    n = epoll_wait(epfd.get(), events, 8, 0);
    assert(n == 1);
    assert(events[0].data.fd == receiver.get());
    assert(events[0].events & EPOLLIN);

    // 8:
    // recv 读取剩余 7 字节
    // 验证结果为 "DEFGHIJ"
    m = recv(receiver.get(), buf, sizeof(buf), 0);
    assert(m == 7);
    assert(std::string(buf, m) == "DEFGHIJ");

    // 9:
    // 再次 epoll_wait
    // 验证返回 0
    n = epoll_wait(epfd.get(), events, 8, 0);
    assert(n == 0);

    // 10:
    // 再次调用 recv
    // 验证返回 -1
    // errno 为 EAGAIN 或 EWOULDBLOCK
    m = recv(receiver.get(), buf, sizeof(buf), 0);
    assert(m == -1);
    assert(errno == EAGAIN || errno == EWOULDBLOCK);

    // 11:
    // sender 再次发送 "Hello"
    // 不重新注册 receiver
    // 验证 epoll_wait 再次返回 1
    sent = send(sender.get(), "Hello", 5, 0);
    assert(sent == 5);

    n = epoll_wait(epfd.get(), events, 8, 0);

    assert(n == 1);
    assert(events[0].data.fd == receiver.get());
    assert(events[0].events & EPOLLIN);

    std::cout << "Test LT pass\n";
}

void test_epoll_modify() {
    std::cout << "\n=== EPOLL MOD/DEL Test ===\n";

    // 1:
    // 创建一对 socketpair
    // 使用 UniqueFd 管理资源
    // 设置 receiver 为非阻塞
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }
    UniqueFd receiver(fds[0]);
    UniqueFd sender(fds[1]);

    set_nonblocking(receiver.get());

    // 2:
    // 创建 epoll 实例
    int raw_epfd = epoll_create1(EPOLL_CLOEXEC);
    if (raw_epfd == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_create1");
    }
    UniqueFd epfd(raw_epfd);

    // 3:
    // ADD receiver，监听 EPOLLIN
    // epoll_wait 验证返回 0
    epoll_event ev{};
    ev.events = EPOLLIN;
    ev.data.fd = receiver.get();
    if (epoll_ctl(epfd.get(), EPOLL_CTL_ADD, receiver.get(), &ev) == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_ctl ADD");
    }
    epoll_event events[8];
    int n = epoll_wait(epfd.get(), events, 8, 0);
    assert(n == 0);

    // 4:
    // MOD receiver
    // 监听 EPOLLIN | EPOLLOUT
    ev.events = EPOLLIN | EPOLLOUT;
    if (epoll_ctl(epfd.get(), EPOLL_CTL_MOD, receiver.get(), &ev) == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_ctl MOD");
    }

    // 5:
    // epoll_wait 验证返回 1
    // 验证 data.fd
    // 验证包含 EPOLLOUT
    n = epoll_wait(epfd.get(), events, 8, 0);
    assert(n == 1);
    assert(events->events & EPOLLOUT);

    // 6:
    // 再次 epoll_wait
    // 验证仍然包含 EPOLLOUT
    n = epoll_wait(epfd.get(), events, 8, 0);
    assert(n == 1);
    assert(events->events & EPOLLOUT);

    // 7:
    // MOD receiver，仅监听 EPOLLIN
    // epoll_wait 验证返回 0
    ev.events = EPOLLIN;
    if (epoll_ctl(epfd.get(), EPOLL_CTL_MOD, receiver.get(), &ev) == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_ctl MOD");
    }
    n = epoll_wait(epfd.get(), events, 8, 0);
    assert(n == 0);

    // 8:
    // DEL receiver
    if (epoll_ctl(epfd.get(), EPOLL_CTL_DEL, receiver.get(), nullptr) == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_ctl DEL");
    }

    // 额外测试
    int ret = epoll_ctl(epfd.get(), EPOLL_CTL_MOD, receiver.get(), &ev);
    assert(ret == -1);
    assert(errno == ENOENT);

    // 9:
    // sender 发送 "Hello"
    // 验证成功发送 5 字节
    ssize_t sent = send(sender.get(), "Hello", 5, 0);
    assert(sent == 5);

    // 10:
    // epoll_wait 验证返回 0
    n = epoll_wait(epfd.get(), events, 8, 0);
    assert(n == 0);

    // 11:
    // 重新 ADD receiver
    // 监听 EPOLLIN
    ev.events = EPOLLIN;
    if (epoll_ctl(epfd.get(), EPOLL_CTL_ADD, receiver.get(), &ev) == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_ctl ADD");
    }

    // 12:
    // epoll_wait 验证返回 1
    // 验证 data.fd 和 EPOLLIN
    n = epoll_wait(epfd.get(), events, 8, 0);
    assert(n == 1);
    assert(events[0].data.fd == receiver.get());
    assert(events[0].events & EPOLLIN);

    // 13:
    // recv 读取数据
    // 验证内容为 "Hello"
    char buf[1024];
    ssize_t m = recv(receiver.get(), buf, sizeof(buf), 0);
    assert(m == 5);
    assert(std::string(buf, m) == "Hello");

    // 14:
    // epoll_wait 验证返回 0
    n = epoll_wait(epfd.get(), events, 8, 0);
    assert(n == 0);

    // 额外测试
    ret = epoll_ctl(epfd.get(), EPOLL_CTL_ADD, receiver.get(), &ev);
    assert(ret == -1);
    assert(errno == EEXIST);

    std::cout << "Test EPOLL MOD/DEL pass\n";
}

int main() {
    test_epoll_basic();
    test_level_triggered();
    test_epoll_modify();

    return 0;
}