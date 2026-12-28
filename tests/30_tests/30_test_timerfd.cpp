#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/timerfd.h>
#include <unistd.h>

#include <cassert>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>
#include <system_error>
#include <thread>

#include "channel.h"
#include "event_loop.h"
#include "unique_fd.h"

UniqueFd create_timerfd(bool nonblocking) {
    // 1. 定义 flags，默认包含 TFD_CLOEXEC
    int flags = TFD_CLOEXEC;

    // 2. 如果 nonblocking 为 true
    //    追加 TFD_NONBLOCK
    if (nonblocking) {
        flags |= TFD_NONBLOCK;
    }

    // 3. 调用 timerfd_create()
    //    使用 CLOCK_MONOTONIC
    int fd = timerfd_create(CLOCK_MONOTONIC, flags);

    // 4. 检查返回值
    //    创建失败抛出 std::system_error
    if (fd == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "timerfd_create");
    }

    // 5. 返回 UniqueFd 对象
    return UniqueFd(fd);
}

// 单次定时器设置函数
void set_one_shot_timer(int fd, int timeout_ms) {
    // 1. 检查 timeout_ms 是否大于 0
    //    否则抛出 std::invalid_argument
    if (timeout_ms <= 0) {
        throw std::invalid_argument("timeout_ms must > 0");
    }

    // 2. 定义 itimerspec 并零初始化
    itimerspec spec{};

    // 3. 将毫秒转换为秒和纳秒
    //    设置 it_value.tv_sec
    //    设置 it_value.tv_nsec
    spec.it_value.tv_sec = timeout_ms / 1000;
    spec.it_value.tv_nsec = (timeout_ms % 1000) * 1000000;

    // 4. 调用 timerfd_settime()
    if (timerfd_settime(fd, 0, &spec, nullptr) == -1) {
        // 5. 检查返回值
        //    失败抛出 std::system_error
        throw std::system_error(errno, std::generic_category(),
                                "timerfd_settime");
    }
}

// 周期定时器设置函数
void set_periodic_timer(int fd, int initial_ms, int interval_ms) {
    // 1. 检查 initial_ms 和 interval_ms 均大于 0
    if (initial_ms <= 0 || interval_ms <= 0) {
        throw std::invalid_argument("initial_ms and interval_ms must > 0");
    }

    // 2. 定义 itimerspec 并零初始化
    itimerspec spec{};

    // 3. 设置 it_value
    //    第一次到期时间
    spec.it_value.tv_sec = initial_ms / 1000;
    spec.it_value.tv_nsec = (initial_ms % 1000) * 1000000;

    // 4. 设置 it_interval
    //    后续到期的时间间隔
    spec.it_interval.tv_sec = interval_ms / 1000;
    spec.it_interval.tv_nsec = (interval_ms % 1000) * 1000000;

    // 5. 调用 timerfd_settime()
    if (timerfd_settime(fd, 0, &spec, nullptr) == -1) {
        // 6. 失败抛出 std::system_error
        throw std::system_error(errno, std::generic_category(),
                                "timerfd_settime");
    }
}

// 取消定时器函数
void disarm_timer(int fd) {
    // 1. 定义 itimerspec 并进行零初始化
    itimerspec spec{};

    // 2. 调用 timerfd_settime()
    if (timerfd_settime(fd, 0, &spec, nullptr) == -1) {
        // 3. 失败抛出 std::system_error
        throw std::system_error(errno, std::generic_category(),
                                "timerfd_settime");
    }
}

int wait_events(int epfd, epoll_event* events, int max_events, int timeout_ms) {
    while (true) {
        // 1. 调用 epoll_wait()
        int n = epoll_wait(epfd, events, max_events, timeout_ms);

        // 2. 如果 n >= 0，直接返回 n
        if (n >= 0)
            return n;
        else if (n == -1) {
            // 3. 如果 errno == EINTR，继续等待
            if (errno == EINTR) continue;
            throw std::system_error(errno, std::system_category(),
                                    "epoll_wait");
        }

        // 4. 其他错误抛出 std::system_error
        throw std::runtime_error("epoll_wait");
    }
}

