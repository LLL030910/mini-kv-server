#include "event_loop.h"
#include <iostream>
#include <stdexcept>
#include <sys/eventfd.h>
#include <unistd.h>

EventLoop::EventLoop()
    : wakeup_fd_(create_eventfd()), wakeup_channel_(wakeup_fd_.get()),
      thread_id_(std::this_thread::get_id()) {
    // 1. 设置 wakeup_channel_ 的读回调
    wakeup_channel_.set_read_callback([this]() { this->handle_wakeup(); });
    // 2. 启用读事件监听
    wakeup_channel_.enable_reading();
    // 3. 注册 wakeup_channel_
    this->add_channel(wakeup_channel_);
}

void EventLoop::add_channel(Channel &channel) {
    assert_in_loop_thread();
    // 1. 检查 fd 是否已经注册
    if (channels_.find(channel.fd()) != channels_.end()) {
        throw std::logic_error("channel already registered");
    }

    // 2. 获取新的 generation
    const std::uint32_t generation = next_generation_++;

    // 3. 通过 make_token() 生成 token
    std::uint64_t token = make_token(channel.fd(), generation);

    // 4. 向 channels_ 插入 ChannelRegistration
    channels_.emplace(channel.fd(), ChannelRegistration{&channel, generation});

    try {
        // 5. 调用三个参数版本的 poller_.add()
        poller_.add(channel.fd(), channel.events(), token);
    } catch (...) {
        // 6. 注册失败，删除 map 中的记录
        channels_.erase(channel.fd());
        // 7. 重新抛出异常
        throw;
    }
}

// 更新已经注册的 Channel 的监听事件
void EventLoop::update_channel(Channel &channel) {
    assert_in_loop_thread();
    auto it = channels_.find(channel.fd());
    if (it == channels_.end() || it->second.channel != &channel) {
        throw std::logic_error("update channel");
    }
    std::uint64_t token = make_token(channel.fd(), it->second.generation);
    poller_.modify(channel.fd(), channel.events(), token);
}

// 取消 epoll 监听并删除映射关系
void EventLoop::remove_channel(Channel &channel) {
    assert_in_loop_thread();
    auto it = channels_.find(channel.fd());
    if (it == channels_.end() || it->second.channel != &channel) {
        throw std::logic_error("remove channel");
    }
    poller_.remove(channel.fd());
    channels_.erase(it);
}

// 判断 fd 是否已经注册
bool EventLoop::has_channel(int fd) const {
    assert_in_loop_thread();
    return channels_.find(fd) != channels_.end();
}

// 返回已注册的 Channel 数量
std::size_t EventLoop::channel_count() const {
    assert_in_loop_thread();
    // 增加了wakeup_channel，不影响测试所以-1
    return channels_.size() - 1;
}

// 等待并处理一批就绪事件，返回 wait 得到的事件数
int EventLoop::loop_once(int timeout_ms) {
    assert_in_loop_thread();
    // 1. 调用 poller_.wait() 获取就绪事件数量
    int n = poller_.wait(timeout_ms);

    // 2. 遍历本轮所有就绪事件
    for (int i = 0; i < n; i++) {
        // 3. 获取当前 epoll_event
        const epoll_event &event = poller_.active_event(i);
        // 4. 通过event.data.u64获取token
        std::uint64_t token = event.data.u64;
        // 5. 提取token的低32位 fd
        int fd = extract_fd(token);
        // 6. 提取token的高32位 generation
        std::uint32_t generation = extract_generation(token);
        // 7. 根据 fd 查找 Channel
        auto it = channels_.find(fd);
        // 8. 如果没有找到，continue
        if (it == channels_.end())
            continue;
        // 9. 找到了但generation不一致
        if (it->second.generation != generation) {
            continue;
        }

        // 10. 获取 Channel 指针
        Channel *channel = it->second.channel;
        // 11. 设置 Channel 的 revents_
        channel->set_revents(event.events);
        // 12. 调用 Channel::handle_event()
        channel->handle_event();
    }

    // 执行用户态用户队列
    do_pending_functors();

    // 返回 epoll_wait 得到的就绪事件数量
    return n;
}

