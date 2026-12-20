#include <algorithm>
#include <cassert>
#include <charconv>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <random>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "24_benchmark_common.h"
#include "unique_fd.h"

// Request request1{"SET k1 v1\n", "OK"};
// Request request2{"GET k1\n", "v1"};
struct Request {
    std::string command;
    std::string expected_response;
};

struct BenchmarkConfig {
    std::string ip = "127.0.0.1";
    std::uint16_t port = 8080;

    std::size_t thread_num = 8;        // 客户端线程数量
    std::size_t pipeline_depth = 256;  // pipeline深度

    std::size_t total_requests =
        10000000;                         // 所有客户端线程正式执行的请求总数量
    std::size_t warmup_requests = 10000;  // 预请求总数

    std::size_t key_count = 100000;  // 服务器预填充的不同 Key 数量
    std::size_t value_size = 32;     // value 字节数

    std::size_t request_pool_size =
        100000;  // 客户端提前生成的请求数量(重复使用这些请求累积完成
                 // total_requests)

    int read_percent = 95;  // GET 请求占比

    bool measure_latency = false;
};

struct PreparedPool {
    std::string data;  // 持有全部拼接完成的命令

    std::vector<std::size_t>
        offsets;  // 记录每条命令的起始位置，最后一个元素记录全部数据的结束位置
};

struct StartGate {
    std::mutex mutex;
    std::condition_variable cv;

    std::size_t ready_count = 0;

    bool started = false;
    bool cancelled = false;
};

struct WorkerResult {
    std::size_t completed = 0;

    std::exception_ptr error;

    std::chrono::steady_clock::time_point finish_time{};

    // 新增批次延迟样本
    std::vector<double> batch_latencies_us;
};

/**
 * @brief                  根据请求集合生成 count 条请求
 *
 * @param requests         已经生成的请求集合
 * @param begin            当前批次从第几个请求开始
 * @param pipeline_depth   每批最多发送多少条请求
 * @param batch_request    拼接后的待发送数据
 * @return std::size_t     本批实际包含的请求数量
 */
std::size_t build_batch(const std::vector<Request>& requests, std::size_t begin,
                        std::size_t pipeline_depth,
                        std::string& batch_request) {
    // 检查 pipeline_depth 是否合法
    if (pipeline_depth == 0) {
        throw std::invalid_argument("pipeline depth must > 0");
    }

    // 清空之前的 batch_request
    batch_request.clear();

    // 判断是否还有剩余请求
    if (begin >= requests.size()) {
        return 0;
    }

    // 计算本批次实际需要发送的请求数量
    std::size_t count = std::min(requests.size() - begin, pipeline_depth);

    // 将对应的 command 依次追加到 batch_request
    for (std::size_t i = 0; i < count; ++i) {
        batch_request.append(requests[begin + i].command);
    }

    // 返回本批次实际请求数量
    return count;
}

// 根据传入 id 生成唯一的 key (99 --> key99)
std::string make_key(std::size_t id) {
    // 使用 std::to_string()
    return "key" + std::to_string(id);
}

// 生成value（id: 4, value_size: 7) --> v4xxxxx
std::string make_value(std::size_t id, std::size_t value_size) {
    // 构造初始字符串 "v" + id
    std::string value = "v" + std::to_string(id);

    // 如果初始字符串长度超过 value_size 抛出 std::invalid_argument
    if (value.length() > value_size) {
        throw std::invalid_argument("value_size is too small");
    }

    // 使用 resize() 填充字符 'x'
    value.resize(value_size, 'x');

    // 返回字符串
    return value;
}

// 生成 SET 请求
Request make_set_request(std::size_t id, std::size_t value_size) {
    // 生成 key
    auto key = make_key(id);

    // 生成 value
    auto value = make_value(id, value_size);

    // 拼接完整的 SET 命令
    std::string request = "SET " + key + " " + value + "\n";

    // 返回 Request
    return Request{std::move(request), "OK"};
}

