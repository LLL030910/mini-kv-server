import socket
import time
import math

HOST = "127.0.0.1"
PORT = 8080

REQUEST_NUM = 100000
WARMUP_NUM = 1000


def percentile(values, p):
    # values 已经按照从小到大排序
    index = math.ceil(len(values) * p) - 1
    return values[index]


def benchmark():
    latencies = []

    with socket.create_connection((HOST, PORT)) as sock:
        sock.settimeout(10)

        with sock.makefile("rb") as reader:

            # 1: 预热
            for _ in range(WARMUP_NUM):
                sock.sendall(b"PING\n")
                response = reader.readline()
                assert response == b"PONG\n"

            start_time = time.perf_counter()

            # 2: 正式性能测试
            for _ in range(REQUEST_NUM):
                t1 = time.perf_counter_ns()

                sock.sendall(b"PING\n")
                response = reader.readline()

                t2 = time.perf_counter_ns()

                latency_us = (t2 - t1) / 1000

                assert response == b"PONG\n"
                latencies.append(latency_us)

            end_time = time.perf_counter()

    elapsed = end_time - start_time

    # 3: 统计 QPS
    qps = REQUEST_NUM / elapsed

    # 4: 排序并计算延迟指标
    latencies.sort()

    avg = sum(latencies) / len(latencies)
    p50 = percentile(latencies, 0.50)
    p95 = percentile(latencies, 0.95)
    p99 = percentile(latencies, 0.99)
    max_latency = latencies[-1]

    print("========== PING Benchmark ==========")
    print("Connections : 1")
    print(f"Requests    : {REQUEST_NUM}")
    print(f"Elapsed     : {elapsed:.3f} s")
    print(f"QPS         : {qps:.3f} req/s")

    print("Latency:")
    print(f"Avg       : {avg:.3f}  us")
    print(f"P50       : {p50:.3f} us")
    print(f"P95       : {p95:.3f} us")
    print(f"P99       : {p99:.3f} us")
    print(f"Max       : {max_latency:.3f} us")
    print("====================================")


if __name__ == "__main__":
    benchmark()