void EventLoop::loop() {
    assert_in_loop_thread();
    // 1. 检查 looping_，防止重复进入事件循环
    if (looping_) {
        throw std::logic_error("EventLoop is already running");
    }

    // 2. 设置 looping_ = true
    looping_ = true;

    // 4. 收到退出请求时，正确退出；退出请求被消费后，允许 EventLoop 再次启动。
    try {
        while (!quit_.exchange(false)) {
            loop_once(-1);
        }
    } catch (...) {
        // 5. 退出循环后设置 looping_ = false
        looping_ = false;
        throw;
    }
    looping_ = false;
}

void EventLoop::quit() {
    // 1. 将原子退出标志设置为 true
    quit_.store(true);

    // 2. 判断当前线程是否为 EventLoop 所属线程
    if (!is_in_loop_thread()) {
        // 3. 如果不是所属线程，调用 wakeup()
        wakeup();
    }
}

std::uint64_t EventLoop::make_token(int fd, std::uint32_t generation) noexcept {
    uint64_t token = (static_cast<std::uint64_t>(generation) << 32) |
                     static_cast<std::uint32_t>(fd);
    return token;
}
int EventLoop::extract_fd(std::uint64_t token) noexcept {
    std::uint64_t mask = 0xFFFFFFFFULL;
    return static_cast<int>(mask & token);
}
std::uint32_t EventLoop::extract_generation(std::uint64_t token) noexcept {
    return static_cast<std::uint32_t>(token >> 32);
}

int EventLoop::create_eventfd() {
    // 1. 创建非阻塞 eventfd
    int fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    // 2. 检查创建是否成功
    if (fd == -1) {
        // 3. 失败时抛出 std::system_error
        throw std::system_error(errno, std::generic_category(), "eventfd");
    }

    // 4. 返回 fd
    return fd;
}

void EventLoop::wakeup() {
    std::uint64_t value = 1;

    while (true) {
        ssize_t n = write(wakeup_fd_.get(), &value, sizeof(value));

        // 情况1：成功写入8字节
        if (n == 8)
            return;
        else if (n == -1) {
            // 情况2：EINTR
            if (errno == EINTR)
                continue;
            // 情况3：EAGAIN
            else if (errno == EAGAIN)
                return;
            // 情况4：其他异常
            throw std::system_error(errno, std::generic_category(),
                                    "eventfd write");
        } else {
            throw std::runtime_error("unexpected eventfd write size");
        }
    }
}

void EventLoop::handle_wakeup() {
    std::uint64_t value = 0;

    while (true) {
        ssize_t n = read(wakeup_fd_.get(), &value, sizeof(value));

        // 情况1：成功读取8字节
        if (n == 8) {
            // std::cout << "[EventLoop] wakeup value: " << value << std::endl;
            return;
        } else if (n == -1) {
            // 情况2：EINTR
            if (errno == EINTR)
                continue;
            // 情况3：EAGAIN
            else if (errno == EAGAIN)
                return;
            // 情况4：其他异常
            throw std::system_error(errno, std::generic_category(),
                                    "eventfd read");
        } else {
            throw std::runtime_error("unexpected eventfd read size");
        }
    }
}

bool EventLoop::is_in_loop_thread() const noexcept {
    // 判断当前线程是否为 EventLoop 所属线程
    return thread_id_ == std::this_thread::get_id();
}

void EventLoop::run_in_loop(Functor cb) {
    // 1. 判断当前线程是否为 EventLoop 所属线程
    if (is_in_loop_thread()) {
        // 2. 如果是，直接执行 cb()
        cb();
    } else {
        // 3. 如果不是，调用 queue_in_loop()
        queue_in_loop(std::move(cb));
    }
}

void EventLoop::queue_in_loop(Functor cb) {
    {
        // 1. 使用 std::lock_guard 加锁
        std::lock_guard<std::mutex> lock(mutex_);

        // 2. 将 cb 移动到 pending_functors_
        pending_functors_.push_back(std::move(cb));
    }

    // 3. 调用 wakeup()
    wakeup();
}

void EventLoop::do_pending_functors() {
    // 1. 创建一个局部 vector<Functor>
    std::vector<Functor> functors;
    {
        // 2. 获取 mutex
        std::lock_guard<std::mutex> lock(mutex_);

        // 3. 使用 swap 将共享任务队列交换到局部队列
        functors.swap(pending_functors_);
    }

    // 4. 遍历局部任务队列
    for (auto &cb : functors) {
        // 5. 执行每一个任务
        cb();
    }
}

void EventLoop::assert_in_loop_thread() const {
    if (is_in_loop_thread())
        return;
    throw std::logic_error("EventLoop accessed from non-owner thread");
}