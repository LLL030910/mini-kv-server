#ifndef TIMER_QUEUE_H
#define TIMER_QUEUE_H

#include <chrono>
#include <cstdint>
#include <functional>
#include <queue>
#include <vector>

#include "channel.h"
#include "event_loop.h"
#include "unique_fd.h"

class TimerQueue {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;
    using TimerCallback = std::function<void()>;
    using TimerId = std::uint64_t;

    explicit TimerQueue(EventLoop& loop);

    ~TimerQueue();

    TimerQueue(const TimerQueue&) = delete;
    TimerQueue& operator=(const TimerQueue&) = delete;
    TimerQueue(TimerQueue&&) = delete;
    TimerQueue& operator=(TimerQueue&&) = delete;

    // 添加一次性定时任务
    TimerId add_timer(std::chrono::milliseconds delay, TimerCallback callback);

    std::size_t size() const;

    bool empty() const;

private:
    struct Timer {
        TimePoint deadline;
        std::uint64_t id;
        TimerCallback callback;
    };

    struct TimerCompare {
        bool operator()(const Timer& a, const Timer& b) const {
            // 1. 判断两个任务的 deadline 是否相同
            if (a.deadline == b.deadline) {
                // 2. 如果相同，按照 id 构造最小堆
                return a.id > b.id;
            }

            // 3. 如果不同，按照 deadline 构造最小堆
            return a.deadline > b.deadline;
        }
    };

    using TimerHeap =
        std::priority_queue<Timer, std::vector<Timer>, TimerCompare>;

    static int create_timerfd();

    void handle_read();

    std::vector<Timer> extract_expired(TimePoint now);

    void reset_timerfd();

    void disarm_timerfd();

    EventLoop& loop_;

    UniqueFd timer_fd_;

    Channel timer_channel_;

    TimerHeap timers_;

    TimerId next_timer_id_ = 1;
};

#endif