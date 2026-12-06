#ifndef REACTOR_SERVER_H
#define REACTOR_SERVER_H

#include "acceptor.h"
#include "event_loop.h"
#include "tcp_connection.h"

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

class ReactorServer {
public:
    using MessageCallback = TcpConnection::MessageCallback;

    explicit ReactorServer(std::uint16_t port);

    ~ReactorServer();

    ReactorServer(const ReactorServer &) = delete;
    ReactorServer &operator=(const ReactorServer &) = delete;

    void start();

    void run();

    int loop_once(int timeout_ms);

    void set_message_callback(MessageCallback cb);

    std::size_t connection_count() const;

private:
    void handle_new_connection(UniqueFd fd);

    void remove_closed_connections();

    EventLoop loop_;

    Acceptor acceptor_;

    MessageCallback message_callback_;

    std::uint64_t next_connection_id_ = 0;

    std::unordered_map<std::uint64_t, std::unique_ptr<TcpConnection>>
        connections_;

    std::vector<std::uint64_t> pending_remove_;
};

#endif