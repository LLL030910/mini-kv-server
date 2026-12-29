#include <cassert>
#include <chrono>
#include <cstdint>
#include <functional>
#include <iostream>
#include <queue>
#include <vector>

using namespace std::chrono_literals;

using Clock = std::chrono::steady_clock;

using TimePoint = Clock::time_point;

using TimerCallback = std::function<void()>;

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
using TimerHeap = std::priority_queue<Timer, std::vector<Timer>, TimerCompare>;

std::vector<Timer> extract_expired(TimerHeap& heap, TimePoint now) {
    // 1. 创建局部 vector<Timer> expired
    std::vector<Timer> expired;

    // 2. 循环判断 heap 是否为空
    while (!heap.empty()) {
        // 2.1 如果堆顶任务的 deadline > now
        //     退出循环
        if (heap.top().deadline > now) break;

        // 2.2 将堆顶 Timer 对象拷贝到 expired
        expired.push_back(heap.top());

        // 2.3 删除堆顶任务
        heap.pop();
    }

    // 3. 返回 expired
    return expired;
}

// 整数最小堆
void test_min_heap() {
    // 1. 定义一个存储 int 的最小堆
    std::priority_queue<int, std::vector<int>, std::greater<int>> heap;

    // 2. 按顺序插入
    //    3000
    //    1000
    //    5000
    //    2000
    //    4000
    heap.push(3000);
    heap.push(1000);
    heap.push(5000);
    heap.push(2000);
    heap.push(4000);

    // 3. 断言堆中存在 5 个元素
    assert(heap.size() == 5);

    // 4. 断言堆顶元素为 1000
    assert(heap.top() == 1000);

    std::vector<int> result;

    // 5. 循环判断堆是否为空
    while (!heap.empty()) {
        // 5.1 获取堆顶元素
        auto& element = heap.top();

        // 5.2 将堆顶元素保存到 result
        result.push_back(element);

        // 5.3 打印堆顶元素
        std::cout << element << " ";

        // 5.4 删除堆顶元素
        heap.pop();
    }

    // 6. 定义预期结果
    std::vector<int> expected = {1000, 2000, 3000, 4000, 5000};

    // 7. 断言 result 与 expected 相等
    assert(result == expected);

    // 8. 断言堆为空
    assert(heap.empty());

    std::cout << "test_min_heap PASS\n";
}

void test_timer_heap() {
    // 1. 创建 TimerHeap
    TimerHeap heap;

    // 2. 获取统一的起始时间 start
    auto start = Clock::now();

    // 3. 定义 result，记录回调执行顺序
    std::vector<std::uint64_t> result;

    // 4. 添加第一个定时任务
    heap.push(Timer{start + 3000ms, 1, [&result]() { result.push_back(1); }});

    // 5. 添加剩余四个任务，严格按照以下顺序
    //
    //    id = 4，deadline = start + 1000ms
    //    id = 5，deadline = start + 5000ms
    //    id = 3，deadline = start + 2000ms
    //    id = 2，deadline = start + 1000ms
    //
    //    每个回调都将自己的 id 添加到 result
    heap.push(Timer{start + 1000ms, 4, [&result]() { result.push_back(4); }});
    heap.push(Timer{start + 5000ms, 5, [&result]() { result.push_back(5); }});
    heap.push(Timer{start + 2000ms, 3, [&result]() { result.push_back(3); }});
    heap.push(Timer{start + 1000ms, 2, [&result]() { result.push_back(2); }});

    // 6. 断言 heap.size() == 5
    assert(heap.size() == 5);

    // 7. 断言堆顶元素的 id == 2
    assert(heap.top().id == 2);

    // 8. 断言堆顶元素的 deadline == start + 1000ms
    assert(heap.top().deadline == start + 1000ms);

    // 9. 循环直到堆为空
    while (!heap.empty()) {
        // 9.1 拷贝堆顶 Timer 对象
        Timer timer = heap.top();

        // 9.2 删除堆顶元素
        heap.pop();

        // 9.3 打印任务 id 和相对于 start 的截止时间
        std::cout << "id: " << timer.id << " deadline: "
                  << std::chrono::duration_cast<std::chrono::milliseconds>(
                         timer.deadline - start)
                         .count()
                  << "ms" << std::endl;

        // 9.4 调用 timer.callback()
        timer.callback();
    }

    // 10. 定义预期执行顺序
    std::vector<std::uint64_t> expected = {2, 4, 3, 1, 5};

    // 11. 断言 result == expected
    assert(result == expected);

    // 12. 断言堆为空
    assert(heap.empty());

    std::cout << "test_timer_heap PASS\n";
}

