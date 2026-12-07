#include "epoll_poller.h"
#include <system_error>

EpollPoller::EpollPoller() : events_(INITIAL_EVENT_SIZE) {

    // 1: 调用 epoll_create1 创建 epoll 实例
    // 使用 EPOLL_CLOEXEC
    int raw_epfd = epoll_create1(EPOLL_CLOEXEC);

    // 2: 检查返回值
    // 失败则抛出 std::system_error
    if (raw_epfd == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_create1");
    }
    // 3: 将成功创建的 epoll fd 交给 epfd_ 管理
    epfd_ = UniqueFd(raw_epfd);
}

void EpollPoller::add(int fd, std::uint32_t events) {
    // 1. 创建 epoll_event
    epoll_event ev{};
    // 2. 设置 events 和 data.fd
    ev.events = events;
    ev.data.fd = fd;
    // 调用 EPOLL_CTL_ADD
    if (epoll_ctl(epfd_.get(), EPOLL_CTL_ADD, fd, &ev) == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_ctl ADD");
    }
}
void EpollPoller::add(int fd, std::uint32_t events,
                      std::uint64_t registration_id) {
    epoll_event ev{};
    // 2. 设置 events 和 data.u64
    ev.events = events;
    ev.data.u64 = registration_id;
    // 调用 EPOLL_CTL_ADD
    if (epoll_ctl(epfd_.get(), EPOLL_CTL_ADD, fd, &ev) == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_ctl ADD");
    }
}

void EpollPoller::modify(int fd, std::uint32_t events) {
    // 创建 epoll_event
    epoll_event ev{};
    // 设置 events 和 data.fd
    ev.events = events;
    ev.data.fd = fd;
    // 调用 EPOLL_CTL_MOD
    if (epoll_ctl(epfd_.get(), EPOLL_CTL_MOD, fd, &ev) == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_ctl MOD");
    }
}

void EpollPoller::modify(int fd, std::uint32_t events,
                         std::uint64_t registration_id) {
    // 创建 epoll_event
    epoll_event ev{};
    // 设置 events 和 data.fd
    ev.events = events;
    ev.data.u64 = registration_id;
    // 调用 EPOLL_CTL_MOD
    if (epoll_ctl(epfd_.get(), EPOLL_CTL_MOD, fd, &ev) == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_ctl MOD");
    }
}

void EpollPoller::remove(int fd) {
    // 调用 epoll_ctl DEL
    if (epoll_ctl(epfd_.get(), EPOLL_CTL_DEL, fd, nullptr) == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_ctl DEL");
    }
}

int EpollPoller::wait(int timeout_ms) {
    // 1: 调用 epoll_wait
    // 使用 events_.data() 作为事件数组
    int n = epoll_wait(epfd_.get(), events_.data(),
                       static_cast<int>(events_.size()), timeout_ms);

    // 2: 返回 -1 时检查 errno
    // EINTR：将 active_count_ 置为 0，返回 0
    // 其他错误：抛出异常
    if (n == -1) {
        if (errno == EINTR) {
            active_count_ = 0;
            return 0;
        }
        throw std::system_error(errno, std::generic_category(), "epoll_wait");
    }

    // 3: 将有效事件数量保存到 active_count_
    active_count_ = n;

    // 4: 返回 active_count_
    return active_count_;
}

const epoll_event &EpollPoller::active_event(int index) const {
    // 检查 index 是否在有效事件范围内
    if (index < 0 || index >= active_count_) {
        throw std::out_of_range("index out of range");
    }
    // 不合法则抛出 std::out_of_range
    // 返回对应的 events_[index]
    return events_[index];
}