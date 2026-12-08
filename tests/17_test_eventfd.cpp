#include "epoll_poller.h"
#include "unique_fd.h"
#include <cassert>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <sys/eventfd.h>
#include <thread>
#include <unistd.h>

void test_eventfd_basic() {
    int fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    UniqueFd event_fd(fd);
    std::uint64_t value_write = 1;
    ssize_t n = write(event_fd.get(), &value_write, sizeof(value_write));
    assert(n == 8);
    std::uint64_t value_read = 0;
    n = read(fd, &value_read, sizeof(value_read));
    assert(n == 8);
    assert(value_read == 1);

    std::cout << "Pass eventfd basic\n";
}

void test_eventfd_accumulate() {
    int fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    UniqueFd event_fd(fd);
    std::uint64_t value_write = 1;
    ssize_t n = write(event_fd.get(), &value_write, sizeof(value_write));
    value_write = 2;
    n = write(event_fd.get(), &value_write, sizeof(value_write));
    value_write = 3;
    n = write(event_fd.get(), &value_write, sizeof(value_write));
    assert(n == 8);
    std::uint64_t value_read = 0;
    n = read(fd, &value_read, sizeof(value_read));
    assert(n == 8);
    assert(value_read == 6);

    n = read(fd, &value_read, sizeof(value_read));
    assert(n == -1);
    assert(errno == EAGAIN);

    std::cout << "Pass eventfd accumulate\n";
}

void test_eventfd_nonblocking() {
    int fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    UniqueFd event_fd(fd);

    std::uint64_t value_read = 0;
    ssize_t n = read(fd, &value_read, sizeof(value_read));
    assert(n == -1);
    assert(errno == EAGAIN);

    std::uint32_t invalue_write = 1;
    n = write(event_fd.get(), &invalue_write, sizeof(invalue_write));
    assert(n == -1);
    assert(errno == EINVAL);

    std::uint64_t value_write = 6;
    n = write(event_fd.get(), &value_write, sizeof(value_write));
    assert(n == 8);

    n = read(fd, &value_read, sizeof(value_read));
    assert(n == 8);
    assert(value_read == 6);

    std::cout << "Pass eventfd nonblocking\n";
}

void test_eventfd_semaphore() {
    int fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC | EFD_SEMAPHORE);
    UniqueFd event_fd(fd);

    std::uint64_t value_write = 3;
    ssize_t n = write(event_fd.get(), &value_write, sizeof(value_write));
    assert(n == 8);

    std::uint64_t value_read = 0;
    n = read(fd, &value_read, sizeof(value_read));
    assert(n == 8);
    assert(value_read == 1);

    n = read(fd, &value_read, sizeof(value_read));
    assert(n == 8);
    assert(value_read == 1);

    n = read(fd, &value_read, sizeof(value_read));
    assert(n == 8);
    assert(value_read == 1);

    n = read(fd, &value_read, sizeof(value_read));
    assert(n == -1);
    assert(errno == EAGAIN);

    std::cout << "Pass eventfd semaphore\n";
}

void test_eventfd_epoll_wakeup() {
    int fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    UniqueFd event_fd(fd);

    EpollPoller poller;
    poller.add(event_fd.get(), EPOLLIN | EPOLLET);

    std::thread worker([&event_fd]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        std::uint64_t value_write = 1;
        write(event_fd.get(), &value_write, sizeof(value_write));
        std::cout << "[worker] write value: " << value_write << std::endl;
        std::cout << "[worker] wakeup... " << std::endl;
    });

    auto start = std::chrono::steady_clock::now();
    std::cout << "[main] waiting for event...\n";

    int n = poller.wait(-1);

    auto end = std::chrono::steady_clock::now();

    auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(end - start)
            .count();
    std::cout << "[main] epoll wait return, elapsed: " << elapsed << std::endl;

    assert(n == 1);
    const epoll_event &event = poller.active_event(0);
    assert(event.data.fd == event_fd.get());
    assert(event.events & EPOLLIN);

    std::uint64_t value_read;
    read(event_fd.get(), &value_read, sizeof(value_read));
    assert(value_read == 1);

    n = poller.wait(0);
    assert(n == 0);

    worker.join();
    poller.remove(event_fd.get());

    std::cout << "Pass eventfd epoll wakeup\n";
}

void test_eventfd_epoll_accumulate() {
    int fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    UniqueFd event_fd(fd);

    EpollPoller poller;
    poller.add(event_fd.get(), EPOLLIN | EPOLLET);

    std::uint64_t value_write = 1;
    for (int i = 0; i < 100; i++)
        write(event_fd.get(), &value_write, sizeof(value_write));

    int n = poller.wait(1000);
    assert(n == 1);

    std::uint64_t value_read;
    read(event_fd.get(), &value_read, sizeof(value_read));
    assert(value_read == 100);

    n = poller.wait(1000);
    assert(n == 0);

    write(event_fd.get(), &value_write, sizeof(value_write));
    n = poller.wait(1000);
    assert(n == 1);

    std::cout << "Pass eventfd epoll accumulate\n";
}

int main() {
    // test_eventfd_basic();
    // test_eventfd_accumulate();
    // test_eventfd_nonblocking();
    // test_eventfd_semaphore();
    test_eventfd_epoll_wakeup();
    test_eventfd_epoll_accumulate();
}