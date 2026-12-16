#include "unique_fd.h"

#include <unistd.h>

#include <iostream>
#include <utility>

UniqueFd::UniqueFd(int fd) noexcept : fd_(fd) {
#ifndef NDEBUG
    std::cout << "UniqueFd(int fd) is called\n";
#endif
}

UniqueFd::UniqueFd(UniqueFd&& other) noexcept
    : fd_(std::exchange(other.fd_, -1)) {
#ifndef NDEBUG
    std::cout << "UniqueFd(UniqueFd &&other) is called\n";
#endif
}
UniqueFd& UniqueFd::operator=(UniqueFd&& other) noexcept {
#ifndef NDEBUG
    std::cout << "operator=(UniqueFd &&other) is called\n";
#endif
    if (&other != this) {
        if (this->fd_ >= 0) close(this->fd_);
        this->fd_ = std::exchange(other.fd_, -1);
    }
    return *this;
}

UniqueFd::~UniqueFd() noexcept {
#ifndef NDEBUG
    std::cout << "[UniqueFd] close fd=" << fd_ << '\n';
#endif
    if (fd_ >= 0) close(fd_);
}

int UniqueFd::get() const noexcept { return fd_; }

void UniqueFd::reset() noexcept {
    if (fd_ >= 0) {
        close(fd_);
        fd_ = -1;
    }
}