// 生成 GET 请求
Request make_get_request(std::size_t id, std::size_t value_size) {
    // 1. 生成 key
    auto key = make_key(id);

    // 2. 生成预期 value
    auto value = make_value(id, value_size);

    // 3. 拼接完整的 GET 命令
    std::string request = "GET " + key + "\n";

    // 4. 返回 Request
    return Request{std::move(request), std::move(value)};
}

PreparedPool prepare_pool(const std::vector<Request>& requests) {
    // 1. 创建 PreparedPool 对象
    PreparedPool pool;

    // 2. 为 offsets 提前 reserve 空间
    pool.offsets.reserve(requests.size() + 1);

    // 3. 计算所有 command 的总字节数
    size_t command_size = 0;
    for (const auto& req : requests) {
        command_size += req.command.size();
    }

    // 4. 为 data 提前 reserve 空间
    pool.data.reserve(command_size);

    // 5. 向 offsets 插入初始位置 0
    pool.offsets.push_back(0);

    // 6. 遍历所有请求
    //    将 command 追加到 data
    //    将当前 data.size() 追加到 offsets
    for (const auto& req : requests) {
        pool.data.append(req.command);
        pool.offsets.push_back(pool.data.size());
    }

    // 7. 返回 PreparedPool
    return pool;
}

std::string_view get_batch_view(const PreparedPool& pool, std::size_t begin,
                                std::size_t count) {
    // 1. 检查 offsets 是否为空
    if (pool.offsets.empty()) {
        throw std::runtime_error("pool offset is empty");
    }

    // 2. 计算请求总数量
    size_t total = pool.offsets.size() - 1;

    // 3. 检查 begin 和 count 是否越界
    if (begin > total || count > total - begin) {
        throw std::out_of_range("invalid batch range");
    }

    // 4. 利用 offsets 计算起始位置
    auto start = pool.offsets[begin];

    // 5. 利用 offsets 计算结束位置
    auto end = pool.offsets[begin + count];

    // 6. 通过 data.data() 和长度构造 string_view
    // 7. 返回视图
    return std::string_view(pool.data.data() + start, end - start);
}

void test1() {
    std::vector<Request> requests = {{"SET k1 v1\n", "OK"},
                                     {"GET k1\n", "v1"},
                                     {"SET k100 v100\n", "OK"},
                                     {"GET k100\n", "v100"},
                                     {"GET k1\n", "v1"}};

    std::string batch_request;

    // test1. 正常批次
    auto count = build_batch(requests, 0, 4, batch_request);

    assert(count == 4);
    assert(batch_request.size() == 40);
    assert(batch_request == "SET k1 v1\nGET k1\nSET k100 v100\nGET k100\n");

    // 剩余批次
    count = build_batch(requests, 4, 4, batch_request);

    assert(count == 1);
    assert(batch_request.size() == 7);
    assert(batch_request == "GET k1\n");

    // 已全部完成
    count = build_batch(requests, 5, 4, batch_request);
    assert(count == 0);
    assert(batch_request.empty());

    std::cout << "test 1 PASS\n";
}

// 中间批次
void test2() {
    std::vector<Request> requests = {{"SET k1 v1\n", "OK"},
                                     {"GET k1\n", "v1"},
                                     {"SET k100 v100\n", "OK"},
                                     {"GET k100\n", "v100"},
                                     {"GET k1\n", "v1"}};

    std::string batch_request;

    auto count = build_batch(requests, 1, 2, batch_request);

    assert(count == 2);
    assert(batch_request.size() == 21);
    assert(batch_request == "GET k1\nSET k100 v100\n");

    std::cout << "test 2 PASS\n";
}

// 全部请求
void test3() {
    std::vector<Request> requests = {{"SET k1 v1\n", "OK"},
                                     {"GET k1\n", "v1"},
                                     {"SET k100 v100\n", "OK"},
                                     {"GET k100\n", "v100"},
                                     {"GET k1\n", "v1"}};

    std::string batch_request;

    auto count = build_batch(requests, 0, 8, batch_request);

    assert(count == 5);
    assert(batch_request.size() == 47);
    assert(batch_request ==
           "SET k1 v1\nGET k1\nSET k100 v100\nGET k100\nGET k1\n");

    std::cout << "test 3 PASS\n";
}

