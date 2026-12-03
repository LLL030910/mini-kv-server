#ifndef EVENT_LOOP_H
#define EVENT_LOOP_H

#include "channel.h"
#include "epoll_poller.h"

#include <unordered_map>

class EventLoop {
public:
    EventLoop() = default;
    ~EventLoop() = default;

    EventLoop(const EventLoop &) = delete;
    EventLoop &operator=(const EventLoop &) = delete;

    // 注册新的 Channel
    void add_channel(Channel &channel);

    // 更新已经注册的 Channel 的监听事件
    void update_channel(Channel &channel);

    // 取消 epoll 监听并删除映射关系
    void remove_channel(Channel &channel);

    // 判断 fd 是否已经注册
    bool has_channel(int fd) const;

    // 返回已注册的 Channel 数量
    std::size_t channel_count() const;

    // 等待并处理一批就绪事件，返回 wait 得到的事件数
    int loop_once(int timeout_ms);

    // 持续执行事件循环
    void loop();

    void quit();

private:
    EpollPoller poller_;

    std::unordered_map<int, Channel *> channels_;

    bool looping_ = false;
    bool quit_ = false;
};

#endif