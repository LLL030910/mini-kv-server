#ifndef TCP_CONNECTION_H
#define TCP_CONNECTION_H

#include <functional>

#include "buffer.h"
#include "channel.h"
#include "event_loop.h"
#include "unique_fd.h"

class TcpConnection {
public:
    using MessageCallback = std::function<void(TcpConnection&, Buffer&)>;
    using CloseCallback = std::function<void(TcpConnection&)>;

    TcpConnection(EventLoop& loop, UniqueFd fd);

    ~TcpConnection();

    TcpConnection(const TcpConnection&) = delete;
    TcpConnection& operator=(const TcpConnection&) = delete;

    TcpConnection(TcpConnection&&) = delete;
    TcpConnection& operator=(TcpConnection&&) = delete;

    void start();
    void stop();

    int fd() const noexcept;
    bool started() const noexcept;
    bool closed() const noexcept;

    void set_message_callback(MessageCallback cb);
    void set_close_callback(CloseCallback cb);
    void send(const std::string& data);

    std::size_t pending_output_bytes() const;
    std::size_t pending_input_bytes() const;  // 查询输入缓冲区可读字节

    bool reading_paused() const noexcept;  // 查询当前是否因为背压而暂停读取

    void close();  // 对外提供访问 handle_close() 接口

private:
    void handle_read();
    void handle_write();
    void handle_close();

    void pause_reading();   // 积压数据 >= 4MB 暂停读取
    void resume_reading();  // 积压数据 <= 2MB 恢复读取

    MessageCallback message_callback_;
    CloseCallback close_callback_;

    EventLoop& loop_;
    UniqueFd fd_;      // 管理连接 socket 的所有权
    Channel channel_;  // 管理连接的监听事件与回调

    Buffer input_buffer_;
    Buffer output_buffer_;

    bool started_ = false;         // 是否已经注册 Channel
    bool peer_eof_ = false;        // 是否读到对端 EOF
    bool closed_ = false;          // TcpConnection 是否已经真正关闭。
    bool reading_paused_ = false;  // 是否因为背压而暂停读取

    // 输出缓冲区硬上限 8MB
    static constexpr std::size_t kMaxOutputBufferSize = 8 * 1024 * 1024;
    // 输出缓冲区 高水位 4MB
    static constexpr std::size_t kHighWaterMark = 4 * 1024 * 1024;
    // 输出缓冲区 低水位 2MB
    static constexpr std::size_t kLowWaterMark = 2 * 1024 * 1024;

    // 输入缓冲区硬上限 4MB
    static constexpr std::size_t kMaxInputBufferSize = 4 * 1024 * 1024;
};

#endif