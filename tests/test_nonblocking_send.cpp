#include "io_utils.h"
#include "unique_fd.h"

#include <cassert>
#include <cerrno>
#include <iostream>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <system_error>

int main() {
    int fds[2];

    // 1：创建 socketpair，检查返回值
    if ((socketpair(AF_UNIX, SOCK_STREAM, 0, fds)) == -1)
        throw std::system_error(errno, std::generic_category(), "socketpair");

    UniqueFd sender(fds[0]);
    UniqueFd receiver(fds[1]);

    // 2：将 sender 设置为非阻塞模式
    set_nonblocking(sender.get());
    set_nonblocking(receiver.get());

    // 3：设置 sender 的 SO_SNDBUF
    int sndbuf = 4096;
    if (setsockopt(sender.get(), SOL_SOCKET, SO_SNDBUF, &sndbuf,
                   sizeof(sndbuf)) == -1) {
        throw std::system_error(errno, std::generic_category(), "setsockopt");
    }

    // 准备 1 MiB 数据
    std::string data(1024 * 1024, 'A');

    std::size_t total = 0;

    while (total < data.size()) {

        // 4：调用 send
        // 从 data.data() + total 开始发送
        // 发送长度为 data.size() - total
        // 使用 MSG_NOSIGNAL
        ssize_t n = send(sender.get(), data.data() + total, data.size() - total,
                         MSG_NOSIGNAL);

        // 5：如果 n > 0
        // 更新 total
        // 打印本次发送字节数及累计发送字节数
        if (n > 0) {
            total += static_cast<std::size_t>(n);
            std::cout << "current send size: " << n
                      << " total send size: " << total << std::endl;
        }

        if (n == -1) {
            // 6：如果 errno == EINTR
            // 继续重试
            if (errno == EINTR)
                continue;
            // 7：如果 errno == EAGAIN
            // 或 EWOULDBLOCK
            // 打印日志并退出循环
            else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                std::cout << "wait POLLOUT" << std::endl;
                break;
            }
            // 8：处理其他错误
            throw std::system_error(errno, std::generic_category(), "send");
        }
        if (n == 0) {
            throw std::runtime_error("send returned zero");
        }
    }

    std::cout << "Total sent: " << total << '\n';

    std::cout << "Remaining: " << data.size() - total << '\n';

    pollfd pfd{};
    pfd.fd = sender.get();
    pfd.events = POLLOUT;
    int ret = poll(&pfd, 1, 1000);
    std::cout << "first poll return: " << ret << std::endl;
    assert(ret == 0);

    std::size_t received = 0;
    char rcvbuf[4096];
    while (true) {
        ssize_t n = recv(receiver.get(), rcvbuf, sizeof(rcvbuf), 0);

        if (n > 0) {
            received += static_cast<std::size_t>(n);
        } else if (n == 0) {
            break;
        } else {
            if (errno == EINTR) {
                continue;
            }

            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }

            throw std::system_error(errno, std::generic_category(), "recv");
        }
    }
    assert(received == total);

    ret = poll(&pfd, 1, 1000);
    std::cout << "second poll return: " << ret << std::endl;
    assert(ret == 1);
    assert((pfd.revents & POLLOUT) != 0);

    while (total < data.size()) {

        // 4：调用 send
        // 从 data.data() + total 开始发送
        // 发送长度为 data.size() - total
        // 使用 MSG_NOSIGNAL
        ssize_t n = send(sender.get(), data.data() + total, data.size() - total,
                         MSG_NOSIGNAL);

        // 5：如果 n > 0
        // 更新 total
        // 打印本次发送字节数及累计发送字节数
        if (n > 0) {
            total += static_cast<std::size_t>(n);
            std::cout << "current send size: " << n
                      << " total send size: " << total << std::endl;
        }

        if (n == -1) {
            // 6：如果 errno == EINTR
            // 继续重试
            if (errno == EINTR)
                continue;
            // 7：如果 errno == EAGAIN
            // 或 EWOULDBLOCK
            // 打印日志并退出循环
            else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                std::cout << "wait POLLOUT" << std::endl;
                break;
            }
            // 8：处理其他错误
            throw std::system_error(errno, std::generic_category(), "send");
        }
        if (n == 0) {
            throw std::runtime_error("send returned zero");
        }
    }
}