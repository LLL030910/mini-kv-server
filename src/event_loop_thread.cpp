#include "event_loop_thread.h"
#include <optional>

EventLoopThread::~EventLoopThread() { stop(); }

EventLoop *EventLoopThread::start_loop() {
    // 1. 检查 started_，禁止重复启动
    if (started_) {
        throw std::logic_error("EventLoopThread already started");
    }

    // 2. 创建子线程，执行 thread_func()
    thread_ = std::thread([this]() { this->thread_func(); });

    // 3. 设置 started_
    started_ = true;

    // 4. 使用 unique_lock 获取 mutex_
    std::unique_lock<std::mutex> lock(mutex_);

    // 5. 使用 cond_.wait() 等待 loop_ 不为空 或者 startup启动线程时报错
    cond_.wait(
        lock, [this] { return loop_ != nullptr || startup_error_ != nullptr; });

    // 6.1：startup_error_ 不为空
    if (startup_error_) {
        lock.unlock();
        thread_.join();
        std::rethrow_exception(startup_error_);
    }
    // 6. 返回 loop_
    return loop_;
}

void EventLoopThread::thread_func() {
    // 1. optional 可以先不构造内部对象，通过:loop.emplace();原地构造 EventLoop
    std::optional<EventLoop> loop;
    try {
        // 原地构造 EventLoop
        loop.emplace();
    } catch (...) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            startup_error_ = std::current_exception();
        }
        // 通知主线程
        cond_.notify_one();
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        // 3. 将局部 EventLoop 的地址赋值给 loop_
        loop_ = &loop.value();
    }

    // 5. 使用 cond_.notify_one() 唤醒启动线程
    cond_.notify_one();
    // 6. 调用 loop->loop()
    loop.value().loop();
    // 7. loop() 返回后，加锁将 loop_ 置为 nullptr
    {
        std::lock_guard<std::mutex> lock(mutex_);
        loop_ = nullptr;
    }
    // 8. 函数结束，局部 EventLoop 析构
}

void EventLoopThread::stop() {
    // 防止子线程 join 自己
    if (thread_.joinable() && thread_.get_id() == std::this_thread::get_id()) {
        throw std::logic_error("EventLoopThread cannot join itself");
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);

        if (loop_ != nullptr) {
            loop_->quit();
        }
    }
    // 4. 如果 thread_.joinable()，调用 join()
    if (thread_.joinable())
        thread_.join();
}