std::uint64_t read_timerfd(int fd) {
    std::uint64_t expirations = 0;

    while (true) {
        ssize_t n;

        // 1. 调用 read
        n = read(fd, &expirations, sizeof(expirations));

        // 2. 成功读取完整的 8 字节
        //    返回 expirations
        if (n == sizeof(expirations)) {
            return expirations;
        } else if (n == -1) {
            // 3. 如果 errno == EINTR
            //    重新读取
            if (errno == EINTR) continue;
            // 4. 其他系统调用错误
            //    抛出 std::system_error
            throw std::system_error(errno, std::generic_category(), "read");
        }
        // 5. 返回值长度异常
        //    抛出 std::runtime_error
        throw std::runtime_error("unexpected timerfd read size");
    }
}

// 实现单次定时器测试
void test_one_shot_timer() {
    // 1. 创建阻塞模式的 timerfd
    UniqueFd timerfd = create_timerfd(false);

    // 5. 记录开始时间
    auto start = std::chrono::steady_clock::now();

    // 6. 调用 timerfd_settime() 启动定时器
    set_one_shot_timer(timerfd.get(), 2000);

    std::cout << "Waiting for timer..." << std::endl;

    // 8. 定义 std::uint64_t expirations = 0
    std::uint64_t expirations = 0;

    // 9. 调用 read()
    //    如果被 EINTR 中断，则重新读取
    ssize_t n;
    while (true) {
        n = read(timerfd.get(), &expirations, sizeof(expirations));
        // 10. 检查 read 返回值
        if (n == sizeof(expirations)) {
            break;
        } else if (n == -1) {
            if (errno == EINTR) continue;
            throw std::system_error(errno, std::generic_category(), "read");
        }
        throw std::runtime_error("unexpected timerfd read size");
    }

    // 11. 记录结束时间
    auto end = std::chrono::steady_clock::now();

    // 12. 计算经过的毫秒数
    auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(end - start)
            .count();

    // 13. 打印 read 返回值、累计到期次数、等待时间
    std::cout << "read return: " << n << " expirations: " << expirations
              << " elapsed: " << elapsed << std::endl;

    // 14. 断言 read 返回值等于 sizeof(expirations)
    assert(n == sizeof(expirations));

    // 15. 断言 expirations 等于 1
    assert(expirations == 1);

    std::cout << "test_one_shot_timer PASS\n";
}

void test_nonblocking_timer() {
    // 1. 创建非阻塞 timerfd
    UniqueFd timerfd = create_timerfd(true);

    // 2. 设置 2000ms 后到期
    set_one_shot_timer(timerfd.get(), 2000);

    std::uint64_t expirations = 0;
    ssize_t n;

    // 第一次读取
    // 3. 立即调用 read()
    n = read(timerfd.get(), &expirations, sizeof(expirations));

    // 4. 断言 n == -1
    assert(n == -1);

    // 5. 断言 errno == EAGAIN
    assert(errno == EAGAIN);

    std::cout << "read before expiration PASS\n";

    // 6. sleep(3)，等待定时器到期
    sleep(3);

    // 第二次读取
    // 7. 调用 read()
    n = read(timerfd.get(), &expirations, sizeof(expirations));

    // 8. 断言成功读取 8 字节
    assert(n == sizeof(expirations));

    // 9. 断言 expirations == 1
    assert(expirations == 1);

    std::cout << "read after expiration PASS\n";

    // 第三次读取
    // 10. 再次调用 read()
    n = read(timerfd.get(), &expirations, sizeof(expirations));

    // 11. 断言 n == -1
    assert(n == -1);

    // 12. 断言 errno == EAGAIN
    assert(errno == EAGAIN);

    std::cout << "read after consume PASS\n";

    std::cout << "test_nonblocking_timer PASS\n";
}

