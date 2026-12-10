#include "event_loop_thread_pool.h"
#include <stdexcept>

EventLoopThreadPool::EventLoopThreadPool(EventLoop &base_loop)
    : base_loop_(base_loop) {}

EventLoopThreadPool::~EventLoopThreadPool() { stop(); }

void EventLoopThreadPool::set_thread_num(std::size_t num_threads) {
    base_loop_.assert_in_loop_thread();
    if (state_ != State::Created)
        throw std::logic_error("EventLoop ThreadPool state isn't Created");
    num_threads_ = num_threads;
}

void EventLoopThreadPool::start() {
    base_loop_.assert_in_loop_thread();
    if (state_ != State::Created)
        throw std::logic_error("EventLoop ThreadPool state isn't Created");

    // 使用局部容器完成初始化
    std::vector<std::unique_ptr<EventLoopThread>> threads;
    std::vector<EventLoop *> loops;
    threads.reserve(num_threads_);
    loops.reserve(num_threads_);

    for (std::size_t i = 0; i < num_threads_; i++) {
        auto thread = std::make_unique<EventLoopThread>();
        loops.push_back(thread->start_loop());
        threads.push_back(std::move(thread));
    }

    // 只有全部创建成功后，才将这些容器移动到成员变量中
    threads_ = std::move(threads);
    loops_ = std::move(loops);
    state_ = State::Running;
}

EventLoop *EventLoopThreadPool::get_next_loop() {
    base_loop_.assert_in_loop_thread();
    if (state_ != State::Running)
        throw std::logic_error("EventLoop ThreadPool state isn't Running");
    if (loops_.empty())
        return &base_loop_;

    EventLoop *loop = loops_.at(next_);
    next_ = (next_ + 1) % loops_.size();

    return loop;
}

std::vector<EventLoop *> EventLoopThreadPool::get_all_loops() const {
    base_loop_.assert_in_loop_thread();
    if (state_ != State::Running)
        throw std::logic_error("EventLoop ThreadPool state isn't Running");
    if (loops_.empty())
        return std::vector<EventLoop *>{&base_loop_};
    return loops_;
}

void EventLoopThreadPool::stop() {
    base_loop_.assert_in_loop_thread();
    if (state_ != State::Running)
        return;
    state_ = State::Stopped;
    loops_.clear();
    threads_.clear(); // clear会自动调用EventLoopThread的析构函数
    next_ = 0;
}

bool EventLoopThreadPool::started() const noexcept {
    return state_ == State::Running;
}
