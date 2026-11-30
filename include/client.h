#ifndef CLIENT_H
#define CLIENT_H

#include "buffer.h"
#include "unique_fd.h"

#include <cstdint>
#include <utility>

struct Client {
    explicit Client(UniqueFd &&client_fd) : fd(std::move(client_fd)) {}

    UniqueFd fd;

    Buffer input_buffer;
    Buffer output_buffer;

    bool peer_eof = false;

    // 记录已经注册到 epoll 中的事件掩码
    std::uint32_t registered_events = 0;
};

#endif