// 测试周期定时器
void test_periodic_timer() {
    // 1. 创建阻塞模式 timerfd
    UniqueFd timerfd = create_timerfd(false);

    // 2. 记录开始时间
    auto start = std::chrono::steady_clock::now();

    // 3. 设置周期定时器
    //    initial_ms = 1000
    //    interval_ms = 500
    set_periodic_timer(timerfd.get(), 1000, 500);

    for (int i = 0; i < 5; ++i) {
        // 4. 定义 expirations
        std::uint64_t expirations = 0;
        ssize_t n;

        // 5. 调用 read，处理 EINTR
        while (true) {
            n = read(timerfd.get(), &expirations, sizeof(expirations));
            // 6. 检查返回值
            if (n == sizeof(expirations)) {
                break;
            } else if (n == -1) {
                if (errno == EINTR) continue;
                throw std::system_error(errno, std::generic_category(), "read");
            }
            throw std::runtime_error("unexpected timerfd read size");
        }

        // 7. 计算从启动开始经过的毫秒数
        auto end = std::chrono::steady_clock::now();
        auto elapsed =
            std::chrono::duration_cast<std::chrono::milliseconds>(end - start)
                .count();

        // 8. 打印当前读取次数、到期次数、累计耗时
        std::cout << "i: " << i << " expirations: " << expirations
                  << " elapsed: " << elapsed << std::endl;
    }

    std::cout << "test_periodic_timer PASS\n";
}

// 测试累计到期次数
void test_accumulated_expirations() {
    // 1. 创建阻塞模式 timerfd
    UniqueFd timerfd = create_timerfd(false);

    // 2. 记录开始时间
    auto start = std::chrono::steady_clock::now();

    // 3. 设置周期定时器
    //    initial_ms = 500
    //    interval_ms = 500
    set_periodic_timer(timerfd.get(), 500, 500);

    // 4. 模拟线程处理其他任务，延迟 1750ms
    std::this_thread::sleep_for(std::chrono::milliseconds(1750));

    std::uint64_t expirations = 0;
    ssize_t n;

    // 5. 第一次读取 timerfd
    n = read(timerfd.get(), &expirations, sizeof(expirations));

    auto end = std::chrono::steady_clock::now();
    auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(end - start)
            .count();

    // 6. 打印 expirations 和累计耗时
    std::cout << "expirations: " << expirations << " elapsed: " << elapsed
              << std::endl;

    // 7. 断言 expirations >= 3
    assert(expirations >= 3);

    // 8. 立即进行第二次读取
    n = read(timerfd.get(), &expirations, sizeof(expirations));

    // 9. 打印 expirations 和累计耗时
    end = std::chrono::steady_clock::now();
    elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(end - start)
                  .count();

    std::cout << "expirations: " << expirations << " elapsed: " << elapsed
              << std::endl;

    std::cout << "test_accumulated_expirations PASS\n";
}

void test_reset_timer() {
    // 1. 创建阻塞模式 timerfd
    UniqueFd timerfd = create_timerfd(false);

    // 2. 记录开始时间
    auto start = std::chrono::steady_clock::now();

    // 3. 设置 2000ms 后到期
    set_one_shot_timer(timerfd.get(), 2000);

    // 4. 睡眠 1000ms
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));

    // 5. 对同一个 timerfd 重新设置 2000ms 后到期
    set_one_shot_timer(timerfd.get(), 2000);

    // 6. 调用 read_timerfd() 阻塞读取
    uint64_t expirations = read_timerfd(timerfd.get());

    // 7. 计算总耗时
    auto end = std::chrono::steady_clock::now();
    auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(end - start)
            .count();

    // 8. 打印 expirations 和 elapsed
    std::cout << "expirations: " << expirations << " elapsed: " << elapsed
              << std::endl;

    // 9. 断言 expirations == 1
    assert(expirations == 1);

    // 10. 断言 elapsed >= 3000
    assert(elapsed >= 3000);

    std::cout << "test_reset_timer PASS\n";
}

