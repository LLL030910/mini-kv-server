#include "event_loop.h"
#include <iostream>
#include <stdexcept>

void EventLoop::add_channel(Channel &channel) {
    // 1. 检查 fd 是否已经注册
    if (channels_.find(channel.fd()) != channels_.end()) {
        throw std::logic_error("channel already registered");
    }

    // 2. 获取新的 generation
    const std::uint32_t generation = next_generation_++;

    // 3. 通过 make_token() 生成 token
    std::uint64_t token = make_token(channel.fd(), generation);

    // 4. 向 channels_ 插入 ChannelRegistration
    channels_.emplace(channel.fd(), ChannelRegistration{&channel, generation});

    try {
        // 5. 调用三个参数版本的 poller_.add()
        poller_.add(channel.fd(), channel.events(), token);
    } catch (...) {
        // 6. 注册失败，删除 map 中的记录
        channels_.erase(channel.fd());
        // 7. 重新抛出异常
        throw;
    }
}

// 更新已经注册的 Channel 的监听事件
void EventLoop::update_channel(Channel &channel) {
    auto it = channels_.find(channel.fd());
    if (it == channels_.end() || it->second.channel != &channel) {
        throw std::logic_error("update channel");
    }
    std::uint64_t token = make_token(channel.fd(), it->second.generation);
    poller_.modify(channel.fd(), channel.events(), token);
}

// 取消 epoll 监听并删除映射关系
void EventLoop::remove_channel(Channel &channel) {
    auto it = channels_.find(channel.fd());
    if (it == channels_.end() || it->second.channel != &channel) {
        throw std::logic_error("remove channel");
    }
    poller_.remove(channel.fd());
    channels_.erase(it);
}

// 判断 fd 是否已经注册
bool EventLoop::has_channel(int fd) const {
    return channels_.find(fd) != channels_.end();
}

// 返回已注册的 Channel 数量
std::size_t EventLoop::channel_count() const { return channels_.size(); }

// 等待并处理一批就绪事件，返回 wait 得到的事件数
int EventLoop::loop_once(int timeout_ms) {
    // 1. 调用 poller_.wait() 获取就绪事件数量
    int n = poller_.wait(timeout_ms);

    // 2. 遍历本轮所有就绪事件
    for (int i = 0; i < n; i++) {
        // 3. 获取当前 epoll_event
        const epoll_event &event = poller_.active_event(i);
        // 4. 通过event.data.u64获取token
        std::uint64_t token = event.data.u64;
        // 5. 提取token的低32位 fd
        int fd = extract_fd(token);
        // 6. 提取token的高32位 generation
        std::uint32_t generation = extract_generation(token);
        // 7. 根据 fd 查找 Channel
        auto it = channels_.find(fd);
        // 8. 如果没有找到，continue
        if (it == channels_.end())
            continue;
        // 9. 找到了但generation不一致
        if (it->second.generation != generation) {
            continue;
        }

        // 10. 获取 Channel 指针
        Channel *channel = it->second.channel;
        // 11. 设置 Channel 的 revents_
        channel->set_revents(event.events);
        // 12. 调用 Channel::handle_event()
        channel->handle_event();
    }

    // 返回 epoll_wait 得到的就绪事件数量
    return n;
}

void EventLoop::loop() {
    // 1. 检查 looping_，防止重复进入事件循环
    if (looping_) {
        throw std::logic_error("EventLoop is already running");
    }

    // 2. 设置 looping_ = true
    looping_ = true;
    // 3. 设置 quit_ = false
    quit_ = false;

    // 4. 当 quit_ 为 false 时
    try {
        while (!quit_) {
            // 调用 loop_once(-1)
            loop_once(-1);
        }
    } catch (...) {
        // 5. 退出循环后设置 looping_ = false
        looping_ = false;
        throw;
    }
    looping_ = false;
}

void EventLoop::quit() {
    // 设置退出标志
    quit_ = true;
}

std::uint64_t EventLoop::make_token(int fd, std::uint32_t generation) noexcept {
    uint64_t token = (static_cast<std::uint64_t>(generation) << 32) |
                     static_cast<std::uint32_t>(fd);
    return token;
}
int EventLoop::extract_fd(std::uint64_t token) noexcept {
    std::uint64_t mask = 0xFFFFFFFFULL;
    return static_cast<int>(mask & token);
}
std::uint32_t EventLoop::extract_generation(std::uint64_t token) noexcept {
    return static_cast<std::uint32_t>(token >> 32);
}