// 非法深度
void test4() {
    std::vector<Request> requests = {{"SET k1 v1\n", "OK"},
                                     {"GET k1\n", "v1"},
                                     {"SET k100 v100\n", "OK"},
                                     {"GET k100\n", "v100"},
                                     {"GET k1\n", "v1"}};

    std::string batch_request;

    bool caught = false;

    try {
        auto count = build_batch(requests, 0, 0, batch_request);
    } catch (const std::invalid_argument&) {
        caught = true;
    }

    assert(caught);

    std::cout << "test 4 PASS\n";
}

void test_make_key() {
    auto key = make_key(42);

    assert(key == "key42");

    std::cout << "test make key PASS\n";
}

void test_make_value() {
    auto value = make_value(42, 7);

    assert(value == "v42xxxx");

    std::cout << "test make value PASS\n";
}

void test_value_size() {
    auto value1 = make_value(0, 8);

    assert(value1 == "v0xxxxxx");

    auto value2 = make_value(0, 1024);

    std::string test2(1024, 'x');
    test2[0] = 'v';
    test2[1] = '0';
    assert(value2 == test2);

    // 恰好不需要填充
    assert(make_value(42, 3) == "v42");

    // 不同编号产生不同 Value
    assert(make_value(42, 8) != make_value(43, 8));

    for (std::size_t size : {8, 32, 128, 512, 1024}) {
        auto value = make_value(42, size);

        assert(value.size() == size);
    }

    std::cout << "test value size PASS\n";
}

void test_value_consistency() {
    auto value1 = make_value(0, 8);

    assert(value1 == "v0xxxxxx");

    auto value2 = make_value(0, 8);

    assert(value1 == "v0xxxxxx");
    assert(value1 == value2);

    std::cout << "test value consistency Pass \n";
}

void test_invalid_value_size() {
    bool caught = false;

    try {
        auto value1 = make_value(9999, 3);
    } catch (const std::invalid_argument&) {
        caught = true;
    }
    assert(caught);

    std::cout << "test invalid value size PASS\n";
}

void test_make_set_request() {
    auto req = make_set_request(42, 8);

    assert(req.command == "SET key42 v42xxxxx\n");
    assert(req.expected_response == "OK");

    std::cout << "test make set request PASS\n";
}

void test_make_get_request() {
    auto req = make_get_request(42, 8);

    assert(req.command == "GET key42\n");
    assert(req.expected_response == "v42xxxxx");

    std::cout << "test make get request PASS\n";
}

std::size_t parse_size(std::string_view input) {
    if (input.empty()) {
        throw std::invalid_argument("Empty number");
    }

    std::size_t res{};

    const char* end = input.data() + input.size();

    auto [ptr, ec] = std::from_chars(input.data(), end, res);

    if (ec != std::errc{} || ptr != end) {
        throw std::invalid_argument("Invalid number: " + std::string(input));
    }

    return res;
}
/**
 * @brief 预填充服务器kv_store
 *
 * @param fd             套接字
 * @param key_count      key的数量
 * @param value_size     控制生成 value 的 value_size
 * @param pipeline_depth piepeline
 */
void prefill_server(int fd, std::size_t key_count, std::size_t value_size,
                    std::size_t pipeline_depth) {
    // 1. 检查 pipeline_depth 是否合法
    if (pipeline_depth == 0) {
        throw std::invalid_argument("pipeline depth must > 0");
    }

    // 2. 定义当前已经完成的请求数量
    std::size_t completed = 0;

    // 3. 定义本批次请求集合
    std::vector<Request> requests;

    // 4. 提前 reserve 空间
    requests.reserve(std::min(key_count, pipeline_depth));

    // 5. 定义发送缓冲区和接收缓冲区
    std::string batch_request;
    std::string input_buffer;

    while (completed < key_count) {
        // 6. 清空上一批 requests
        requests.clear();

        // 7. 计算本批次实际请求数量
        std::size_t requests_count =
            std::min(pipeline_depth, key_count - completed);

        // 8. 循环调用 make_set_request()
        for (std::size_t i = 0; i < requests_count; i++) {
            requests.push_back(make_set_request(completed + i, value_size));
        }

        // 9. 拼接当前批次的请求
        std::size_t n = build_batch(requests, 0, pipeline_depth, batch_request);

        // 10. 发送完整批次
        send_all(fd, batch_request);

        // 11. 逐条读取并校验响应
        for (std::size_t i = 0; i < n; ++i) {
            std::string response = recv_line(fd, input_buffer);

            if (response != requests[i].expected_response) {
                throw std::runtime_error("Unexpected response: " + response);
            }
        }

        // 12. 更新已经完成的请求数量
        completed += n;
    }
}

