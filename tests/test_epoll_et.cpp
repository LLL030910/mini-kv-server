#include "io_utils.h"
#include "unique_fd.h"
#include <cassert>
#include <cerrno>
#include <iostream>
#include <string>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <system_error>

void test_et_partial_read() {
    // 使用 socketpair(AF_UNIX, SOCK_STREAM, 0, fds) 创建一对 socket，并使用
    // UniqueFd 管理它们。
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }
    UniqueFd receiver(fds[0]);
    UniqueFd sender(fds[1]);

    // 调用之前实现的 set_nonblocking()，将 receiver 设置为非阻塞模式。
    set_nonblocking(receiver.get());

    // 使用 epoll_create1(EPOLL_CLOEXEC) 创建 epoll 实例，同样使用 UniqueFd
    // 管理。
    int raw_epfd = epoll_create1(EPOLL_CLOEXEC);
    if (raw_epfd == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_create1");
    }
    UniqueFd epfd(raw_epfd);

    // 将 receiver 注册到 epoll，监听 EPOLLIN | EPOLLET。
    epoll_event ev{};
    ev.events = EPOLLIN | EPOLLET;
    ev.data.fd = receiver.get();
    if (epoll_ctl(epfd.get(), EPOLL_CTL_ADD, receiver.get(), &ev) == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_ctl ADD");
    }

    // 通过 sender 写入字符串 "HelloWorld"，共 10 字节。
    ssize_t sent = send(sender.get(), "HelloWorld", 10, 0);
    assert(sent == 10);

    // 第一次调用 epoll_wait()，设置超时时间为 1000 ms，验证返回值为 1。
    epoll_event events[8];
    int n = epoll_wait(epfd.get(), events, 8, 1000);
    assert(n == 1);
    assert(events[0].events & EPOLLIN);
    assert(events[0].data.fd == receiver.get());

    // 调用 recv()，但只读取 5 字节，预期读取到 "Hello"。
    char buf[1024];
    ssize_t m = recv(receiver.get(), buf, 5, 0);
    assert(m == 5);
    assert(std::string(buf, m) == "Hello");

    // 第二次调用 epoll_wait()，设置超时时间为 1000 ms，验证返回值为 0。
    n = epoll_wait(epfd.get(), events, 8, 1000);
    assert(n == 0);

    // 直接调用 recv()，验证剩余的 "World" 仍然可以读取。
    m = recv(receiver.get(), buf, 5, 0);
    assert(m == 5);
    assert(std::string(buf, m) == "World");

    // 再次调用 recv()，验证返回 -1，且 errno 为 EAGAIN 或 EWOULDBLOCK。
    m = recv(receiver.get(), buf, 5, 0);
    assert(m == -1);
    assert(errno == EAGAIN || errno == EWOULDBLOCK);

    std::cout << "PASS: ET partial read\n";
}