// 测试取消和重新启动
void test_disarm_timer() {
    // 1. 创建非阻塞模式 timerfd
    UniqueFd timerfd = create_timerfd(true);

    // 2. 设置 1000ms 后到期
    set_one_shot_timer(timerfd.get(), 1000);

    // 3. 睡眠 500ms
    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    // 4. 调用 disarm_timer()
    disarm_timer(timerfd.get());

    // 5. 再睡眠 1000ms
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));

    // 6. 调用 read()
    uint64_t expirations = 0;
    ssize_t n;
    n = read(timerfd.get(), &expirations, sizeof(expirations));

    // 7. 断言 n == -1
    assert(n == -1);

    // 8. 断言 errno == EAGAIN
    assert(errno == EAGAIN);

    std::cout << "disarm timer PASS\n";

    // 9. 使用同一个 fd 重新设置 1000ms 后到期
    set_one_shot_timer(timerfd.get(), 1000);

    // 10. 睡眠 1500ms
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));

    // 11. 调用 read_timerfd()
    expirations = read_timerfd(timerfd.get());

    // 12. 断言 expirations == 1
    assert(expirations == 1);

    std::cout << "restart timer PASS\n";
}

void test_reset_pending_expirations() {
    // 1. 创建非阻塞 timerfd
    UniqueFd timerfd = create_timerfd(true);

    // 2. 设置 500ms 后到期
    set_one_shot_timer(timerfd.get(), 500);

    // 3. 睡眠 1000ms，确保定时器已经到期
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));

    // 4. 不调用 read

    // 5. 重新设置 2000ms 后到期
    set_one_shot_timer(timerfd.get(), 2000);

    // 6. 立即调用 read()
    ssize_t n;
    uint64_t expirations = 0;
    n = read(timerfd.get(), &expirations, sizeof(expirations));

    // 7. 记录返回值和 errno
    assert(n == -1);
    assert(errno == EAGAIN);

    // 8. 打印实验结果
    if (n == -1) {
        int saved_errno = errno;

        std::cout << "errno: " << saved_errno << std::endl;
    }

    // 9. 睡眠 2500ms
    std::this_thread::sleep_for(std::chrono::milliseconds(2500));

    // 10. 再次读取并打印 expirations
    n = read(timerfd.get(), &expirations, sizeof(expirations));
    std::cout << "n: " << n << " expirations: " << expirations << std::endl;

    std::cout << "reset pending expirations PASS\n";
}

void test_timerfd_epoll() {
    // 1. 使用 epoll_create1() 创建 epoll 实例
    //    设置 EPOLL_CLOEXEC
    //    使用 UniqueFd 管理
    int raw_epfd = epoll_create1(EPOLL_CLOEXEC);

    if (raw_epfd == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_create1");
    }

    UniqueFd epfd(raw_epfd);

    // 2. 创建非阻塞 timerfd
    UniqueFd timerfd = create_timerfd(true);

    // 3. 定义 epoll_event ev{}
    //    设置 ev.events = EPOLLIN
    //    设置 ev.data.fd
    epoll_event ev{};
    ev.events = EPOLLIN;
    ev.data.fd = timerfd.get();

    // 4. 使用 EPOLL_CTL_ADD 注册 timerfd
    //    检查返回值
    if (epoll_ctl(epfd.get(), EPOLL_CTL_ADD, timerfd.get(), &ev) == -1) {
        throw std::system_error(errno, std::system_category(), "epoll_ctl");
    }

    // 5. 记录开始时间
    auto start = std::chrono::steady_clock::now();

    // 6. 设置单次定时器，1000ms 后到期
    set_one_shot_timer(timerfd.get(), 1000);

    epoll_event events[16]{};

    // 7. 调用 epoll_wait()
    //    timeout 参数设置为 3000ms
    //    处理 EINTR
    int n;
    while (true) {
        n = epoll_wait(epfd.get(), events, 16, 3000);
        // 8. 检查返回值
        //    -1：系统调用错误
        //     0：等待超时，实验失败
        //    >0：存在就绪事件
        if (n > 0)
            break;
        else if (n == -1) {
            if (errno == EINTR) continue;
            throw std::system_error(errno, std::system_category(),
                                    "epoll_wait");
        }
        throw std::runtime_error("epoll_wait");
    }

    // 9. 断言就绪事件数量为 1
    assert(n == 1);

    // 10. 检查 events[0].data.fd
    assert(events[0].data.fd == timerfd.get());

    // 11. 检查 events[0].events 是否包含 EPOLLIN
    assert(events[0].events & EPOLLIN != 0);

    // 12. 调用 read_timerfd() 消费到期次数
    uint64_t expirations = read_timerfd(timerfd.get());

    // 13. 断言 expirations == 1
    assert(expirations == 1);

    // 14. 计算累计耗时并打印
    auto end = std::chrono::steady_clock::now();
    auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(end - start)
            .count();

    std::cout << "expirations: " << expirations << " elapsed: " << elapsed
              << std::endl;

    // 15. 不重新调用 epoll_ctl()

    // 16. 对原来的 timerfd 重新设置 500ms 后到期
    set_one_shot_timer(timerfd.get(), 500);

    // 17. 再次调用 epoll_wait()
    n = epoll_wait(epfd.get(), events, 16, 3000);

    // 18. 检查就绪事件
    assert(n == 1);
    assert(events[0].data.fd == timerfd.get());
    assert(events[0].events |= EPOLLIN);

    // 19. 调用 read_timerfd()
    expirations = read_timerfd(timerfd.get());
    assert(expirations == 1);

    // 20. 打印累计耗时
    end = std::chrono::steady_clock::now();
    elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(end - start)
                  .count();

    std::cout << "expirations: " << expirations << " elapsed: " << elapsed
              << std::endl;

    std::cout << "test_timerfd_epoll PASS\n";
}