void test_prefill_server() {
    constexpr std::size_t kKeyCount = 100000;
    constexpr std::size_t kValueSize = 32;
    constexpr std::size_t kPipelineDepth = 256;

    UniqueFd socket(connect_server("127.0.0.1", 8080));

    int fd = socket.get();

    // 1. 预填100000个Key
    prefill_server(fd, kKeyCount, kValueSize, kPipelineDepth);

    // 2. 定义接收缓冲区
    std::string input_buffer;

    std::vector<Request> requests;

    std::string batch_request;

    // 3. 循环生成10条GET请求
    for (std::size_t i = 0; i < kKeyCount; i++) {
        requests.push_back(make_get_request(i, kValueSize));
    }

    std::size_t completed = 0;
    std::size_t pipeline_depth = kPipelineDepth;

    while (completed < requests.size()) {
        // 1. 构造当前批次
        std::size_t n =
            build_batch(requests, completed, pipeline_depth, batch_request);

        // 2. 发送当前批次
        send_all(fd, batch_request);

        // 3. 接收当前批次的全部响应
        for (std::size_t i = 0; i < n; ++i) {
            std::string response = recv_line(fd, input_buffer);

            if (response != requests[completed + i].expected_response) {
                throw std::runtime_error("Unexpected response: " + response);
            }
        }

        // 4. 更新已完成数量
        completed += n;
    }

    std::cout << "test prefill server PASS\n";
}

std::vector<Request> build_request_pool(const BenchmarkConfig& config,
                                        std::uint32_t seed) {
    // 1. 检查 key_count 是否为0
    if (config.key_count == 0) {
        throw std::invalid_argument("key count is zero");
    }

    // 2. 检查 request_pool_size 是否为0
    if (config.request_pool_size == 0) {
        throw std::invalid_argument("request pool size is zero");
    }

    // 3. 检查 read_percent 是否在 [0, 100]
    if (config.read_percent < 0 || config.read_percent > 100) {
        throw std::invalid_argument("read_percent must be in [0, 100]");
    }

    // 4. 创建随机数生成引擎
    std::mt19937 rng(seed);

    // 5. 创建 Key 编号的均匀分布
    std::uniform_int_distribution<std::size_t> key_dist(0,
                                                        config.key_count - 1);

    // 6. 创建 requests 容器并 reserve
    std::vector<Request> requests;
    requests.reserve(config.request_pool_size);

    // 7. 计算 GET 请求数量和 SET 请求数量
    std::size_t get_count =
        config.request_pool_size * config.read_percent / 100;
    std::size_t set_count = config.request_pool_size - get_count;

    // 8. 循环生成 GET 请求
    //    随机生成 id
    //    调用 make_get_request()
    for (std::size_t i = 0; i < get_count; i++) {
        std::size_t id = key_dist(rng);
        requests.push_back(make_get_request(id, config.value_size));
    }

    // 9. 循环生成 SET 请求
    //    随机生成 id
    //    调用 make_set_request()
    for (std::size_t i = 0; i < set_count; i++) {
        std::size_t id = key_dist(rng);
        requests.push_back(make_set_request(id, config.value_size));
    }

    // 10. 使用 std::shuffle 打乱请求顺序
    std::shuffle(requests.begin(), requests.end(), rng);

    // 11. 返回 requests
    return requests;
}

