#include "event_loop.h"
#include "io_utils.h"
#include <assert.h>
#include <iostream>
#include <sys/socket.h>
#include <thread>

// 所属线程立即执行任务
void test_run_in_loop_same_thread() {
    EventLoop loop;

    int value = 0;

    loop.run_in_loop([&value]() { value = 100; });

    assert(value == 100);

    std::cout << "Pass run in loop same thread\n";
}

// 所属线程延迟执行任务
void test_queue_in_loop_same_thread() {
    EventLoop loop;
    int value = 0;

    loop.queue_in_loop([&value]() { value = 100; });

    // 此时任务尚未执行
    assert(value == 0);

    loop.loop_once(1000);

    // 此时任务已经执行
    assert(value == 100);

    std::cout << "Pass queue in loop same thread\n";
}

// 跨线程任务投递
void test_run_in_loop_cross_thread() {
    EventLoop loop;
    int value = 0;

    std::thread worker([&loop, &value]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        loop.run_in_loop([&loop, &value]() {
            assert(loop.is_in_loop_thread());
            value = 100;
            loop.quit();
        });
    });

    loop.loop();

    worker.join();

    assert(value == 100);

    std::cout << "Pass run in loop cross thread\n";
}

// 多个线程并发提交任务
void test_multiple_producers() {
    EventLoop loop;
    int counter = 0;

    std::thread worker1([&loop, &counter]() {
        for (int i = 0; i < 1000; i++) {
            loop.run_in_loop([&loop, &counter]() {
                counter++;
                if (counter == 4000)
                    loop.quit();
            });
        }
    });
    std::thread worker2([&loop, &counter]() {
        for (int i = 0; i < 1000; i++) {
            loop.run_in_loop([&loop, &counter]() {
                counter++;
                if (counter == 4000)
                    loop.quit();
            });
        }
    });
    std::thread worker3([&loop, &counter]() {
        for (int i = 0; i < 1000; i++) {
            loop.run_in_loop([&loop, &counter]() {
                counter++;
                if (counter == 4000)
                    loop.quit();
            });
        }
    });
    std::thread worker4([&loop, &counter]() {
        for (int i = 0; i < 1000; i++) {
            loop.run_in_loop([&loop, &counter]() {
                counter++;
                if (counter == 4000)
                    loop.quit();
            });
        }
    });

    loop.loop();

    worker1.join();
    worker2.join();
    worker3.join();
    worker4.join();

    assert(counter == 4000);

    std::cout << "Pass multiple producers\n";
}

// 任务中再次投递任务
void test_nested_queue() {
    EventLoop loop;

    std::vector<int> order;

    loop.queue_in_loop([&]() {
        order.push_back(1);

        loop.queue_in_loop([&]() {
            order.push_back(3);
            loop.quit();
        });

        order.push_back(2);
    });

    loop.loop();

    std::vector<int> expected{1, 2, 3};

    assert(order == expected);

    std::cout << "Pass nested queue\n";
}

// 跨线程注册 Channel
void test_cross_thread_add_channel() {
    // socketpair
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == -1) {
        throw std::system_error(errno, std::generic_category(), "socketpair");
    }
    UniqueFd receiver(fds[0]);
    UniqueFd sender(fds[1]);

    set_nonblocking(receiver.get());

    EventLoop loop;

    Channel channel(receiver.get());
    channel.enable_reading();
    channel.enable_et();
    std::string received;
    channel.set_read_callback([&receiver, &received, &loop]() {
        char buf[1024];
        while (true) {
            ssize_t n = recv(receiver.get(), buf, sizeof(buf), 0);
            if (n > 0) {
                received.append(buf, n);
                continue;
            } else if (n == -1) {
                if (errno == EINTR)
                    continue;
                else if (errno == EAGAIN) {
                    loop.quit();
                    break;
                }
                throw std::system_error(errno, std::generic_category(), "recv");
            } else
                throw std::system_error(errno, std::generic_category(), "recv");
        }
    });

    std::thread worker([&loop, &channel, &sender]() {
        // 在子线程中 add channel
        loop.queue_in_loop([&loop, &channel]() { loop.add_channel(channel); });

        send(sender.get(), "Hello", 5, 0);
    });

    loop.loop();

    worker.join();

    assert(received == "Hello");
    loop.remove_channel(channel);

    std::cout << "Pass cross thread add channel\n";
}
int main() {
    test_run_in_loop_same_thread();
    test_queue_in_loop_same_thread();
    test_run_in_loop_cross_thread();
    test_multiple_producers();
    test_nested_queue();
    test_cross_thread_add_channel();
}