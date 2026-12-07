#ifndef EPOLL_POLLER_H
#define EPOLL_POLLER_H

#include "unique_fd.h"

#include <cstdint>
#include <sys/epoll.h>
#include <vector>

class EpollPoller {
public:
    EpollPoller();

    ~EpollPoller() = default;

    EpollPoller(const EpollPoller &) = delete;
    EpollPoller &operator=(const EpollPoller &) = delete;

    void add(int fd, std::uint32_t events);
    void add(int fd, std::uint32_t events, std::uint64_t registration_id);

    void modify(int fd, std::uint32_t events);
    void modify(int fd, std::uint32_t events, std::uint64_t registration_id);

    void remove(int fd);

    int wait(int timeout_ms);

    const epoll_event &active_event(int index) const;

private:
    static constexpr int INITIAL_EVENT_SIZE = 64;

    UniqueFd epfd_;

    // epoll_wait返回的事件
    std::vector<epoll_event> events_;

    int active_count_ = 0;
};

#endif