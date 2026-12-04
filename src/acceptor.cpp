#include "acceptor.h"
#include "io_utils.h"

Acceptor::Acceptor(EventLoop &loop, std::uint16_t port)
    : loop_(loop), server_(port) {}
Acceptor::~Acceptor() { stop(); }

void Acceptor::start() {
    if (listening_)
        return;
    server_.start();
    int listen_fd = server_.listen_fd();
    set_nonblocking(listen_fd);
    channel_ = std::make_unique<Channel>(listen_fd);
    channel_->set_read_callback([this]() { handle_read(); });
    channel_->enable_reading();
    channel_->enable_et();
    loop_.add_channel(*channel_);
    listening_ = true;
}
void Acceptor::stop() {
    if (!listening_)
        return;
    loop_.remove_channel(*channel_);
    channel_.reset();
    listening_ = false;
}

bool Acceptor::listening() const noexcept { return listening_; }

void Acceptor::set_new_connection_callback(NewConnectionCallback cb) {
    new_connection_callback_ = std::move(cb);
}

void Acceptor::handle_read() {
    while (true) {
        UniqueFd client_fd = server_.accept_connection();
        if (client_fd.get() == -1)
            break;
        set_nonblocking(client_fd.get());
        if (new_connection_callback_) {
            new_connection_callback_(std::move(client_fd));
        }
    }
}
