#ifndef EVENT_LOOP_H
#define EVENT_LOOP_H

#include "channel.h"
#include "epoll_poller.h"
#include "unique_fd.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <thread>
#include <unordered_map>

class EventLoop {
public:
    using Functor = std::function<void()>;

    EventLoop();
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

    void wakeup();

    // 判断当前线程是否为 EventLoop 所属线程
    bool is_in_loop_thread() const noexcept;

    // 通过调用is_in_loop_thread是否返回
    void assert_in_loop_thread() const;

    void run_in_loop(Functor cb);

    void queue_in_loop(Functor cb);

private:
    struct ChannelRegistration {
        Channel *channel;
        std::uint32_t generation;
    };
    EpollPoller poller_;

    // std::unordered_map<int, Channel *> channels_;
    std::unordered_map<int, ChannelRegistration> channels_;

    std::uint32_t next_generation_ = 1;

    static std::uint64_t make_token(int fd, std::uint32_t generation) noexcept;
    static int extract_fd(std::uint64_t token) noexcept;
    static std::uint32_t extract_generation(std::uint64_t token) noexcept;

    void handle_wakeup();
    static int create_eventfd();

    UniqueFd wakeup_fd_;     // eventfd
    Channel wakeup_channel_; // 唤醒channel

    bool looping_ = false;
    std::atomic<bool> quit_{false}; // 保证多个线程互斥操作

    const std::thread::id thread_id_; // 记录记录 EventLoop 所属线程id

    std::mutex mutex_;                      // 互斥访问任务队列
    std::vector<Functor> pending_functors_; // 任务队列

    void do_pending_functors(); // 每次遍历完events数组后检查执行任务队列
};

#endif