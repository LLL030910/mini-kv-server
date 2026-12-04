#ifndef ACCEPTOR_H
#define ACCEPTOR_H

#include "channel.h"
#include "event_loop.h"
#include "tcp_server.h"
#include "unique_fd.h"

#include <cstdint>
#include <functional>
#include <memory>

class Acceptor {
public:
    using NewConnectionCallback = std::function<void(UniqueFd)>;

    Acceptor(EventLoop &loop, std::uint16_t port);
    ~Acceptor();

    Acceptor(const Acceptor &) = delete;
    Acceptor &operator=(const Acceptor &) = delete;

    void start();
    void stop();

    bool listening() const noexcept;

    void set_new_connection_callback(NewConnectionCallback cb);

private:
    void handle_read();

    EventLoop &loop_;
    TcpServer server_;
    std::unique_ptr<Channel> channel_;

    bool listening_ = false;

    NewConnectionCallback new_connection_callback_;
};

#endif