void test_lt_partial_read() {
    // 使用 socketpair(AF_UNIX, SOCK_STREAM, 0, fds) 创建一对 socket，并使用
    // UniqueFd 管理它们。
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }
    UniqueFd receiver(fds[0]);
    UniqueFd sender(fds[1]);

    // 调用之前实现的 set_nonblocking()，将 receiver 设置为非阻塞模式。
    set_nonblocking(receiver.get());

    // 使用 epoll_create1(EPOLL_CLOEXEC) 创建 epoll 实例，同样使用 UniqueFd
    // 管理。
    int raw_epfd = epoll_create1(EPOLL_CLOEXEC);
    if (raw_epfd == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_create1");
    }
    UniqueFd epfd(raw_epfd);

    // 将 receiver 注册到 epoll，监听 EPOLLIN | EPOLLET。
    epoll_event ev{};
    ev.events = EPOLLIN;
    ev.data.fd = receiver.get();
    if (epoll_ctl(epfd.get(), EPOLL_CTL_ADD, receiver.get(), &ev) == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_ctl ADD");
    }

    // 通过 sender 写入字符串 "HelloWorld"，共 10 字节。
    ssize_t sent = send(sender.get(), "HelloWorld", 10, 0);
    assert(sent == 10);

    // 第一次调用 epoll_wait()，设置超时时间为 1000 ms，验证返回值为 1。
    epoll_event events[8];
    int n = epoll_wait(epfd.get(), events, 8, 1000);
    assert(n == 1);
    assert(events[0].events & EPOLLIN);

    // 调用 recv()，但只读取 5 字节，预期读取到 "Hello"。
    char buf[1024];
    ssize_t m = recv(receiver.get(), buf, 5, 0);
    assert(m == 5);
    assert(std::string(buf, m) == "Hello");

    // 第二次调用 epoll_wait()，设置超时时间为 1000 ms，验证返回值为 0。
    n = epoll_wait(epfd.get(), events, 8, 1000);
    assert(n == 1);

    // 直接调用 recv()，验证剩余的 "World" 仍然可以读取。
    m = recv(receiver.get(), buf, 5, 0);
    assert(m == 5);
    assert(std::string(buf, m) == "World");

    // 再次调用 recv()，验证返回 -1，且 errno 为 EAGAIN 或 EWOULDBLOCK。
    m = recv(receiver.get(), buf, 5, 0);
    assert(m == -1);
    assert(errno == EAGAIN || errno == EWOULDBLOCK);

    std::cout << "PASS: LT partial read\n";
}

std::string drain_read(int fd) {
    char buf[4];
    std::string received;

    while (true) {
        ssize_t n = recv(fd, buf, sizeof(buf), 0);

        if (n > 0) {
            // 1: 将本次读取的数据追加到 received
            // 打印本次读取的内容
            // 继续读取
            received.append(buf, static_cast<size_t>(n));
            std::cout << "read " << n << " bytes : " << std::string(buf, n)
                      << std::endl;
            continue;
        } else if (n == 0) {
            // 2: 处理 EOF
            std::cout << "Receiver recv: 0 (EOF)" << std::endl;
            break;
        } else {
            // 3: EINTR：重试
            if (errno == EINTR)
                continue;
            // 4: EAGAIN / EWOULDBLOCK：正常退出循环
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                std::cout << "Receiver recv : (EAGAIN)" << std::endl;
                break;
            }
            // 5: 其他错误：抛出异常
            throw std::system_error(errno, std::generic_category(), "recv");
        }
    }
    return received;
}

void test_et_drain_read() {

    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }
    UniqueFd receiver(fds[0]);
    UniqueFd sender(fds[1]);

    set_nonblocking(receiver.get());

    int raw_epfd = epoll_create1(EPOLL_CLOEXEC);
    if (raw_epfd == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_create1");
    }
    UniqueFd epfd(raw_epfd);

    epoll_event ev{};
    ev.events = EPOLLIN | EPOLLET;
    ev.data.fd = receiver.get();
    if (epoll_ctl(epfd.get(), EPOLL_CTL_ADD, receiver.get(), &ev) == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_ctl ADD");
    }

    // 通过 sender 写入字符串 "HelloWorld"，共 10 字节。
    ssize_t sent = send(sender.get(), "HelloWorld", 10, 0);
    assert(sent == 10);

    // 第一次调用 epoll_wait()，设置超时时间为 1000 ms，验证返回值为 1。
    epoll_event events[8];
    int n = epoll_wait(epfd.get(), events, 8, 1000);
    assert(n == 1);
    assert(events[0].events & EPOLLIN);
    assert(events[0].data.fd == receiver.get());

    std::string received = drain_read(receiver.get());
    n = epoll_wait(epfd.get(), events, 8, 1000);
    assert(n == 0);
    assert(received == "HelloWorld");

    // 再次发送 "ABCDE"
    send(sender.get(), "ABCDE", 5, 0);
    n = epoll_wait(epfd.get(), events, 8, 1000);
    assert(n == 1);
    assert(events[0].events & EPOLLIN);
    assert(events[0].data.fd == receiver.get());

    received = drain_read(receiver.get());
    assert(received == "ABCDE");

    std::cout << "PASS: ET drain read\n";
}

int main() {
    test_et_partial_read();
    test_lt_partial_read();
    test_et_drain_read();
}