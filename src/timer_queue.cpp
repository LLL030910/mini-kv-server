#include "timer_queue.h"

#include <sys/timerfd.h>
#include <unistd.h>

#include <cerrno>
#include <stdexcept>
#include <system_error>

TimerQueue::TimerQueue(EventLoop& loop)
    : loop_(loop),
      timer_fd_(create_timerfd()),
      timer_channel_(timer_fd_.get()) {
    // 4. 检查当前线程是否为所属 EventLoop 线程
    loop_.assert_in_loop_thread();

    // 5. 设置 timer_channel_ 的读回调
    //    捕获 this
    //    调用 handle_read()
    timer_channel_.set_read_callback([this]() { this->handle_read(); });

    // 6. 启用读事件监听
    timer_channel_.enable_reading();

    // 7. 将 timer_channel_ 注册到 EventLoop
    loop_.add_channel(timer_channel_);

    // 注意：暂时不要启动定时器
}

TimerQueue::~TimerQueue() {
    // 1. 从 EventLoop 中移除 timer_channel_
    loop_.remove_channel(timer_channel_);

    // 2. 不需要手动 close(timer_fd_)
}

int TimerQueue::create_timerfd() {
    // 1. 调用 timerfd_create()
    // 2. 时钟类型使用 CLOCK_MONOTONIC
    // 3. 同时设置 TFD_NONBLOCK 和 TFD_CLOEXEC
    int fd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);

    // 4. 检查返回值
    if (fd == -1) {
        // 5. 创建失败抛出 std::system_error
        throw std::system_error(errno, std::generic_category(),
                                "timerfd_create");
    }

    // 6. 返回 fd
    return fd;
}

void TimerQueue::handle_read() {
    // 1. 检查当前线程归属
    loop_.assert_in_loop_thread();

    // 2. 定义 uint64_t expirations 并初始化
    std::uint64_t expirations{};

    // 3. 循环调用 read()
    while (true) {
        ssize_t n = read(timer_fd_.get(), &expirations, sizeof(expirations));
        // 3.1 成功读取 8 字节, break
        if (n == sizeof(expirations))
            break;
        else if (n == -1) {
            // 3.2 errno == EINTR, continue
            if (errno == EINTR) continue;
            // 3.3 errno == EAGAIN, return
            else if (errno == EAGAIN)
                return;
            throw std::system_error(errno, std::generic_category(), "read");
        }
        // 3.4 非预期读取长度, 抛出 runtime_error
        throw std::runtime_error("unexpected timerfd read size");
    }

    // 4. 获取当前时间
    auto now = Clock::now();
    // 5. 提取已到期任务
    auto expired = extract_expired(now);
    // 6. 执行回调
    for (auto& timer : expired) {
        timer.callback();
    }
    // 7. 根据当前最小堆重新设置 timerfd
    reset_timerfd();
}

std::vector<TimerQueue::Timer> TimerQueue::extract_expired(TimePoint now) {
    // 1. 创建局部 vector<Timer> expired
    std::vector<Timer> expired;

    // 2. 循环判断 heap 是否为空
    while (!timers_.empty()) {
        // 2.1 如果堆顶任务的 deadline > now
        //     退出循环
        if (timers_.top().deadline > now) break;

        // 2.2 将堆顶 Timer 对象拷贝到 expired
        expired.push_back(timers_.top());

        // 2.3 删除堆顶任务
        timers_.pop();
    }

    // 3. 返回 expired
    return expired;
}

void TimerQueue::reset_timerfd() {
    // 1. 判断 timers_ 是否为空
    if (timers_.empty()) {
        // 调用 disarm_timerfd()
        // return
        disarm_timerfd();
        return;
    }

    // 2. 获取堆顶任务的 deadline
    auto deadline = timers_.top().deadline;

    // 3. 获取当前时间 now
    auto now = Clock::now();

    // 4. 计算 remaining
    auto remaining = deadline - now;

    // 5. 转换为纳秒数 remaining_ns
    auto remaining_ns =
        std::chrono::duration_cast<std::chrono::nanoseconds>(remaining).count();

    // 6. 如果 remaining_ns <= 0, 将其设置为 1
    // 堆中有已经到期的任务
    if (remaining_ns <= 0) remaining_ns = 1;

    // 7. 定义 itimerspec spec 并零初始化
    itimerspec spec{};

    // 8. 设置 spec.it_value.tv_sec
    constexpr std::int64_t kNanosecondsPerSecond = 1'000'000'000;
    spec.it_value.tv_sec = remaining_ns / kNanosecondsPerSecond;

    // 9. 设置 spec.it_value.tv_nsec
    spec.it_value.tv_nsec = remaining_ns % kNanosecondsPerSecond;

    // 10. 保持 it_interval 为零
    //     使用单次定时器
    if (timerfd_settime(timer_fd_.get(), 0, &spec, nullptr) == -1) {
        // 11.    失败抛出 std::system_error
        throw std::system_error(errno, std::generic_category(),
                                "timerfd_settime");
    }
}

TimerQueue::TimerId TimerQueue::add_timer(std::chrono::milliseconds delay,
                                          TimerCallback callback) {
    // 1. 检查线程归属
    loop_.assert_in_loop_thread();

    // 2. 检查 delay 是否大于 0
    //    不合法抛出 std::invalid_argument
    if (delay.count() <= 0) {
        throw std::invalid_argument("delay must be positive");
    }

    // 3. 检查 callback 是否为空
    //    不合法抛出 std::invalid_argument
    if (!callback) {
        throw std::invalid_argument("empty timer callback");
    }

    // 4. 生成新的 TimerId
    const TimerId id = next_timer_id_++;

    // 5. 获取当前时间
    //    计算 deadline = Clock::now() + delay
    auto deadline = Clock::now() + delay;

    // 6. 定义 bool earliest
    //    在插入之前判断：
    //    timers_ 为空
    //    或者新任务的 deadline 小于原来堆顶的 deadline
    const bool earliest = timers_.empty() || deadline < timers_.top().deadline;

    // 7. 构造 Timer 对象并插入 timers_
    //    使用 std::move(callback)
    timers_.push(Timer{deadline, id, std::move(callback)});

    // 8. 如果 earliest 为 true
    //    调用 reset_timerfd()
    if (earliest) reset_timerfd();

    // 9. 返回当前任务的 id
    return id;
}

void TimerQueue::disarm_timerfd() {
    // 1. 定义 itimerspec 并进行零初始化
    itimerspec spec{};

    // 2. 调用 timerfd_settime()
    if (timerfd_settime(timer_fd_.get(), 0, &spec, nullptr) == -1) {
        // 3. 失败抛出 std::system_error
        throw std::system_error(errno, std::generic_category(),
                                "timerfd_settime");
    }
}

std::size_t TimerQueue::size() const {
    // 1. 检查线程归属
    loop_.assert_in_loop_thread();

    // 2. 返回最小堆中的任务数量
    return timers_.size();
}

bool TimerQueue::empty() const {
    // 1. 检查线程归属
    loop_.assert_in_loop_thread();

    // 2. 判断最小堆是否为空
    return timers_.empty();
}