void test_timerfd_trigger_mode(bool use_et) {
    // 1. 创建 epoll 实例
    int raw_epfd = epoll_create1(EPOLL_CLOEXEC);

    if (raw_epfd == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_create1");
    }

    UniqueFd epfd(raw_epfd);

    // 2. 创建非阻塞 timerfd
    UniqueFd timerfd = create_timerfd(true);

    // 3. 设置监听事件
    epoll_event ev{};
    ev.events = EPOLLIN;

    if (use_et) {
        ev.events |= EPOLLET;
    }

    // 4. 设置 ev.data.fd
    ev.data.fd = timerfd.get();

    // 5. 注册 timerfd
    if (epoll_ctl(epfd.get(), EPOLL_CTL_ADD, timerfd.get(), &ev) == -1) {
        throw std::system_error(errno, std::system_category(), "epoll_ctl");
    }

    // 6. 设置 500ms 后到期
    set_one_shot_timer(timerfd.get(), 500);

    epoll_event events[16]{};

    // 7. 第一次 wait_events，超时 2000ms
    int n = wait_events(epfd.get(), events, 16, 2000);

    // 8. 断言 n == 1
    //    检查 fd 和 EPOLLIN
    assert(n == 1);
    assert(events[0].data.fd == timerfd.get());
    assert(events[0].events & EPOLLIN);

    // 9. 注意！！此处不要调用 read()

    // 10. 记录开始时间
    auto start = std::chrono::steady_clock::now();

    // 11. 第二次 wait_events，超时 300ms
    n = wait_events(epfd.get(), events, 16, 300);

    // 12. 计算第二次等待耗时
    auto end = std::chrono::steady_clock::now();
    auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(end - start)
            .count();

    // 13. 打印当前模式、返回值、等待耗时
    std::cout << (use_et ? "ET" : "LT") << " n: " << n
              << " elapsed: " << elapsed << std::endl;

    // 14. 如果是 ET，断言 n == 0
    //     如果是 LT，断言 n == 1
    if (use_et)
        assert(n == 0);
    else
        assert(n == 1);

    // 15. 调用 read_timerfd() 消费到期次数
    uint64_t expirations = read_timerfd(timerfd.get());

    // 16. 断言 expirations == 1
    assert(expirations == 1);

    // 17. 第三次 wait_events，超时 300ms
    n = wait_events(epfd.get(), events, 16, 300);

    // 18. 断言 n == 0
    assert(n == 0);

    std::cout << "test_timerfd_trigger_mode PASS\n";
}

