#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <numeric>
#include <thread>
#include <vector>

#include "24_benchmark_common.h"

struct BenchmarkConfig {
    std::string ip = "127.0.0.1";
    uint16_t port = 8080;

    int thread_num = 1;
    int pipeline_depth = 64;

    int total_requests = 1000000;
    int warmup_requests = 10000;

    bool measure_latency = false;
};

struct WorkerResult {
    uint64_t completed = 0;

    std::exception_ptr error;

    std::chrono::steady_clock::time_point finish_time{};

    std::vector<double> batch_latencies_us;
};

struct StartGate {
    std::mutex mutex;
    std::condition_variable cv;

    int ready_count = 0;

    bool started = false;
    bool cancelled = false;
};

class SocketGuard {
public:
    explicit SocketGuard(int fd) : fd_(fd) {}

    ~SocketGuard() {
        if (fd_ >= 0) {
            close(fd_);
        }
    }

    SocketGuard(const SocketGuard&) = delete;
    SocketGuard& operator=(const SocketGuard&) = delete;

    int get() const noexcept { return fd_; }

private:
    int fd_;
};

uint64_t run_requests(int fd, std::string& input_buffer,
                      std::string_view batch_request, int pipeline_depth,
                      int request_num,
                      std::vector<double>* latencies = nullptr) {
    int completed = 0;
    while (completed < request_num) {
        int batch_size = std::min(pipeline_depth, request_num - completed);

        std::chrono::steady_clock::time_point batch_start;

        if (latencies != nullptr) {
            batch_start = std::chrono::steady_clock::now();
        }

        send_all(fd, batch_request.substr(0, batch_size * 5));

        for (int i = 0; i < batch_size; i++) {
            std::string response = recv_line(fd, input_buffer);

            if (response != "PONG") {
                throw std::runtime_error("Invalid response");
            }

            completed++;
        }

        if (latencies != nullptr) {
            auto batch_end = std::chrono::steady_clock::now();
            double us = std::chrono::duration<double, std::micro>(batch_end -
                                                                  batch_start)
                            .count();
            latencies->push_back(us);
        }
    }
    return completed;
}

void benchmark_worker(const BenchmarkConfig& config, int request_num,
                      WorkerResult& result, StartGate& gate) {
    // 1. 建立连接，使用 RAII
    SocketGuard socket(connect_server(config.ip, config.port));

    int fd = socket.get();

    // 2. 构造请求缓冲区
    std::string input_buffer;
    std::string batch_request;

    batch_request.reserve(static_cast<size_t>(config.pipeline_depth) * 5);

    for (int i = 0; i < config.pipeline_depth; ++i) {
        batch_request += "PING\n";
    }

    // 3. 预热
    run_requests(fd, input_buffer, batch_request, config.pipeline_depth,
                 config.warmup_requests);

    if (config.measure_latency) {
        size_t batch_count = (request_num - 1) / config.pipeline_depth + 1;

        result.batch_latencies_us.reserve(batch_count);
    }

    // 4. 通知主线程当前 Worker 已经就绪
    {
        std::unique_lock<std::mutex> lock(gate.mutex);

        ++gate.ready_count;

        gate.cv.notify_all();

        // 等待 gate.started 或 gate.cancelled
        gate.cv.wait(lock,
                     [&gate]() { return gate.started || gate.cancelled; });

        if (gate.cancelled) {
            return;
        }
    }

    // 5. 正式压测
    result.batch_latencies_us.reserve(
        (request_num - 1) / config.pipeline_depth + 1);
    result.completed = run_requests(
        fd, input_buffer, batch_request, config.pipeline_depth, request_num,
        config.measure_latency ? &result.batch_latencies_us : nullptr);

    // 6. 记录完成时间
    result.finish_time = std::chrono::steady_clock::now();

    // SocketGuard 自动释放 Socket
}

double percentile(const std::vector<double>& sorted, double p) {
    if (sorted.empty() || p <= 0 || p > 1) {
        throw std::invalid_argument("Invalid percentile");
    }

    size_t rank = static_cast<size_t>(std::ceil(p * sorted.size()));

    return sorted[rank - 1];
}

