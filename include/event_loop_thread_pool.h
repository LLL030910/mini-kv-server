#ifndef EVENT_LOOP_THREAD_POOL_H
#define EVENT_LOOP_THREAD_POOL_H

#include "event_loop_thread.h"

#include <memory>
#include <vector>

class EventLoopThreadPool {
public:
    explicit EventLoopThreadPool(EventLoop &base_loop);

    ~EventLoopThreadPool();

    EventLoopThreadPool(const EventLoopThreadPool &) = delete;
    EventLoopThreadPool &operator=(const EventLoopThreadPool &) = delete;

    void set_thread_num(std::size_t num_threads);

    void start();

    void stop();

    EventLoop *get_next_loop(); // 使用Round-Robin

    std::vector<EventLoop *> get_all_loops() const;

    bool started() const noexcept; // 当前是否处于运行状态

private:
    enum class State {
        Created, // 创建状态
        Running, // 运行状态
        Stopped  // 停止状态
    };

    EventLoop &base_loop_;

    std::size_t num_threads_ = 0;

    State state_ = State::Created;

    std::size_t next_ = 0;

    // // 使用unique_ptr保存，拥有所有权
    std::vector<std::unique_ptr<EventLoopThread>> threads_;

    // 使用裸指针，只访问，不拥有所有权，由实际的线程拥有
    std::vector<EventLoop *> loops_;
};

#endif