#ifndef CLIENT_H
#define CLIENT_H

#include "buffer.h"
#include "unique_fd.h"

#include <utility>

struct Client {
    explicit Client(UniqueFd &&client_fd) : fd(std::move(client_fd)) {}

    UniqueFd fd;

    Buffer input_buffer;
    Buffer output_buffer;

    bool peer_eof = false;
};

#endif