void print_latency_stats(const std::vector<WorkerResult>& results) {
    std::vector<double> latencies;

    size_t total_samples = 0;

    // 1. 计算样本总数
    for (const auto& result : results) {
        total_samples += result.batch_latencies_us.size();
    }

    latencies.reserve(total_samples);

    // 2. 合并所有 Worker 的延迟样本
    for (const auto& result : results) {
        latencies.insert(latencies.end(), result.batch_latencies_us.begin(),
                         result.batch_latencies_us.end());
    }

    if (latencies.empty()) {
        throw std::runtime_error("No latency samples");
    }

    // 3. 排序
    std::sort(latencies.begin(), latencies.end());

    // 4. 计算平均值
    double mean = std::accumulate(latencies.begin(), latencies.end(), 0.0) /
                  latencies.size();

    // 5. 输出统计结果
    std::cout << "Latency samples: " << latencies.size() << '\n';

    std::cout << "Batch Mean: " << mean << " us\n";

    std::cout << "Batch P50: " << percentile(latencies, 0.50) << " us\n";

    std::cout << "Batch P95: " << percentile(latencies, 0.95) << " us\n";

    std::cout << "Batch P99: " << percentile(latencies, 0.99) << " us\n";

    std::cout << "Batch Max: " << latencies.back() << " us\n";
}

// ./build/24_benchmark_client <pipeline_depth> <thread_num> <total_requests>
// [measure_latency]
int main(int argc, char* argv[]) {
    BenchmarkConfig config;
    if (argc != 4 && argc != 5) {
        std::cerr << "Usage: " << argv[0] << " <pipeline_depth>"
                  << " <thread_num>"
                  << " <total_requests>"
                  << " [measure_latency: 0 or 1]\n";
        return 1;
    }

    config.pipeline_depth = std::stoi(argv[1]);
    config.thread_num = std::stoi(argv[2]);
    config.total_requests = std::stoi(argv[3]);

    if (argc == 5) {
        int mode = std::stoi(argv[4]);

        if (mode != 0 && mode != 1) {
            throw std::invalid_argument("measure_latency must be 0 or 1");
        }

        config.measure_latency = (mode == 1);
    }

    StartGate gate;

    std::vector<std::thread> workers;
    workers.reserve(config.thread_num);

    std::vector<WorkerResult> results(config.thread_num);

    int base = config.total_requests / config.thread_num;
    int remainder = config.total_requests % config.thread_num;

    for (int i = 0; i < config.thread_num; ++i) {
        int request_num = base + (i < remainder ? 1 : 0);

        workers.emplace_back([&, i, request_num]() {
            try {
                benchmark_worker(config, request_num, results[i], gate);
            } catch (...) {
                results[i].error = std::current_exception();

                {
                    std::lock_guard<std::mutex> lock(gate.mutex);

                    gate.cancelled = true;
                }

                gate.cv.notify_all();
            }
        });
    }

    std::chrono::steady_clock::time_point start;

    {
        std::unique_lock<std::mutex> lock(gate.mutex);

        // 等待所有 Worker 就绪，或者取消
        gate.cv.wait(lock, [&]() {
            return gate.ready_count == config.thread_num || gate.cancelled;
        });

        if (!gate.cancelled) {
            start = std::chrono::steady_clock::now();

            gate.started = true;
        }
    }

    gate.cv.notify_all();

    // 1. 等待所有 Worker 完成
    for (auto& worker : workers) {
        worker.join();
    }

    // 2. 检查异常
    for (const auto& result : results) {
        if (result.error) {
            std::rethrow_exception(result.error);
        }
    }

    // 3. 汇总完成数量与最晚结束时间
    uint64_t total_completed = 0;

    auto end = start;

    for (const auto& result : results) {
        total_completed += result.completed;
        end = std::max(end, result.finish_time);
    }

    if (total_completed != static_cast<uint64_t>(config.total_requests)) {
        throw std::runtime_error("Incomplete benchmark requests");
    }

    // 4. 计算吞吐量
    double seconds = std::chrono::duration<double>(end - start).count();

    if (seconds <= 0) {
        throw std::runtime_error("Invalid elapsed time");
    }

    double qps = total_completed / seconds;

    double amortized_us = seconds * 1e6 / total_completed;

    // 5. 输出基础统计信息
    std::cout << "Threads: " << config.thread_num << '\n';

    std::cout << "Pipeline: " << config.pipeline_depth << '\n';

    std::cout << "Mode: " << (config.measure_latency ? "Latency" : "Throughput")
              << '\n';

    std::cout << "Requests: " << total_completed << '\n';

    std::cout << "Elapsed: " << seconds << " s\n";

    std::cout << "QPS: " << qps << '\n';

    std::cout << "Time per request (amortized): " << amortized_us << " us\n";

    // 6. 输出延迟统计
    if (config.measure_latency) {
        print_latency_stats(results);
    }
}