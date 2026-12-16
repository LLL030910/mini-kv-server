import socket
import time
import math
import threading

HOST = "127.0.0.1"
PORT = 8080

# CLIENT_COUNTS = [1, 4, 8, 16]
CLIENT_COUNTS = [16]

PIPELINE_DEPTH = 64

REQUESTS_PER_CLIENT = 200000
WARMUP_NUM = 1000


def percentile(values, p):
    index = math.ceil(len(values) * p) - 1
    return values[index]


def execute_requests(
    sock,
    reader,
    request_num,
    pipeline_depth,
    latencies=None
):
    remaining = request_num

    while remaining > 0:
        batch_size = min(pipeline_depth, remaining)

        payload = b"PING\n" * batch_size

        t1 = time.perf_counter_ns()

        sock.sendall(payload)

        for _ in range(batch_size):
            response = reader.readline()

            t2 = time.perf_counter_ns()

            assert response == b"PONG\n"

            if latencies is not None:
                latency_us = (t2 - t1) / 1000
                latencies.append(latency_us)

        remaining -= batch_size

def worker(client_id, barrier, results, errors):
    latencies = []

    try:
        with socket.create_connection((HOST, PORT)) as sock:
            sock.settimeout(10)

            with sock.makefile("rb") as reader:

                # 1: 预热
                execute_requests(sock, reader, WARMUP_NUM, PIPELINE_DEPTH)

                barrier.wait()


                # 2: 正式发送请求并记录延迟
                execute_requests(sock, reader, REQUESTS_PER_CLIENT, PIPELINE_DEPTH, latencies)
                
        # 保存当前线程的结果
        results[client_id] = latencies

    except Exception as e:
        errors[client_id] = e
        barrier.abort()


def benchmark(client_count):
    threads = []

    results = [None] * client_count
    errors = [None] * client_count

    start_time = 0

    def record_start():
        nonlocal start_time
        start_time = time.perf_counter()

    barrier = threading.Barrier(
        client_count,
        action=record_start,
        timeout=30
    )

    # 3: 创建并启动所有客户端线程
    for client_id in range(client_count):
        t = threading.Thread(
            target=worker,
            args=(client_id, barrier, results, errors)
        )
        threads.append(t)
        t.start()

    # 4: join 所有客户端线程
    for t in threads:
        t.join()

    end_time = time.perf_counter()

    if any(error is not None for error in errors):
        raise RuntimeError(errors)

    elapsed = end_time - start_time

    # 5: 合并所有线程的 latencies
    all_latencies = []

    for latencies in results:
        all_latencies.extend(latencies)

    all_latencies.sort()

    # 6: 计算 QPS、Avg、P50、P95、P99、Max
    total_requests = len(all_latencies)

    assert total_requests == (
        client_count * REQUESTS_PER_CLIENT
    )

    qps = total_requests / elapsed

    avg = sum(all_latencies) / len(all_latencies)
    p50 = percentile(all_latencies, 0.50)
    p95 = percentile(all_latencies, 0.95)
    p99 = percentile(all_latencies, 0.99)
    max_latency = all_latencies[-1]

    print("========== PING Benchmark (I/O = 4) ==========")
    print(f"Connections : {client_count}")
    print(f"Requests    : {total_requests}")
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
    for client_count in CLIENT_COUNTS:
        benchmark(client_count)