void test_epoll_wait_timeout() {
    // 1. 创建 epoll 实例
    int raw_epfd = epoll_create1(EPOLL_CLOEXEC);

    if (raw_epfd == -1) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_create1");
    }

    UniqueFd epfd(raw_epfd);

    // 2. 创建非阻塞 timerfd
    UniqueFd timerfd = create_timerfd(true);

    // 3. 注册 EPOLLIN
    epoll_event ev{};
    ev.events = EPOLLIN;

    ev.data.fd = timerfd.get();

    if (epoll_ctl(epfd.get(), EPOLL_CTL_ADD, timerfd.get(), &ev) == -1) {
        throw std::system_error(errno, std::system_category(), "epoll_ctl");
    }

    // 4. 设置 1500ms 后到期
    set_one_shot_timer(timerfd.get(), 1500);

    // 5. 第一次 wait_events，超时 500ms
    epoll_event events[16]{};
    int n = wait_events(epfd.get(), events, 16, 500);

    // 6. 断言 n == 0
    assert(n == 0);

    // 7. 第二次 wait_events，超时 3000ms
    n = wait_events(epfd.get(), events, 16, 3000);

    // 8. 断言 n == 1
    assert(n == 1);

    // 9. 读取 timerfd
    uint64_t expirations = read_timerfd(timerfd.get());

    // 10. 断言 expirations == 1
    assert(expirations == 1);

    std::cout << "test_epoll_wait_timeout PASS\n";
}

void test_timerfd_event_loop() {
    // 1. 创建 EventLoop 对象
    EventLoop loop;

    // 2. 创建非阻塞 timerfd
    UniqueFd timerfd = create_timerfd(true);

    // 3. 创建 timer_channel
    //    使用 timerfd 对应的原始 fd
    Channel timer_channel(timerfd.get());

    // 4. 定义回调执行次数
    int callback_count = 0;

    // 5. 定义累计到期次数
    std::uint64_t total_expirations = 0;

    // 6. 设置 timer_channel 的读回调
    //    使用 lambda 引用捕获
    timer_channel.set_read_callback([&]() {
        uint64_t expirations = read_timerfd(timerfd.get());
        callback_count++;
        total_expirations += expirations;
        std::cout << "read callback is called\n";
    });
    //
    //    6.1 调用 read_timerfd()
    //    6.2 callback_count++
    //    6.3 累加 total_expirations
    //    6.4 打印回调执行信息

    // 7. 启用读事件监听
    //    enable_reading()
    timer_channel.enable_reading();

    // 8. 注册到 EventLoop
    //    add_channel()
    loop.add_channel(timer_channel);

    // 9. 断言 loop.has_channel()
    //    断言 loop.channel_count() == 1
    assert(loop.has_channel(timerfd.get()));
    assert(loop.channel_count() == 1);

    // 10. 设置 500ms 后到期
    set_one_shot_timer(timerfd.get(), 500);

    // 11. 调用 loop.loop_once(2000)
    int n = loop.loop_once(2000);

    // 12. 断言返回的就绪事件数量为 1
    assert(n == 1);

    // 13. 断言 callback_count == 1
    assert(callback_count == 1);

    // 14. 断言 total_expirations == 1
    assert(total_expirations == 1);

    // 15. 再次调用 loop.loop_once(300)
    n = loop.loop_once(300);

    // 16. 断言返回值为 0
    //     断言 callback_count 仍然为 1
    assert(n == 0);
    assert(callback_count == 1);

    // 17. 调用 remove_channel()
    loop.remove_channel(timer_channel);

    // 18. 断言该 Channel 已经不存在
    //     断言 channel_count() == 0
    assert(!loop.has_channel(timerfd.get()));
    assert(loop.channel_count() == 0);

    std::cout << "test_timerfd_event_loop PASS\n";
}