// 测试 build_request_pool 读写比例
void test_request_pool_ratio(int percent) {
    BenchmarkConfig config;

    config.key_count = 100000;
    config.request_pool_size = 10000;
    config.read_percent = percent;
    config.value_size = 32;

    auto requests = build_request_pool(config, 42);

    assert(requests.size() == 10000);

    std::size_t get_count = 0;
    std::size_t set_count = 0;

    // 自己完成请求类型统计
    for (const auto& req : requests) {
        if (req.command.compare(0, 4, "GET ") == 0) {
            ++get_count;
        } else if (req.command.compare(0, 4, "SET ") == 0) {
            ++set_count;
        } else {
            throw std::runtime_error("Unknown command");
        }
    }

    assert(get_count == config.request_pool_size * percent / 100);
    assert(set_count == config.request_pool_size - get_count);

    std::cout << "test request pool ratio PASS\n";
}

void test_seed() {
    BenchmarkConfig config;

    config.key_count = 100000;
    config.request_pool_size = 10000;
    config.read_percent = 95;
    config.value_size = 32;

    auto pool1 = build_request_pool(config, 42);
    auto pool2 = build_request_pool(config, 42);

    for (std::size_t i = 0; i < pool1.size(); ++i) {
        assert(pool1[i].command == pool2[i].command);
        assert(pool1[i].expected_response == pool2[i].expected_response);
    }

    std::cout << "test seed PASS\n";
}

void test_invalid_argument() {
    BenchmarkConfig config;

    config.key_count = 0;
    config.request_pool_size = 10000;
    config.read_percent = 95;
    config.value_size = 32;

    bool caught = false;

    try {
        auto pool1 = build_request_pool(config, 42);
    } catch (const std::invalid_argument&) {
        caught = true;
    }
    assert(caught);

    caught = false;
    config.key_count = 100000;
    config.request_pool_size = 0;
    try {
        auto pool1 = build_request_pool(config, 42);
    } catch (const std::invalid_argument&) {
        caught = true;
    }
    assert(caught);

    caught = false;
    config.request_pool_size = 10000;
    config.read_percent = -1;
    try {
        auto pool1 = build_request_pool(config, 42);
    } catch (const std::invalid_argument&) {
        caught = true;
    }
    assert(caught);

    caught = false;
    config.read_percent = 101;
    try {
        auto pool1 = build_request_pool(config, 42);
    } catch (const std::invalid_argument&) {
        caught = true;
    }
    assert(caught);

    std::cout << "test invalid argument PASS\n";
}

