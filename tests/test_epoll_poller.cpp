#include "epoll_poller.h"
#include "io_utils.h"
#include "unique_fd.h"
#include <cassert>
#include <iostream>
#include <string>
#include <sys/socket.h>
#include <system_error>

void test_add_and_wait() {
    // 1. 创建 socketpair
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }
    // 2. 使用 UniqueFd 管理两个 fd
    UniqueFd receiver(fds[0]);
    UniqueFd sender(fds[1]);
    // 3. 将 receiver 设置为非阻塞
    set_nonblocking(receiver.get());
    // 4. 创建 EpollPoller
    EpollPoller epollPoller;
    // 5. 注册 receiver 的 EPOLLIN | EPOLLET
    epollPoller.add(receiver.get(), EPOLLIN | EPOLLET);
    // 6. 调用 wait(0)，断言返回 0
    int n = epollPoller.wait(0);
    assert(n == 0);
    // 7. sender 发送 Hello
    send(sender.get(), "Hello", 5, 0);
    // 8. 调用 wait(1000)，断言返回 1
    n = epollPoller.wait(1000);
    assert(n == 1);
    // 9. 检查 active_event(0) 的 fd 和事件
    assert(epollPoller.active_event(0).events & EPOLLIN);
    assert(epollPoller.active_event(0).data.fd == receiver.get());
    // 10. 调用 recv，验证内容为 Hello
    char buf[1024];
    int m = recv(receiver.get(), buf, sizeof(buf), 0);
    assert(m == 5);
    assert(std::string(buf, 5) == "Hello");

    std::cout << "Add and Wait test Passed\n";
}

void test_modify() {
    // 1. 创建 socketpair
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }

    UniqueFd receiver(fds[0]);
    UniqueFd sender(fds[1]);

    set_nonblocking(receiver.get());

    EpollPoller epollPoller;
    // 2. 注册 receiver 的 EPOLLIN
    epollPoller.add(receiver.get(), EPOLLIN);
    // 3. 调用 wait(0)，预期返回 0
    int n = epollPoller.wait(0);
    assert(n == 0);
    // 4. modify 为 EPOLLIN | EPOLLOUT
    epollPoller.modify(receiver.get(), EPOLLIN | EPOLLOUT);
    // 5. 调用 wait(1000)
    n = epollPoller.wait(0);
    assert(n == 1);
    // 6. 验证返回事件包含 EPOLLOUT
    assert(epollPoller.active_event(0).events & EPOLLOUT);
    // 7. modify 为 EPOLLIN
    epollPoller.modify(receiver.get(), EPOLLIN);
    // 8. 再次 wait(0)，预期返回 0
    n = epollPoller.wait(0);
    assert(n == 0);

    std::cout << "Modify Test Passed\n";
}

void test_remove() {
    // 1. 创建 socketpair
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }

    UniqueFd receiver(fds[0]);
    UniqueFd sender(fds[1]);

    set_nonblocking(receiver.get());

    EpollPoller epollPoller;
    // 2. 注册 receiver 的 EPOLLIN
    epollPoller.add(receiver.get(), EPOLLIN);
    // 3. 调用 remove(receiver)
    epollPoller.remove(receiver.get());
    // 4. sender 发送 Hello
    send(sender.get(), "Hello", 5, 0);
    // 5. wait(100)，断言返回 0
    int n = epollPoller.wait(0);
    assert(n == 0);
    // 6. 直接调用 recv(receiver)
    char buf[1024];
    int m = recv(receiver.get(), buf, sizeof(buf), 0);
    assert(m == 5);
    // 7. 验证仍然可以收到 Hello
    assert(std::string(buf, 5) == "Hello");

    std::cout << "Remove Test Passed\n";
}

void test_invalid_index() {
    EpollPoller poller;

    // 此时 active_count_ == 0

    // 1:
    // 调用 active_event(0)
    // 验证抛出 std::out_of_range
    bool caught = false;

    try {
        poller.active_event(0);
    } catch (const std::out_of_range &) {
        caught = true;
    }

    assert(caught);

    // 2:
    // 调用 active_event(-1)
    // 验证抛出 std::out_of_range
    caught = false;

    try {
        poller.active_event(-1);
    } catch (const std::out_of_range &) {
        caught = true;
    }

    assert(caught);

    // 3: 打印测试通过
    std::cout << "Invalid Index Test Passed\n";
}

int main() {
    test_add_and_wait();
    test_modify();
    test_remove();
    test_invalid_index();
}