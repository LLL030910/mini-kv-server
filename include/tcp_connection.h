#ifndef TCP_CONNECTION_H
#define TCP_CONNECTION_H

#include "buffer.h"
#include "channel.h"
#include "event_loop.h"
#include "unique_fd.h"
#include <functional>

class TcpConnection {
public:
    using MessageCallback = std::function<void(TcpConnection &, Buffer &)>;
    using CloseCallback = std::function<void(TcpConnection &)>;

    TcpConnection(EventLoop &loop, UniqueFd fd);

    ~TcpConnection();

    TcpConnection(const TcpConnection &) = delete;
    TcpConnection &operator=(const TcpConnection &) = delete;

    TcpConnection(TcpConnection &&) = delete;
    TcpConnection &operator=(TcpConnection &&) = delete;

    void start();
    void stop();

    int fd() const noexcept;
    bool started() const noexcept;
    bool closed() const noexcept;

    void set_message_callback(MessageCallback cb);
    void set_close_callback(CloseCallback cb);
    void send(const std::string &data);

    std::size_t pending_output_bytes() const;

private:
    void handle_read();
    void handle_write();
    void handle_close();

    MessageCallback message_callback_;
    CloseCallback close_callback_;

    EventLoop &loop_;
    UniqueFd fd_;     // 管理连接 socket 的所有权
    Channel channel_; // 管理连接的监听事件与回调

    Buffer input_buffer_;
    Buffer output_buffer_;

    bool started_ = false;  // 是否已经注册 Channel
    bool peer_eof_ = false; // 是否读到对端 EOF
    bool closed_ = false;   // TcpConnection 是否已经真正关闭。
};

#endif