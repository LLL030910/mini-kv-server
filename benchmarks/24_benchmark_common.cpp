#include "24_benchmark_common.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <iostream>
#include <string>
#include <system_error>

int connect_server(const std::string& ip, uint16_t port) {
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "socket failed");
    }

    int enable = 1;
    if (setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, &enable, sizeof(enable)) ==
        -1) {
        close(sock);
        throw std::system_error(errno, std::generic_category(),
                                "setsockopt TCP_NODELAY failed");
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (inet_pton(AF_INET, ip.c_str(), &addr.sin_addr) != 1) {
        close(sock);
        throw std::invalid_argument("invalid ip: " + ip);
    }

    if ((connect(sock, (struct sockaddr*)&addr, sizeof(addr))) == -1) {
        int err = errno;
        close(sock);

        throw std::system_error(err, std::generic_category(), "connect failed");
    }
    return sock;
}

void send_all(int fd, std::string_view data) {
    size_t sent = 0;

    while (sent < data.size()) {
        ssize_t n =
            send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
        if (n > 0) {
            sent += n;
        } else if (n < 0) {
            if (errno == EINTR)
                continue;
            else {
                throw std::system_error(errno, std::generic_category(),
                                        "send failed");
            }
        } else {
            throw std::runtime_error("send returned zero");
        }
    }
}

std::string recv_line(int fd, std::string& input_buffer) {
    char buf[1024];
    while (true) {
        size_t pos = input_buffer.find('\n');

        if (pos != std::string::npos) {
            std::string line = input_buffer.substr(0, pos);
            input_buffer.erase(0, pos + 1);
            return line;
        }

        ssize_t n = recv(fd, buf, sizeof(buf), 0);

        if (n > 0) {
            input_buffer.append(buf, n);
        } else if (n < 0) {
            if (errno == EINTR)
                continue;
            else {
                throw std::system_error(errno, std::generic_category(),
                                        "recv failed");
            }
        } else {
            throw std::runtime_error(
                "connection closed before receiving a complete response");
        }
    }
}