#include "channel.h"
#include "epoll_poller.h"
#include "io_utils.h"
#include "unique_fd.h"
#include <cassert>
#include <cerrno>
#include <iostream>
#include <string>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <system_error>
#include <unordered_map>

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

void test_single_channel() {
    // 1. 创建 socketpair
    // 使用 UniqueFd 管理 sender、receiver
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }
    UniqueFd receiver(fds[0]);
    UniqueFd sender(fds[1]);

    // 2. 设置 receiver 为非阻塞
    set_nonblocking(receiver.get());

    // 3. 创建 EpollPoller
    EpollPoller poller;

    // 4. 创建 Channel
    // 绑定 receiver.get()
    Channel channel(receiver.get());

    // 5. 调用 enable_reading()
    channel.enable_reading();
    // 调用 enable_et()
    channel.enable_et();

    std::string received;
    int read_count = 0;

    // 6. 注册读回调
    // 使用 Lambda 引用捕获 received、read_count
    // 回调中增加 read_count
    // 循环 recv，直到 EAGAIN 或 EOF
    // 将读取的数据追加到 received
    channel.set_read_callback([&received, &read_count, &channel]() {
        read_count++;
        drain_read(channel.fd(), received);
    });

    // 7. 调用 poller.add()
    // 注册 Channel 的 fd 和 events
    poller.add(channel.fd(), channel.events());

    // 8. sender 发送 HelloWorld
    ssize_t sent = send(sender.get(), "HelloWorld", 10, 0);
    assert(sent == 10);

    // 9. 调用 poller.wait(1000)
    int n = poller.wait(1000);
    assert(n == 1);

    // 10. 遍历就绪事件
    for (int i = 0; i < n; i++) {
        // 判断事件的 fd 是否与 Channel 一致
        if (poller.active_event(i).data.fd == channel.fd()) {
            // 调用 set_revents()
            channel.set_revents(poller.active_event(i).events);
            // 调用 handle_event()
            channel.handle_event();
        }
    }

    // 11. 验证结果
    assert(received == "HelloWorld");
    assert(read_count == 1);

    // 12. 再次调用 wait(0)
    // 预期没有新事件
    n = poller.wait(0);
    assert(n == 0);

    // 13. remove 注册项
    poller.remove(channel.fd());

    std::cout << "PASS: single channel\n";
}

void test_multiple_channels() {
    int fds1[2], fds2[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds1) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }
    UniqueFd receiver_a(fds1[0]);
    UniqueFd sender_a(fds1[1]);
    set_nonblocking(receiver_a.get());

    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds2) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }
    UniqueFd receiver_b(fds2[0]);
    UniqueFd sender_b(fds2[1]);
    set_nonblocking(receiver_b.get());

    EpollPoller poller;

    Channel channel_a(receiver_a.get());
    Channel channel_b(receiver_b.get());

    std::unordered_map<int, Channel *> channels;
    channels.emplace(channel_a.fd(), &channel_a);
    channels.emplace(channel_b.fd(), &channel_b);

    channel_a.enable_reading();
    channel_a.enable_et();
    channel_b.enable_reading();
    channel_b.enable_et();

    std::string received_a, received_b;
    int read_count_a = 0, read_count_b = 0;

    channel_a.set_read_callback([&received_a, &read_count_a, &channel_a]() {
        read_count_a++;
        drain_read(channel_a.fd(), received_a);
    });
    channel_b.set_read_callback([&received_b, &read_count_b, &channel_b]() {
        read_count_b++;
        drain_read(channel_b.fd(), received_b);
    });

    poller.add(channel_a.fd(), channel_a.events());
    poller.add(channel_b.fd(), channel_b.events());

    // 8. sender 发送 HelloWorld
    ssize_t sent = send(sender_a.get(), "Hello A", 7, 0);
    assert(sent == 7);
    sent = send(sender_b.get(), "Hello B", 7, 0);
    assert(sent == 7);

    for (int round = 0; round < 5; ++round) {
        if (received_a == "Hello A" && received_b == "Hello B") {
            break;
        }

        int n = poller.wait(1000);

        for (int i = 0; i < n; ++i) {
            const auto &event = poller.active_event(i);

            auto it = channels.find(event.data.fd);

            if (it == channels.end())
                continue;

            Channel *channel = it->second;

            channel->set_revents(event.events);
            channel->handle_event();
        }
    }

    assert(received_a == "Hello A");
    assert(received_b == "Hello B");
    assert(read_count_a == 1);
    assert(read_count_b == 1);

    // 13. remove 注册项
    poller.remove(channel_a.fd());
    poller.remove(channel_b.fd());

    std::cout << "PASS: multiple channel\n";
}

int main() {
    test_single_channel();
    test_multiple_channels();
}