void test_offset() {
    std::vector<Request> requests = {{"SET k1 v1\n", "OK"},
                                     {"GET k1\n", "v1"},
                                     {"SET k100 v100\n", "OK"},
                                     {"GET k100\n", "v100"},
                                     {"GET k1\n", "v1"}};

    auto pool = prepare_pool(requests);

    std::vector<std::size_t> expected = {0, 10, 17, 31, 40, 47};

    assert(pool.offsets == expected);
    assert(pool.data.size() == 47);

    auto view = get_batch_view(pool, 0, 4);
    assert(view.size() == 40);

    view = get_batch_view(pool, 4, 1);
    assert(view.size() == 7);

    view = get_batch_view(pool, 1, 2);
    assert(view.data() == pool.data.data() + 10);
    assert(view == "GET k1\nSET k100 v100\n");
    assert(view.size() == 21);

    view = get_batch_view(pool, 0, 5);
    assert(view.size() == 47);

    view = get_batch_view(pool, 5, 0);
    assert(view.size() == 0);

    bool caught = false;
    try {
        view = get_batch_view(pool, 4, 2);
    } catch (const std::out_of_range&) {
        caught = true;
    }
    assert(caught);

    caught = false;
    try {
        view = get_batch_view(pool, 6, 1);
    } catch (const std::out_of_range&) {
        caught = true;
    }
    assert(caught);

    auto empty_pool = prepare_pool({});

    assert(empty_pool.data.empty());
    assert(empty_pool.offsets.size() == 1);
    assert(empty_pool.offsets[0] == 0);

    auto empty_view = get_batch_view(empty_pool, 0, 0);

    assert(empty_view.empty());

    std::cout << "test offset and view PASS\n";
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
/**
 * @param start_index  当前线程初始访问位置
 */
std::size_t run_kv_requests(int fd, std::string& input_buffer,
                            const std::vector<Request>& requests,
                            const PreparedPool& pool,
                            std::size_t pipeline_depth, std::size_t request_num,
                            std::size_t start_index,
                            std::vector<double>* latencies = nullptr) {
    // 1. 检查 requests 是否为空
    if (requests.empty()) {
        throw std::runtime_error("requests is empty");
    }

    // 2. 检查 pipeline_depth 是否为0
    if (pipeline_depth == 0) {
        throw std::invalid_argument("pipeline depth is zero");
    }

    // 3. 检查 start_index 是否合法
    if (start_index >= requests.size()) {
        throw std::invalid_argument("invalid start index");
    }

    // 4. 检查 pool.offsets.size() 是否等于 requests.size() + 1
    if (pool.offsets.size() != requests.size() + 1) {
        throw std::runtime_error("pool offsets is incorrect");
    }

    // 5. 定义 completed 和 cursor
    std::size_t completed = 0;         // 表示当前线程累计完成的请求数量
    std::size_t cursor = start_index;  // 表示下一条请求在请求池中的下标

    while (completed < request_num) {
        // 6. 计算当前批次大小
        std::size_t batch_size =
            std::min({pipeline_depth, request_num - completed,
                      requests.size() - cursor});

        // 7. 使用 get_batch_view 获取批次视图
        auto batch = get_batch_view(pool, cursor, batch_size);

        std::chrono::steady_clock::time_point batch_start;
        if (latencies) {
            batch_start = std::chrono::steady_clock::now();
        }

        // 8. 使用 send_all 发送数据
        send_all(fd, batch);

        // 9. 循环读取本批次的所有响应
        for (std::size_t i = 0; i < batch_size; ++i) {
            std::string response = recv_line(fd, input_buffer);

            // 10. 校验响应是否与对应请求一致
            if (response != requests[cursor + i].expected_response) {
                throw std::runtime_error("Unexpected response: " + response);
            }
        }

        if (latencies) {
            auto batch_end = std::chrono::steady_clock::now();
            latencies->push_back(std::chrono::duration<double, std::micro>(
                                     batch_end - batch_start)
                                     .count());
        }

        // 11. 更新 completed
        completed += batch_size;

        // 12. 更新 cursor
        cursor += batch_size;
        // 13. 如果到达请求池末尾
        //     将 cursor 重置为0
        if (cursor == requests.size()) {
            cursor = 0;
        }
    }

    // 14. 返回 completed
    return completed;
}

void test_run_kv_requests(std::size_t pipe, std::size_t num,
                          std::size_t start_index = 0) {
    BenchmarkConfig config;

    // 1. 初始化上述配置
    config.key_count = 100;
    config.request_pool_size = 10;
    config.value_size = 32;
    config.read_percent = 50;
    config.pipeline_depth = pipe;

    // 2. 建立服务器连接
    UniqueFd socket(connect_server("127.0.0.1", 8080));

    int fd = socket.get();

    // 3. 预填充服务器
    prefill_server(fd, config.key_count, config.value_size,
                   config.pipeline_depth);

    // 4. 生成随机请求池
    std::vector<Request> requests = build_request_pool(config, 43);

    // 5. 调用 prepare_pool
    PreparedPool pool = prepare_pool(requests);

    // 6. 定义接收缓冲区
    std::string input_buffer;

    // 7. 调用 run_kv_requests
    std::size_t request_num = num;

    auto completed =
        run_kv_requests(fd, input_buffer, requests, pool, config.pipeline_depth,
                        request_num, start_index);

    // 8. 验证 completed
    assert(completed == request_num);

    std::cout << "test run kv requests PASS\n";
}

void benchmark_worker(const BenchmarkConfig& config,
                      const std::vector<Request>& requests,
                      const PreparedPool& pool, std::size_t thread_id,
                      std::size_t request_num, WorkerResult& result,
                      StartGate& gate) {
    // 1. 建立独立的 TCP 连接
    // 使用 UniqueFd 管理
    UniqueFd socket(connect_server(config.ip, config.port));

    // 2. 获取 fd
    int fd = socket.get();

    // 3. 定义当前线程独立的 input_buffer
    std::string input_buffer;

    // 4. 计算当前线程的 start_index
    std::size_t start_index = thread_id * requests.size() / config.thread_num;

    // 5. 调用 run_kv_requests 进行预热
    run_kv_requests(fd, input_buffer, requests, pool, config.pipeline_depth,
                    config.warmup_requests, start_index);

    if (config.measure_latency) {
        std::size_t estimated_batches = request_num / config.pipeline_depth +
                                        request_num / requests.size() + 2;

        result.batch_latencies_us.reserve(estimated_batches);
    }

    // 6. 通知主线程当前 Worker 已经就绪
    {
        // 7. 获取 gate.mutex
        std::unique_lock<std::mutex> lock(gate.mutex);

        // 8. ready_count 增加
        ++gate.ready_count;

        // 9. notify_all()
        gate.cv.notify_all();

        // 10. 等待 started 或 cancelled
        gate.cv.wait(lock,
                     [&gate]() { return gate.started || gate.cancelled; });

        // 11. 如果 cancelled 为 true，直接返回
        if (gate.cancelled) {
            return;
        }
    }

    // 12. 调用 run_kv_requests 正式压测
    // 13. 将完成数量保存到 result.completed
    result.completed = run_kv_requests(
        fd, input_buffer, requests, pool, config.pipeline_depth, request_num,
        start_index,
        config.measure_latency ? &result.batch_latencies_us : nullptr);

    // 14. 记录 result.finish_time
    result.finish_time = std::chrono::steady_clock::now();
}

void run_benchmark(const BenchmarkConfig& config) {
    // 1. 检查 thread_num、total_requests、
    //    pipeline_depth 等参数是否合法
    if (config.thread_num == 0 || config.total_requests == 0 ||
        config.pipeline_depth == 0) {
        throw std::invalid_argument("argument is incorrect");
    }

    // 2. 主线程建立临时连接，进行数据预填充
    {
        // 创建 UniqueFd
        UniqueFd socket(connect_server(config.ip, config.port));

        // 调用 prefill_server()
        prefill_server(socket.get(), config.key_count, config.value_size,
                       config.pipeline_depth);
    }

    // 3. 构造只读 requests
    const std::vector<Request> requests = build_request_pool(config, 42);

    // 4. 构造只读 PreparedPool
    const PreparedPool pool = prepare_pool(requests);

    // 5. 定义 StartGate
    StartGate gate;

    // 6. 定义 workers 容器
    std::vector<std::thread> workers;
    workers.reserve(config.thread_num);

    // 7. 定义 results 容器
    std::vector<WorkerResult> results(config.thread_num);

    // 8. 计算每个线程需要完成的请求数量
    std::size_t base = config.total_requests / config.thread_num;
    std::size_t remainder = config.total_requests % config.thread_num;

    for (std::size_t i = 0; i < config.thread_num; ++i) {
        const std::size_t request_num = base + (i < remainder ? 1 : 0);

        // 9. 创建工作线程
        //    在 lambda 中捕获异常
        //    如果出现异常，设置 cancelled 并通知所有线程
        workers.emplace_back([&, i, request_num]() {
            try {
                benchmark_worker(config, requests, pool, i, request_num,
                                 results[i], gate);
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

    // 10. 等待所有工作线程预热完成

    // 11. 记录正式开始时间
    std::chrono::steady_clock::time_point start;

    // 12. 设置 started = true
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

    // 13. notify_all() 唤醒工作线程
    gate.cv.notify_all();

    // 14. join 所有线程
    for (auto& worker : workers) {
        worker.join();
    }

    // 15. 检查所有线程是否发生异常
    for (const auto& result : results) {
        if (result.error) {
            std::rethrow_exception(result.error);
        }
    }

    // 16. 汇总 completed 和最晚 finish_time
    uint64_t total_completed = 0;

    auto end = start;

    for (const auto& result : results) {
        total_completed += result.completed;
        end = std::max(end, result.finish_time);
    }

    // 17. 校验总请求数量
    if (total_completed != static_cast<uint64_t>(config.total_requests)) {
        throw std::runtime_error("Incomplete benchmark requests");
    }

    // 18. 计算 QPS
    double seconds = std::chrono::duration<double>(end - start).count();

    if (seconds <= 0.0) {
        throw std::runtime_error("Invalid elapsed time");
    }

    double qps = static_cast<double>(total_completed) / seconds;

    double amortized_us = seconds * 1e6 / static_cast<double>(total_completed);

    // 19. 输出统计信息
    std::cout << "Threads: " << config.thread_num << '\n';

    std::cout << "Pipeline: " << config.pipeline_depth << '\n';

    std::cout << "Key Count: " << config.key_count << '\n';

    std::cout << "Value Size: " << config.value_size << " B" << '\n';

    std::cout << "Read Percent: " << config.read_percent << " %" << '\n';

    std::cout << "Write Percent: " << 100 - config.read_percent << " %" << '\n';

    std::cout << "Request Pool Size: " << config.request_pool_size << '\n';

    std::cout << "Requests: " << total_completed << '\n';

    std::cout << "Elapsed: " << seconds << " s\n";

    std::cout << "QPS: " << qps << '\n';

    std::cout << "Time per request (amortized): " << amortized_us << " us\n";

    if (config.measure_latency) {
        print_latency_stats(results);
    }
}

int main(int argc, char* argv[]) {
    // test1();
    // test2();
    // test3();
    // test4();

    // test_make_key();
    // test_make_value();
    // test_value_size();
    // test_value_consistency();
    // test_invalid_value_size();
    // test_make_set_request();
    // test_make_get_request();

    // test_prefill_server();

    // test_request_pool_ratio(95);
    // test_request_pool_ratio(100);
    // test_request_pool_ratio(50);
    // test_request_pool_ratio(0);
    // test_seed();
    // test_invalid_argument();

    // test_offset();

    // test_run_kv_requests(4, 4);
    // test_run_kv_requests(4, 10);
    // test_run_kv_requests(4, 25);
    // test_run_kv_requests(4, 25, 8);
    // test_run_kv_requests(64, 100);
    // test_run_kv_requests(4, 0);
    // test_run_kv_requests(4, 100000, 5);
    try {
        // 1. 检查 argc 是否为8
        if (argc != 8) {
            std::cerr << "Usage: " << argv[0] << " <pipeline_depth>"
                      << " <thread_num>"
                      << " <total_requests>"
                      << " <read_percent>"
                      << " <value_size>"
                      << " <key_count>"
                      << " <measure_latency>\n";
            return 1;
        }

        BenchmarkConfig config;

        config.pipeline_depth = parse_size(argv[1]);
        config.thread_num = parse_size(argv[2]);
        config.total_requests = parse_size(argv[3]);

        const auto read_percent = parse_size(argv[4]);

        config.value_size = parse_size(argv[5]);
        config.key_count = parse_size(argv[6]);

        const auto mode = parse_size(argv[7]);

        // 1. 检查读写比例
        if (read_percent > 100) {
            throw std::invalid_argument("read_percent must be in [0, 100]");
        }

        // 2. 检查延迟统计模式
        if (mode > 1) {
            throw std::invalid_argument("measure_latency must be 0 or 1");
        }

        // 3. 检查其他参数
        if (config.pipeline_depth == 0 || config.thread_num == 0 ||
            config.total_requests == 0 || config.key_count == 0) {
            throw std::invalid_argument(
                "depth, threads, requests and key_count must be positive");
        }

        // 4. 检查 Value 长度
        const auto min_value_size =
            1 + std::to_string(config.key_count - 1).size();

        if (config.value_size < min_value_size) {
            throw std::invalid_argument("value_size too small for key_count");
        }

        // 5. 类型转换
        config.read_percent = static_cast<int>(read_percent);

        config.measure_latency = (mode == 1);

        // 7. 正式执行压测
        run_benchmark(config);

        return 0;

    } catch (const std::exception& e) {
        std::cerr << "Benchmark failed: " << e.what() << '\n';

        return 1;
    }
}