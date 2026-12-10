#ifndef EVENT_LOOP_THREAD_H
#define EVENT_LOOP_THREAD_H

#include "event_loop.h"

#include <condition_variable>
#include <exception>
#include <mutex>
#include <thread>

class EventLoopThread {
public:
    EventLoopThread() = default;
    ~EventLoopThread();

    EventLoopThread(const EventLoopThread &) = delete;
    EventLoopThread &operator=(const EventLoopThread &) = delete;

    EventLoop *start_loop();

    void stop();

private:
    void thread_func();

    std::thread thread_;

    EventLoop *loop_ = nullptr;

    std::mutex mutex_;

    std::condition_variable cond_;

    bool started_ = false;

    std::exception_ptr startup_error_;
};

#endif