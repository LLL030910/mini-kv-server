#include "channel.h"
#include <cassert>
#include <iostream>
#include <sys/epoll.h>

void test_events() {
    Channel channel(10);

    assert(channel.fd() == 10);
    assert(channel.events() == 0);

    channel.enable_reading();
    assert(channel.events() & EPOLLIN);

    channel.enable_writing();
    assert(channel.events() & EPOLLOUT);
    assert(channel.is_writing());

    channel.enable_et();
    assert(channel.events() & EPOLLET);

    channel.disable_writing();

    assert(!channel.is_writing());
    assert(channel.events() & EPOLLIN);
    assert(channel.events() & EPOLLET);

    channel.disable_reading();

    assert(channel.events() == EPOLLET);

    std::cout << "PASS: events\n";
}

void test_callbacks() {
    Channel channel(10);

    int read_count = 0;
    int write_count = 0;

    channel.set_read_callback([&]() { ++read_count; });

    channel.set_write_callback([&]() { ++write_count; });

    // 1:
    // 设置 revents 为 EPOLLIN
    // 调用 handle_event
    // 验证 read_count == 1
    // 验证 write_count == 0
    channel.set_revents(EPOLLIN);
    channel.handle_event();
    assert(read_count == 1);
    assert(write_count == 0);

    // 2:
    // 设置 revents 为 EPOLLOUT
    // 调用 handle_event
    // 验证 read_count == 1
    // 验证 write_count == 1
    channel.set_revents(EPOLLOUT);
    channel.handle_event();
    assert(read_count == 1);
    assert(write_count == 1);

    // 3:
    // 设置 revents 为 EPOLLIN | EPOLLOUT
    // 调用 handle_event
    // 验证两个回调都被执行
    channel.set_revents(EPOLLIN | EPOLLOUT);
    channel.handle_event();
    assert(read_count == 2);
    assert(write_count == 2);

    std::cout << "PASS: callbacks\n";
}

void test_except() {
    Channel channel(10);

    int read_count = 0;
    int write_count = 0;
    int error_count = 0;
    int close_count = 0;

    channel.set_read_callback([&]() { ++read_count; });
    channel.set_write_callback([&]() { ++write_count; });
    channel.set_error_callback([&]() { ++error_count; });
    channel.set_close_callback([&]() { ++close_count; });

    channel.set_revents(EPOLLERR);
    channel.handle_event();
    assert(error_count == 1);
    assert(write_count == 0);
    assert(read_count == 0);
    assert(close_count == 0);

    channel.set_revents(EPOLLERR | EPOLLIN);
    channel.handle_event();
    assert(error_count == 2);
    assert(write_count == 0);
    assert(read_count == 0);
    assert(close_count == 0);

    channel.set_revents(EPOLLHUP);
    channel.handle_event();
    assert(error_count == 2);
    assert(write_count == 0);
    assert(read_count == 0);
    assert(close_count == 1);

    channel.set_revents(EPOLLHUP | EPOLLIN);
    channel.handle_event();
    assert(error_count == 2);
    assert(write_count == 0);
    assert(read_count == 1);
    assert(close_count == 1);

    channel.set_revents(EPOLLIN | EPOLLOUT);
    channel.handle_event();
    assert(error_count == 2);
    assert(write_count == 1);
    assert(read_count == 2);
    assert(close_count == 1);

    std::cout << "PASS: except\n";
}

int main() {
    test_events();
    test_callbacks();
    test_except();
}