void test_periodic_timer_event_loop() {
    // 1. 创建 EventLoop 对象
    EventLoop loop;

    // 2. 创建非阻塞 timerfd
    UniqueFd timerfd = create_timerfd(true);

    // 3. 创建对应的 Channel
    Channel timer_channel(timerfd.get());

    // 4. 定义回调执行次数
    int callback_count = 0;

    // 5. 定义累计到期次数
    std::uint64_t total_expirations = 0;

    // 6. 记录开始时间
    auto start = std::chrono::steady_clock::now();

    // 7. 设置 timer_channel 读回调
    timer_channel.set_read_callback([&]() {
        //
        //    7.1 调用 read_timerfd()
        //
        //    7.2 callback_count++
        //
        //    7.3 累加 total_expirations
        //
        //    7.4 计算累计耗时
        //
        //    7.5 打印 callback_count
        //        expirations
        //        total_expirations
        //        elapsed
        //
        //    7.6 如果 callback_count >= 5
        //        调用 loop.quit()
        uint64_t expirations = read_timerfd(timerfd.get());
        callback_count++;
        total_expirations += expirations;
        auto end = std::chrono::steady_clock::now();
        auto elapsed =
            std::chrono::duration_cast<std::chrono::milliseconds>(end - start)
                .count();
        std::cout << "callback_count: " << callback_count
                  << " expirations: " << expirations
                  << " total_expirations: " << total_expirations
                  << " elapsed: " << elapsed << std::endl;
        if (callback_count >= 5) loop.quit();
    });

    // 8. 启用读监听
    timer_channel.enable_reading();

    // 9. 注册 Channel
    loop.add_channel(timer_channel);

    // 10. 设置周期定时器
    //     initial_ms = 500
    //     interval_ms = 500
    set_periodic_timer(timerfd.get(), 500, 500);

    // 11. 启动事件循环
    loop.loop();

    // 12. 打印事件循环已经退出
    std::cout << "event loop has quit\n";

    // 13. 断言 callback_count == 5
    assert(callback_count == 5);

    // 14. 断言 total_expirations >= 5
    assert(total_expirations >= 5);

    // 15. 取消定时器
    disarm_timer(timerfd.get());

    // 16. 移除 Channel
    loop.remove_channel(timer_channel);

    // 17. 断言 channel_count() == 0
    assert(loop.channel_count() == 0);

    std::cout << "test_periodic_timer_event_loop PASS\n";
}