void test_extract_expired() {
    TimerHeap heap;

    auto start = Clock::now();

    std::vector<std::uint64_t> result;

    heap.push(Timer{start + 3000ms, 1, [&result]() { result.push_back(1); }});

    heap.push(Timer{start + 1000ms, 4, [&result]() { result.push_back(4); }});

    heap.push(Timer{start + 5000ms, 5, [&result]() { result.push_back(5); }});

    heap.push(Timer{start + 2000ms, 3, [&result]() { result.push_back(3); }});

    heap.push(Timer{start + 1000ms, 2, [&result]() { result.push_back(2); }});

    // 以下测试在同一个 heap 上连续进行
    {
        auto expired = extract_expired(heap, start + 999ms);

        // 1. 断言 expired 为空
        assert(expired.empty());

        // 2. 断言 heap.size() == 5
        assert(heap.size() == 5);

        // 3. 断言堆顶 id == 2
        assert(heap.top().id == 2);

        // 4. 断言 result 为空
        assert(result.empty());

        std::cout << "[999ms] PASS\n";
    }

    {
        auto expired = extract_expired(heap, start + 1000ms);

        // 1. 断言 expired.size() == 2
        assert(expired.size() == 2);

        // 2. 断言 expired[0].id == 2
        assert(expired[0].id == 2);

        // 3. 断言 expired[1].id == 4
        assert(expired[1].id == 4);

        // 4. 断言 heap.size() == 3
        assert(heap.size() == 3);

        // 5. 断言新的堆顶 id == 3
        assert(heap.top().id == 3);

        // 6. 断言 result 仍然为空
        //    证明 extract_expired 没有执行回调
        assert(result.empty());

        // 7. 遍历 expired，执行所有回调
        for (auto& timer : expired) {
            timer.callback();
        }

        // 8. 断言 result 中的元素为 {2, 4}
        assert((result == std::vector<std::uint64_t>{2, 4}));

        std::cout << "[1000ms] PASS\n";
    }

    {
        auto expired = extract_expired(heap, start + 3500ms);

        // 1. 检查 expired 的数量
        assert(expired.size() == 2);

        // 2. 检查 expired 中任务的 id 及顺序
        assert(expired[0].id == 3);
        assert(expired[1].id == 1);

        // 3. 检查 heap 的剩余数量
        assert(heap.size() == 1);

        // 4. 检查新的堆顶任务
        assert(heap.top().id == 5);

        // 5. 检查执行回调前的 result
        assert((result == std::vector<std::uint64_t>{2, 4}));

        // 6. 执行所有到期任务的回调
        for (auto& timer : expired) {
            timer.callback();
        }

        // 7. 检查执行回调后的 result
        assert((result == std::vector<std::uint64_t>{2, 4, 3, 1}));

        std::cout << "[3500ms] PASS\n";
    }

    {
        auto expired = extract_expired(heap, start + 3500ms);

        // 1. 检查 expired 是否为空
        assert(expired.empty());

        // 2. 检查 heap 的数量是否发生变化
        assert(heap.size() == 1);

        // 3. 检查 result 是否发生变化
        assert((result == std::vector<std::uint64_t>{2, 4, 3, 1}));

        std::cout << "[3500ms repeated] PASS\n";
    }

    {
        auto expired = extract_expired(heap, start + 5000ms);

        // 1. 检查 expired 数量和任务 id
        assert(expired.size() == 1);
        assert(expired[0].id == 5);

        // 2. 断言 heap 为空
        assert(heap.empty());

        // 3. 执行到期任务的回调
        for (auto& timer : expired) {
            timer.callback();
        }

        // 4. 验证最终执行顺序
        std::vector<std::uint64_t> expected = {2, 4, 3, 1, 5};

        assert(result == expected);

        std::cout << "[5000ms] PASS\n";
    }

    {
        auto expired = extract_expired(heap, start + 10000ms);

        // 1. 断言 expired 为空
        assert(expired.empty());

        // 2. 断言 heap 为空
        assert(heap.empty());

        // 3. 断言 result.size() == 5
        assert(result.size() == 5);

        std::cout << "[empty heap] PASS\n";
    }

    std::cout << "test_extract_expired PASS\n";
}

int main() {
    // test_min_heap();
    // test_timer_heap();
    test_extract_expired();

    return 0;
}