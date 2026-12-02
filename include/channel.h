#ifndef CHANNEL_H
#define CHANNEL_H

#include <cstdint>
#include <functional>

class Channel {
public:
    using EventCallback = std::function<void()>;

    explicit Channel(int fd);

    Channel(const Channel &) = delete;
    Channel &operator=(const Channel &) = delete;

    int fd() const noexcept;

    std::uint32_t events() const noexcept;

    std::uint32_t revents() const noexcept;

    void set_revents(std::uint32_t revents);

    void enable_reading();
    void disable_reading();

    void enable_writing();
    void disable_writing();

    void enable_et();

    bool is_writing() const;

    void set_read_callback(EventCallback cb);
    void set_write_callback(EventCallback cb);
    void set_error_callback(EventCallback cb);
    void set_close_callback(EventCallback cb);

    void handle_event();

private:
    const int fd_;

    std::uint32_t events_ = 0;  // 应用程序希望监听的事件
    std::uint32_t revents_ = 0; // 本轮 epoll_wait 返回的就绪事件

    EventCallback read_callback_;
    EventCallback write_callback_;
    EventCallback error_callback_;
    EventCallback close_callback_;
};

#endif