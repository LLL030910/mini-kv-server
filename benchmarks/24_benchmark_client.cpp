#include "24_benchmark_common.cpp"

int main(int argc, char* argv[]) {
    int pipeline_depth = 1;

    if (argc >= 2) {
        pipeline_depth = std::stoi(argv[1]);
    }

    if (pipeline_depth <= 0) {
        throw std::invalid_argument("invalid pipeline depth");
    }

    constexpr int REQUEST_NUM = 100000;

    int fd = connect_server("127.0.0.1", 8080);

    std::string input_buffer;
    std::string batch_request;

    batch_request.reserve(pipeline_depth * 5);

    for (int i = 0; i < pipeline_depth; ++i) {
        batch_request += "PING\n";
    }

    int completed = 0;

    auto start = std::chrono::steady_clock::now();

    while (completed < REQUEST_NUM) {
        int batch_size = std::min(pipeline_depth, REQUEST_NUM - completed);

        // 1:发送 batch_size 条 PING 请求
        send_all(fd, batch_request.substr(0, batch_size * 5));

        // 2:
        // 循环读取 batch_size 条响应
        // 检查每条响应是否为 PONG
        for (int i = 0; i < batch_size; i++) {
            std::string response = recv_line(fd, input_buffer);

            if (response != "PONG") {
                close(fd);
                throw std::runtime_error("Invalid response");
            }
        }

        // 3:更新 completed
        completed += batch_size;
    }

    auto end = std::chrono::steady_clock::now();

    double seconds = std::chrono::duration<double>(end - start).count();

    double qps = completed / seconds;

    double latency_us = seconds * 1e6 / completed;

    std::cout << "Requests: " << completed << '\n';

    std::cout << "Elapsed: " << seconds << " s\n";

    std::cout << "QPS: " << qps << '\n';

    std::cout << "Time per request (amortized): " << latency_us << " us\n";

    close(fd);
}