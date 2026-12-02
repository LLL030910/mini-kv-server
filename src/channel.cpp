#include "channel.h"
#include <sys/epoll.h>

Channel::Channel(int fd) : fd_(fd) {}

void Channel::enable_reading() {
    // 添加 EPOLLIN
    events_ |= EPOLLIN;
}

void Channel::disable_reading() {
    // 清除 EPOLLIN
    events_ &= ~EPOLLIN;
}

void Channel::enable_writing() {
    //  添加 EPOLLOUT
    events_ |= EPOLLOUT;
}

void Channel::disable_writing() {
    // 清除 EPOLLOUT
    events_ &= ~EPOLLOUT;
}

void Channel::enable_et() {
    //  添加 EPOLLET
    events_ |= EPOLLET;
}

// 表示的是当前 Channel 是否希望监听写就绪事件
bool Channel::is_writing() const {
    // 判断是否包含 EPOLLOUT
    return events_ & EPOLLOUT;
}

void Channel::handle_event() {
    // 1. 判断是否包含 EPOLLERR
    // 如果存在 error_callback_，执行
    // return
    if ((revents_ & EPOLLERR)) {
        if (error_callback_)
            error_callback_();
        return;
    }

    // 2. 判断是否包含 EPOLLHUP
    // 并且不包含 EPOLLIN
    // 如果存在 close_callback_，执行
    // return
    if ((revents_ & EPOLLHUP) && !(revents_ & EPOLLIN)) {
        if (close_callback_)
            close_callback_();
        return;
    }

    // 3. 判断是否包含 EPOLLIN
    // 如果存在 read_callback_，执行
    if ((revents_ & EPOLLIN) && read_callback_) {
        read_callback_();
    }

    // 4. 判断是否包含 EPOLLOUT
    // 如果存在 write_callback_，执行
    if ((revents_ & EPOLLOUT) && write_callback_) {
        write_callback_();
    }
}

void Channel::set_read_callback(EventCallback cb) {
    read_callback_ = std::move(cb);
}
void Channel::set_write_callback(EventCallback cb) {
    write_callback_ = std::move(cb);
}
void Channel::set_error_callback(EventCallback cb) {
    error_callback_ = std::move(cb);
}
void Channel::set_close_callback(EventCallback cb) {
    close_callback_ = std::move(cb);
}
int Channel::fd() const noexcept { return fd_; }

std::uint32_t Channel::events() const noexcept { return events_; }
void Channel::set_revents(std::uint32_t revents) { revents_ = revents; }
std::uint32_t Channel::revents() const noexcept { return revents_; }