void test_socket_and_timer_event_loop() {
    // 1. 创建 EventLoop
    EventLoop loop;

    // 2. 创建 socketpair
    int fds[2];

    // 3. 调用 socketpair()
    //    AF_UNIX
    //    SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC
    //    检查返回值
    if ((socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0,
                    fds)) == -1)
        throw std::system_error(errno, std::generic_category(), "socketpair");

    // 4. 使用 UniqueFd 管理两个 socket
    UniqueFd server_fd(fds[0]);
    UniqueFd client_fd(fds[1]);

    // 5. 创建非阻塞 timerfd
    UniqueFd timerfd = create_timerfd(true);

    // 6. 创建 socket_channel
    Channel socket_channel(server_fd.get());

    // 7. 创建 timer_channel
    Channel timer_channel(timerfd.get());

    // 8. 定义统计变量
    int timer_callback_count = 0;
    int socket_callback_count = 0;

    std::uint64_t total_expirations = 0;

    std::string received_data;

    // 9. 记录开始时间
    auto start = std::chrono::steady_clock::now();

    auto try_quit = [&]() {
        if (total_expirations >= 4 && received_data.size() >= 3) {
            loop.quit();
        }
    };
    auto elapsed_ms = [&]() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now() - start)
            .count();
    };

    socket_channel.set_read_callback([&]() {
        // 10.1 socket 回调次数加 1
        socket_callback_count++;

        char buf[1024];

        while (true) {
            // 10.2 调用 recv()
            ssize_t n = recv(server_fd.get(), buf, sizeof(buf), 0);

            // 10.3 n > 0
            //    将数据追加到 received_data
            //    打印收到的数据与时间
            //    continue
            if (n > 0) {
                received_data.append(buf, static_cast<std::size_t>(n));
                std::cout << "[socket]received: " << std::string(buf, n)
                          << " elapsed: " << elapsed_ms() << "ms" << std::endl;
                continue;
            } else if (n == 0) {
                throw std::runtime_error("peer close");
            }

            // 10.4 n == 0
            //    对端关闭
            //    本次实验不期望提前关闭
            //    抛出 runtime_error
            // 10.5 errno == EINTR
            //    continue
            if (errno == EINTR) continue;
            // 10.6 errno == EAGAIN 或 EWOULDBLOCK
            //    break
            else if (errno == EAGAIN || errno == EWOULDBLOCK)
                break;
            // 10.7 其他错误
            //    抛出 system_error
            throw std::system_error(errno, std::generic_category(), "recv");
        }

        // 10.8 检查退出条件
        try_quit();
    });

    socket_channel.enable_reading();
    socket_channel.enable_et();

    loop.add_channel(socket_channel);

    timer_channel.set_read_callback([&]() {
        // 1. 读取 timerfd
        uint64_t expirations = read_timerfd(timerfd.get());

        // 2. timer_callback_count++
        timer_callback_count++;

        // 3. 累加 total_expirations
        total_expirations += expirations;

        // 4. 打印当前时间、回调次数、到期次数
        std::cout << "[timer] timer_callback_count: " << timer_callback_count
                  << " expirations: " << expirations
                  << " elapsed: " << elapsed_ms() << "ms" << std::endl;

        // 5. 检查退出条件
        try_quit();
    });

    timer_channel.enable_reading();

    loop.add_channel(timer_channel);

    set_periodic_timer(timerfd.get(), 500, 500);

    std::thread client_thread([&]() {
        using namespace std::chrono_literals;

        // 1. 睡眠 300ms
        std::this_thread::sleep_for(300ms);

        // 2. 发送字符 A
        ssize_t n = send(client_fd.get(), "A", 1, MSG_NOSIGNAL);
        assert(n == 1);

        // 3. 睡眠 500ms
        std::this_thread::sleep_for(500ms);

        // 4. 发送字符 B
        n = send(client_fd.get(), "B", 1, MSG_NOSIGNAL);
        assert(n == 1);

        // 5. 睡眠 500ms
        std::this_thread::sleep_for(500ms);

        // 6. 发送字符 C
        n = send(client_fd.get(), "C", 1, MSG_NOSIGNAL);
        assert(n == 1);
    });

    // 1. 检查注册数量
    assert(loop.channel_count() == 2);

    // 2. 启动事件循环
    loop.loop();

    // 3. 回收客户端线程
    client_thread.join();

    // 4. 验证收到的数据
    assert(received_data == "ABC");

    // 5. 验证定时器到期次数
    assert(total_expirations >= 4);

    // 6. 验证 socket 回调至少执行过一次
    assert(socket_callback_count >= 1);

    // 7. 取消定时器
    disarm_timer(timerfd.get());

    // 8. 移除两个 Channel
    loop.remove_channel(timer_channel);
    loop.remove_channel(socket_channel);

    // 9. 检查 Channel 数量
    assert(loop.channel_count() == 0);

    assert(received_data == "ABC");

    assert(socket_callback_count >= 1);

    std::cout << "test_socket_and_timer_event_loop PASS\n";
}

int main() {
    // 基础定时器
    test_one_shot_timer();
    test_nonblocking_timer();

    // 周期定时器
    test_periodic_timer();
    test_accumulated_expirations();

    // 重置与取消
    test_reset_timer();
    test_disarm_timer();
    test_reset_pending_expirations();

    // epoll 集成
    test_timerfd_epoll();
    test_timerfd_trigger_mode(false);
    test_timerfd_trigger_mode(true);
    test_epoll_wait_timeout();

    // Reactor 集成
    test_timerfd_event_loop();
    test_periodic_timer_event_loop();
    test_socket_and_timer_event_loop();

    std::cout << "All timerfd tests PASS\n";

    return 0;
}