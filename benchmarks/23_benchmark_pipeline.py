import socket
import time
import math

HOST = "127.0.0.1"
PORT = 8080

PIPELINE_DEPTHS = [1, 4, 16, 64, 256]

REQUEST_NUM = 100000
WARMUP_NUM = 1000
# PIPELINE_DEPTHS = [4]

# REQUEST_NUM = 20
# WARMUP_NUM = 16


def percentile(values, p):
    index = math.ceil(len(values) * p) - 1
    return values[index]


def benchmark(pipeline_depth):
    latencies = []

    with socket.create_connection((HOST, PORT)) as sock:
        sock.settimeout(10)

        with sock.makefile("rb") as reader:

            # 1: 预热
            # 使用当前 pipeline_depth 发送预热请求
            remaining = WARMUP_NUM

            while remaining > 0:
                batch_size = min(pipeline_depth, remaining)

                sock.sendall(b"PING\n" * batch_size)

                for _ in range(batch_size):
                    response = reader.readline()
                    assert response == b"PONG\n"

                remaining -= batch_size

            remaining = REQUEST_NUM

            start_time = time.perf_counter()

            while remaining > 0:

                # 2: 确定当前批次请求数量
                batch_size = min(pipeline_depth, remaining)

                # 3: 记录批次开始时间，
                #         一次发送多条请求
                payload = b"PING\n" * batch_size

                t1 = time.perf_counter_ns()

                sock.sendall(payload)

                # 4: 接收全部响应，
                #         记录每条请求的延迟
                for _ in range(batch_size):
                    response = reader.readline()

                    t2 = time.perf_counter_ns()

                    assert response == b"PONG\n"

                    latency_us = (t2 - t1) / 1000

                    latencies.append(latency_us)

                # 5: 更新 remaining
                remaining -= batch_size

            end_time = time.perf_counter()

    elapsed = end_time - start_time

    # 6: 统计 QPS、Avg、P50、P95、P99、Max
    requests = len(latencies)

    assert requests == REQUEST_NUM
    
    qps = requests / elapsed

    latencies.sort()

    avg = sum(latencies) / len(latencies)
    p50 = percentile(latencies, 0.50)
    p95 = percentile(latencies, 0.95)
    p99 = percentile(latencies, 0.99)
    max_latency = latencies[-1]

    print("========== PING Benchmark ==========")
    print(f"Pipe depth : {pipeline_depth}")
    print(f"Requests    : {requests}")
    print(f"Elapsed     : {elapsed:.6f} s")
    print(f"QPS         : {qps:.3f} req/s")

    print("Latency:")
    print(f"Avg       : {avg:.3f}  us")
    print(f"P50       : {p50:.3f} us")
    print(f"P95       : {p95:.3f} us")
    print(f"P99       : {p99:.3f} us")
    print(f"Max       : {max_latency:.3f} us")
    print("====================================")


if __name__ == "__main__":
    for pipeline_depth in PIPELINE_DEPTHS:
        benchmark(pipeline_depth)