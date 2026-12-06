#include "reactor_server.h"
#include <stdexcept>

ReactorServer::ReactorServer(std::uint16_t port) : acceptor_(loop_, port) {}

ReactorServer::~ReactorServer() {
    acceptor_.stop();

    connections_.clear();

    pending_remove_.clear();
}

void ReactorServer::start() {
    // 1. 设置 Acceptor 的 NewConnectionCallback
    //    回调中调用 handle_new_connection()
    acceptor_.set_new_connection_callback(
        [this](UniqueFd fd) { this->handle_new_connection(std::move(fd)); });

    // 2. 调用 acceptor_.start()
    acceptor_.start();
}

void ReactorServer::handle_new_connection(UniqueFd fd) {
    // 1：生成新的 connection_id
    std::uint64_t connection_id = next_connection_id_++;

    // 2：使用 make_unique 创建 TcpConnection
    auto conn = std::make_unique<TcpConnection>(loop_, std::move(fd));

    // 3：设置业务回调 MessageCallback
    conn->set_message_callback(message_callback_);

    // 4：设置关闭回调 CloseCallback
    // 捕获当前 connection_id
    // 将该 ID 添加到 pending_remove_
    conn->set_close_callback([connection_id, this](TcpConnection &) {
        pending_remove_.push_back(connection_id);
    });

    // 5. 转移 TcpConnection 所有权
    auto [it, inserted] = connections_.emplace(connection_id, std::move(conn));
    if (!inserted) {
        throw std::logic_error("duplicate connection id");
    }

    // 6：调用 TcpConnection::start()
    // 如果注册失败，需要从容器中移除该连接
    try {
        it->second->start();
    } catch (...) {
        connections_.erase(it);
        throw;
    }
}

void ReactorServer::run() {
    while (true) {
        loop_once(-1);
    }
}

int ReactorServer::loop_once(int timeout_ms) {
    int n = loop_.loop_once(timeout_ms);

    remove_closed_connections();

    return n;
}

void ReactorServer::set_message_callback(MessageCallback cb) {
    message_callback_ = std::move(cb);
}

std::size_t ReactorServer::connection_count() const {
    return connections_.size();
}

void ReactorServer::remove_closed_connections() {
    for (const auto remove_id : pending_remove_) {
        connections_.erase(remove_id);
    }
    pending_remove_.clear();
}
