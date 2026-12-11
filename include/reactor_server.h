#ifndef REACTOR_SERVER_H
#define REACTOR_SERVER_H

#include "acceptor.h"
#include "event_loop.h"
#include "event_loop_thread_pool.h"
#include "tcp_connection.h"

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

class ReactorServer {
public:
    using MessageCallback = TcpConnection::MessageCallback;

    explicit ReactorServer(std::uint16_t port, std::size_t io_thread_count = 0);

    ~ReactorServer();

    ReactorServer(const ReactorServer &) = delete;
    ReactorServer &operator=(const ReactorServer &) = delete;

    void start();

    void run();

    int loop_once(int timeout_ms);

    void set_message_callback(MessageCallback cb);

    std::size_t connection_count() const;

    void stop();

private:
    // LoopContext 用于保存一个 EventLoop 所负责的连接。
    struct LoopContext {
        explicit LoopContext(EventLoop &owner) : loop(owner) {}

        EventLoop &loop;

        std::unordered_map<std::uint64_t, std::unique_ptr<TcpConnection>>
            connections;
    };

    void handle_new_connection(UniqueFd fd);

    // 创建连接
    void create_connection(LoopContext *ctx, std::uint64_t connection_id,
                           UniqueFd fd, MessageCallback cb);
    // 删除连接
    void remove_connection(LoopContext *ctx, std::uint64_t connection_id);
    // 清除连接
    void clear_connections(LoopContext *ctx);

    EventLoop loop_;
    // Acceptor 和 EventLoopThreadPool 都依赖 loop_
    Acceptor acceptor_;
    EventLoopThreadPool thread_pool_;

    MessageCallback message_callback_;

    // 下一个连接的id
    std::uint64_t next_connection_id_ = 0;

    // EventLoop以及它对应的 LoopContext（Loop和TcpConnection）
    std::unordered_map<EventLoop *, std::unique_ptr<LoopContext>> contexts_;

    // 原子计数器 连接创建成功后 +1，实际删除连接后 -1
    std::atomic<std::size_t> connection_count_{0};

    bool started_ = false;
};

#endif