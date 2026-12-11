#include "reactor_server.h"
#include <future>
#include <stdexcept>

ReactorServer::ReactorServer(std::uint16_t port, std::size_t io_thread_count)
    : acceptor_(loop_, port), thread_pool_(loop_) {
    thread_pool_.set_thread_num(io_thread_count);
}

ReactorServer::~ReactorServer() { stop(); }

// 在 Acceptor 启动前先启动线程池
void ReactorServer::start() {
    loop_.assert_in_loop_thread();
    if (started_) {
        return;
    }

    // 1. 启动 I/O 线程池
    thread_pool_.start();
    try {
        // 2. 创建主 EventLoop 对应的 context
        contexts_.emplace(&loop_, std::make_unique<LoopContext>(loop_));

        // 3. 创建子 EventLoop 对应的 context
        for (EventLoop *io_loop : thread_pool_.get_all_loops()) {

            // 兼容线程数为 0 时返回 base_loop
            if (io_loop == &loop_) {
                continue;
            }

            contexts_.emplace(io_loop, std::make_unique<LoopContext>(*io_loop));
        }

        // 4. 设置 Acceptor 新连接回调
        acceptor_.set_new_connection_callback([this](UniqueFd fd) {
            this->handle_new_connection(std::move(fd));
        });

        // 5. 启动 Acceptor
        acceptor_.start();

        // 6. 更新服务器运行状态
        started_ = true;
    } catch (...) {
        // 4. 启动失败
        acceptor_.stop();
        contexts_.clear();
        thread_pool_.stop();
        throw;
    }
}

void ReactorServer::handle_new_connection(UniqueFd fd) {
    loop_.assert_in_loop_thread();

    // 1：主线程生成新的 connection_id
    std::uint64_t connection_id = next_connection_id_++;

    // 2. Round-Robin 选择目标 EventLoop
    EventLoop *io_loop = thread_pool_.get_next_loop();

    // 3. 获取对应的 LoopContext
    LoopContext *ctx = contexts_.at(io_loop).get();

    // 4. 临时保存 socket 所有权
    auto fd_holder = std::make_shared<UniqueFd>(std::move(fd));

    // 5. 在主线程复制业务回调 （避免它与 set_message_callback 产生数据竞争）
    MessageCallback cb = message_callback_;

    // 6. 向目标 EventLoop 提交连接创建任务
    /*
        run_in_loop 单线程模式下 主线程立即创建 TcpConnection
        run_in_loop 多线程模式下 主线程提交任务，子线程创建 TcpConnection
        mutable: 取消调用运算符默认的 const 限定
        cb = std::move(cb) 避免一次拷贝，cb在外面已经是复制品
    */
    io_loop->run_in_loop(
        [this, ctx, connection_id, fd_holder, cb = std::move(cb)]() mutable {
            this->create_connection(ctx, connection_id, std::move(*fd_holder),
                                    std::move(cb));
        });
}

void ReactorServer::run() {
    while (started_) {
        loop_once(-1);
    }
}

int ReactorServer::loop_once(int timeout_ms) {
    if (!started_) {
        throw std::logic_error("server not running");
    }
    // 连接回收已经由各自 EventLoop 的 pending_functors_
    // 完成，不再需要统一执行删除操作
    return loop_.loop_once(timeout_ms);
}

void ReactorServer::set_message_callback(MessageCallback cb) {
    loop_.assert_in_loop_thread();
    message_callback_ = std::move(cb);
}

std::size_t ReactorServer::connection_count() const {
    return connection_count_.load(std::memory_order_relaxed);
}

void ReactorServer::create_connection(LoopContext *ctx,
                                      std::uint64_t connection_id, UniqueFd fd,
                                      MessageCallback cb) {
    // 1. 检查当前线程是否正确
    ctx->loop.assert_in_loop_thread();

    // 2. 创建连接
    auto conn = std::make_unique<TcpConnection>(ctx->loop, std::move(fd));

    // 3. 设置业务回调
    conn->set_message_callback(std::move(cb));

    // 4. 设置关闭回调
    conn->set_close_callback([this, ctx, connection_id](TcpConnection &) {
        // 在连接所属的 I/O 线程中执行，使用queue_in_loop提交删除
        ctx->loop.queue_in_loop([this, ctx, connection_id]() {
            remove_connection(ctx, connection_id);
        });
    });

    // 5. 转移连接所有权
    auto [it, inserted] =
        ctx->connections.emplace(connection_id, std::move(conn));

    if (!inserted) {
        throw std::logic_error("duplicate connection id");
    }

    // 6. 注册 Channel
    try {
        it->second->start();
    } catch (...) {
        ctx->connections.erase(it);
        throw;
    }

    // 7. 更新全局连接数量
    connection_count_.fetch_add(1, std::memory_order_relaxed);
}

// 删除连接
void ReactorServer::remove_connection(LoopContext *ctx,
                                      std::uint64_t connection_id) {
    ctx->loop.assert_in_loop_thread();

    // erase 返回实际删除的元素数量
    std::size_t removed = ctx->connections.erase(connection_id);

    if (removed != 0) {
        connection_count_.fetch_sub(removed, std::memory_order_relaxed);
    }
}

// 清除连接
// TcpConnection的析构实现了 stop, 所以清空连接集合即可完成 Channel
// 注销和socket资源释放。
void ReactorServer::clear_connections(LoopContext *ctx) {
    ctx->loop.assert_in_loop_thread();

    std::size_t count = ctx->connections.size();

    ctx->connections.clear();

    connection_count_.fetch_sub(count, std::memory_order_relaxed);
}

// 使用 future 和 promise 保证主线程能够等待子线程完成清理任务
void ReactorServer::stop() {
    loop_.assert_in_loop_thread();
    if (!started_) {
        return;
    }

    // 1. 停止接收新连接
    acceptor_.stop();

    // 2. 保存用于等待清理结果的 future
    std::vector<std::future<void>> futures;

    // 3. 清理每个 EventLoop 的连接
    for (auto &[io_loop, contex_ptr] : contexts_) {
        LoopContext *ctx = contex_ptr.get();

        // (单线程模式) 主线程的连接直接清理
        if (io_loop == &loop_) {
            clear_connections(ctx);
            continue;
        }

        // 创建promise对象，和futures绑定
        auto promise = std::make_shared<std::promise<void>>();
        futures.push_back(promise->get_future());

        // 向子线程提交清理任务
        io_loop->queue_in_loop([this, ctx, promise]() {
            clear_connections(ctx);
            promise->set_value();
        });
    }

    // 4. 等待所有子线程完成连接清理
    for (auto &future : futures) {
        future.get();
    }

    // 5. 停止线程池并 join
    thread_pool_.stop();

    // 6. 销毁已经清空的 context
    contexts_.clear();

    started_ = false;
}
