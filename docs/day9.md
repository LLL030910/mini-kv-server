# 基于 epoll LT 的单线程非阻塞 KV Server

## 1. epoll 与 I/O 多路复用

### 1.1 为什么需要 epoll？

Day 8 使用 poll 实现了单线程、多客户端的非阻塞 KV Server。每次进入事件循环，都需要重新构造 `poll_fds`，将整个监控集合传递给内核；poll 返回后，还需要遍历整个数组，检查每个 fd 的 `revents`。

如果服务器有大量连接，但只有少量连接处于活跃状态，就会产生许多不必要的遍历和数据传递开销。

epoll 在内核中维护持久的监控集合。应用程序通过 `epoll_ctl` 添加、修改和删除监控项，通过 `epoll_wait` 获取当前就绪的事件，不需要每轮重新传递整个监控集合。

### 1.2 select、poll 与 epoll 的区别

| 对比项 | select | poll | epoll |
| --- | --- | --- | --- |
| 监控集合 | fd_set | pollfd 数组 | 内核维护 |
| 每次等待是否传入完整集合 | 是 | 是 | 否 |
| 用户态是否需要扫描全部监控项 | 是 | 是 | 否，只处理返回的事件 |
| fd 数量限制 | FD_SETSIZE，通常为 1024 | 受系统资源限制 | 受系统资源限制 |
| 水平触发 LT | 支持 | 支持 | 支持（默认） |
| 边缘触发 ET | 不支持 | 不支持 | 支持 |
| 大量连接、少量活跃连接 | 扫描开销较大 | 扫描开销较大 | 通常更有优势 |

注意：不能简单地认为 poll 是 O(n)，epoll 是 O(1)。epoll 的事件返回及用户态处理开销与就绪事件数量有关，注册、修改、删除监控项也存在开销。当大量连接同时活跃时，epoll 的优势可能没有大量空闲连接时明显。

**epoll 负责通知哪些 fd 就绪，真正的数据传输仍然由 accept、recv、send 等系统调用完成。**

### 1.3 Interest List 与 Ready List

| 数据结构 | 所在空间 | 作用 |
| --- | --- | --- |
| Interest List（监控集合） | 内核空间 | 保存已经注册的 fd、事件掩码及关联数据 |
| Ready List（就绪集合） | 内核空间 | 组织当前需要报告的就绪项 |
| `epoll_event events[64]` | 用户空间 | 接收本次 epoll_wait 返回的事件 |
| `clients` | 用户空间 | 管理 Client 对象、资源所有权及连接状态 |
| Socket 收发缓冲区 | 内核空间 | 保存网络通信数据 |

Linux epoll 实现通常使用红黑树组织注册项，使用链表组织就绪项。这是内核实现细节，不是应用层 API 对数据结构的保证。

读完 Socket 接收缓冲区中的数据不会删除监控项，只会改变其就绪状态。下一次有数据到达时，不需要重新 ADD 即可收到事件。

## 2. epoll 的三个核心系统调用

需要包含头文件：`<sys/epoll.h>`。

### 2.1 epoll_create1

```cpp
int epoll_create1(int flags);
```

| 返回结果 | 含义 |
| --- | --- |
| 非负整数 | epoll 实例对应的文件描述符 epfd |
| -1 | 创建失败，检查 errno |

`EPOLL_CLOEXEC` 表示成功执行 exec 系列函数时自动关闭该 fd，避免描述符泄漏到新程序中。它与 `O_NONBLOCK` 无关。

epfd 本身也是文件描述符，可以通过 Day 1 的 `UniqueFd` 管理：

```cpp
int raw_epfd = epoll_create1(EPOLL_CLOEXEC);
if (raw_epfd == -1) {
    throw std::system_error(errno, std::generic_category(),
                            "epoll_create1");
}
UniqueFd epfd(raw_epfd);
```

资源获取成功后应立即交给 RAII 对象管理。例如创建两对 socketpair 时，应先检查第一对的创建结果并接管 fd，再创建第二对，避免第二次创建失败时第一对资源未被管理。

### 2.2 epoll_ctl

```cpp
int epoll_ctl(int epfd, int op, int fd, struct epoll_event *event);
```

| 参数 | 含义 |
| --- | --- |
| epfd | epoll 实例的文件描述符 |
| op | 操作类型 |
| fd | 被监控的文件描述符 |
| event | 事件掩码及用户关联数据 |

| 操作 | 前置条件 | 作用 |
| --- | --- | --- |
| EPOLL_CTL_ADD | 尚未注册 | 添加监控项 |
| EPOLL_CTL_MOD | 已经注册 | 替换事件掩码及关联数据 |
| EPOLL_CTL_DEL | 已经注册 | 删除监控项 |

返回 0 表示成功，返回 -1 表示失败，需要检查 errno。

常见错误：

| errno | 含义 |
| --- | --- |
| EEXIST | 对已经注册的 fd 重复 ADD |
| ENOENT | 对未注册的 fd 执行 MOD 或 DEL |
| EBADF | 文件描述符无效 |
| EINVAL | 参数或操作不合法等 |
| EPERM | 被监控对象不支持 epoll，例如普通磁盘文件 |

注册示例：

```cpp
epoll_event ev{};
ev.events = EPOLLIN;
ev.data.fd = fd;
if (epoll_ctl(epfd, EPOLL_CTL_ADD, fd, &ev) == -1) {
    throw std::system_error(errno, std::generic_category(),
                            "epoll_ctl ADD");
}
```

epoll_ctl 会将事件信息复制到内核，因此 `ev` 可以是局部变量，也可以重复使用。修改用户态 `ev.events` 不会自动更新内核中的监控项，必须执行 MOD。

**MOD 是替换原来的事件掩码，不是自动追加事件。** 原来监听 EPOLLIN，MOD 为 EPOLLOUT 后，就不再主动监听 EPOLLIN。如果希望两者同时存在，需要设置 `EPOLLIN | EPOLLOUT`。

DEL 的第四个参数在当前 Linux 环境下可以传入 `nullptr`。DEL 只删除监控项，不关闭 Socket，也不清空 Socket 的收发缓冲区。删除之后收到的数据，在重新 ADD 时仍然可以被检测到，因为 ADD 会检查当前就绪状态。

### 2.3 epoll_wait

```cpp
int epoll_wait(int epfd, struct epoll_event *events,
               int maxevents, int timeout);
```

| 参数 | 含义 |
| --- | --- |
| epfd | epoll 实例的文件描述符 |
| events | 用户态事件输出数组 |
| maxevents | 本次最多返回的事件数量，必须大于 0 |
| timeout | 等待超时时间，单位为毫秒 |

| timeout | 行为 |
| --- | --- |
| -1 | 阻塞等待事件，直到有事件或被信号中断等 |
| 0 | 立即检查，不阻塞 |
| 正整数 | 设置等待超时时间 |

| 返回结果 | 含义 | 处理方式 |
| --- | --- | --- |
| n > 0 | 本次返回 n 个 epoll_event | 遍历前 n 个元素 |
| n == 0 | 等待超时，没有返回就绪事件 | 继续事件循环 |
| -1，EINTR | 被信号中断 | 重试 |
| -1，其他错误 | 系统调用失败 | 根据错误处理 |

`maxevents = 64` 不表示最多只能监控 64 个 fd，只表示本次最多返回 64 个事件。

```cpp
constexpr int MAX_EVENTS = 64;
epoll_event events[MAX_EVENTS];

while (true) {
    int n = epoll_wait(epfd.get(), events, MAX_EVENTS, -1);
    if (n == -1) {
        if (errno == EINTR)
            continue;
        throw std::system_error(errno, std::generic_category(),
                                "epoll_wait");
    }
    for (int i = 0; i < n; ++i) {
        int fd = events[i].data.fd;
        std::uint32_t revents = events[i].events;
        // 事件分发
    }
}
```

不需要每轮清空 events 数组，因为 epoll_wait 会将本次返回的事件写入数组前 n 个元素。后面的元素可能保留旧数据，不能访问它们来判断本轮事件。

非阻塞服务器中的 accept、recv、send 应避免阻塞在某一个连接上；epoll_wait 则可以阻塞，因为它等待的是整个监控集合中的就绪事件。没有事件时主动休眠有助于避免 CPU 空转。

## 3. epoll_event 与事件标志位

### 3.1 epoll_event 结构体

逻辑结构如下（省略平台相关的布局属性）：

```cpp
typedef union epoll_data {
    void     *ptr;
    int       fd;
    uint32_t  u32;
    uint64_t  u64;
} epoll_data_t;

struct epoll_event {
    uint32_t events;
    epoll_data_t data;
};
```

`events` 是事件位掩码，`data` 是应用程序自己设置的关联数据。本项目使用 `data.fd`，以后学习 Reactor 时可以使用 `data.ptr` 关联 Channel 等对象，但需要保证对象生命周期。

`data.fd` 并不是内核自动填写的。epoll_wait 返回的是 ADD 或 MOD 时保存的关联数据。

strace 中出现的 `data={u32=6, u64=6}` 是对联合体内容的展示。当前 x86-64 小端环境下，零初始化后设置 `data.fd = 6`，对应的 32 位、64 位整数表示均可能显示为 6。应用程序应按照自己注册时选定的成员使用它，而不是把不同成员当成独立变量。

### 3.2 events、revents 与 registered_events

| 变量 | 含义 |
| --- | --- |
| epoll_ctl 中的 `ev.events` | 应用程序希望监听的事件 |
| epoll_wait 返回的 `events[i].events` | 内核本次实际报告的事件 |
| `revents` | 项目中自定义的局部变量，用来保存本次报告的事件 |
| `registered_events` | Client 中记录的已注册事件掩码 |
| `desired_events(client)` | 根据当前 Client 状态计算期望监听的事件 |

与 pollfd 不同，epoll_event 没有单独的 revents 成员。

### 3.3 常见事件标志位

| 标志位 | 含义 | 处理方式 |
| --- | --- | --- |
| EPOLLIN | 读就绪（包括 EOF）；监听 Socket 上通常表示有待接收连接 | recv 或 accept |
| EPOLLOUT | 写就绪 | send |
| EPOLLERR | 文件对象发生错误 | 检查错误，必要时清理连接 |
| EPOLLHUP | 挂断状态，可能仍存在未读数据 | 根据连接状态处理 |
| EPOLLRDHUP | 流式 Socket 对端关闭连接或关闭发送方向 | 读取剩余数据，确认 EOF |
| EPOLLET | 启用边缘触发 ET | Day 10 学习 |
| EPOLLONESHOT | 通知后禁用该注册项的后续通知，需重新激活 | 后续学习 |

EPOLLERR 和 EPOLLHUP 即使没有显式注册也可能被报告；EPOLLRDHUP 需要显式注册。本项目目前没有设置 EPOLLET、EPOLLONESHOT 或 EPOLLRDHUP，通过 recv 返回 0 确认 EOF。

### 3.4 事件掩码与位运算

一个 epoll_event 可以同时保存多个事件标志。

```cpp
if (revents & EPOLLIN) {
    // 处理读事件
}
if (revents & EPOLLOUT) {
    // 处理写事件
}
```

读写事件使用两个独立的 if，不能简单写成 if-else if，否则同时可读、可写时可能跳过写事件。

假设只有一个 Socket，且同时报告 EPOLLIN 和 EPOLLOUT，则 epoll_wait 可以返回 1，而不是 2。因为返回值统计的是 epoll_event 项数，而不是所有事件位的数量。

| 表达式 | 含义 |
| --- | --- |
| `events \|= EPOLLOUT` | 增加写事件，保留其他事件 |
| `revents & EPOLLIN` | 判断是否包含读事件 |
| `revents & (EPOLLERR \| EPOLLHUP)` | 判断是否包含两者中的至少一个 |
| `revents == EPOLLIN` | 判断是否只有 EPOLLIN |

### 3.5 errno 与事件标志不能混用

| 标志或状态 | 所属类别 | 作用 |
| --- | --- | --- |
| O_NONBLOCK | 文件状态标志 | 控制非阻塞 I/O |
| EPOLL_CLOEXEC | epoll 创建标志 | exec 成功时自动关闭 epfd |
| EPOLL_CTL_ADD / MOD / DEL | epoll_ctl 操作类型 | 管理内核监控项 |
| EPOLLIN / EPOLLOUT | epoll 事件标志 | 读写就绪 |
| EPOLLERR / EPOLLHUP | epoll 事件标志 | 错误或挂断 |
| EINTR / EAGAIN | errno 错误码 | 系统调用失败的原因 |
| peer_eof | 应用程序状态 | 记录已经确认的接收 EOF |
| registered_events | 应用程序状态 | 记录当前注册的事件掩码 |

今天出现的错误写法：

```cpp
if (errno == EPOLLERR || errno == EPOLLHUP) {
    // 错误：将事件标志当作 errno
}
```

正确写法：

```cpp
if (revents & (EPOLLERR | EPOLLHUP)) {
    throw std::runtime_error("Listen socket error");
}
```

epoll_wait 成功返回 EPOLLERR 事件，并不表示 epoll_wait 系统调用本身执行失败。只有系统调用返回相应错误值时，才应该根据 errno 判断失败原因。如果需要获取 Socket 的具体错误，可以使用 `getsockopt(fd, SOL_SOCKET, SO_ERROR, ...)`。

## 4. LT 水平触发

### 4.1 基本原理

poll 与 epoll 默认的 LT 模式都属于水平触发。只要被监控的就绪条件仍然存在，后续等待就可能继续返回对应事件。

| 情况 | 结果 |
| --- | --- |
| 接收缓冲区中有数据，不调用 recv | EPOLLIN 持续就绪 |
| recv 只读取部分数据 | 剩余数据仍然可读 |
| 接收缓冲区读空，对端仍保持发送方向 | 不再因数据可读而报告 EPOLLIN |
| 数据读完后再次收到新数据 | 再次报告 EPOLLIN，无需重新 ADD |
| 持续监控可写 Socket | EPOLLOUT 可能持续触发 |
| 已读取 EOF，仍监控 EPOLLIN | 可能持续报告读就绪 |

**epoll_wait 只获取就绪事件，不会消耗 Socket 接收缓冲区中的数据。**

### 4.2 LT 基础实验

使用 socketpair 创建一对 Socket，将 receiver 设置为非阻塞并注册 EPOLLIN，sender 发送 `ABCDEFGHIJ` 共 10 字节。

| 操作 | 剩余字节数 | 实验结果 |
| --- | ---: | --- |
| send 10 字节 | 10 | send = 10 |
| 第一次 epoll_wait | 10 | 返回 1 |
| 不读取，再次 epoll_wait | 10 | 返回 1 |
| recv 3 字节 | 7 | 读取 ABC |
| 再次 epoll_wait | 7 | 返回 1 |
| recv 剩余数据 | 0 | 读取 DEFGHIJ |
| epoll_wait(timeout=0) | 0 | 返回 0 |
| 非阻塞 recv | 0 | -1，EAGAIN 或 EWOULDBLOCK |
| 再次发送 Hello | 5 | epoll_wait 再次返回 1 |

对比：epoll_wait 返回 0 表示在指定等待时间内没有返回任何就绪事件；recv 返回 -1 且 errno 为 EAGAIN，表示当前无法完成非阻塞读取。这两个结果属于不同的操作层次。

### 4.3 LT 模式下 accept 与 recv 的处理策略

在 LT 模式下，每次 EPOLLIN 只调用一次 accept 或 recv 也是可行的。如果仍有等待接收的连接或剩余数据，后续 epoll_wait 还会报告就绪事件。

| 策略 | 优点 | 缺点 |
| --- | --- | --- |
| 每次只处理一次成功的 I/O | 更容易及时处理其他连接 | 可能需要更多轮事件等待与分发 |
| 循环处理直到 EAGAIN | 一轮处理更多数据或连接 | 持续活跃的连接可能长时间占用事件循环 |

当前版本：accept 循环接收连接直到 EAGAIN；recv 每次事件只执行一次成功读取（EINTR 除外）；send 循环发送直到缓冲区为空、EAGAIN 或发生不可恢复错误。

这些策略仍未设置单轮读写或 accept 的处理上限，因此不能保证严格公平性。ET 模式下的处理方式留到 Day 10。

## 5. Client 与动态事件管理

### 5.1 Client 结构

在 Day 8 的基础上增加 `registered_events`，用于记录已经注册到 epoll 中的事件掩码。

```cpp
struct Client {
    explicit Client(UniqueFd &&client_fd)
        : fd(std::move(client_fd)) {}

    UniqueFd fd;
    Buffer input_buffer;
    Buffer output_buffer;
    bool peer_eof = false;
    std::uint32_t registered_events = 0;
};
```

`registered_events` 由应用程序维护，并不是 epoll 自动更新的变量。默认值为 0 也不能单独作为 fd 是否已经注册的判断依据。

### 5.2 新客户端注册与资源所有权

当前 handle_accept 的主要流程：

1. 调用 accept_connection，获得 UniqueFd；如果 fd 无效则结束循环。
2. 将客户端 Socket 设置为非阻塞模式。
3. 保存 fd 整数值。
4. 通过 `clients.try_emplace(fd, std::move(client_fd))` 插入 Client，检查 inserted。
5. 调用 add_event，注册 EPOLLIN。
6. 注册成功后将 Client 的 registered_events 设置为 EPOLLIN。

`try_emplace` 返回迭代器和是否插入成功的 bool：

```cpp
auto [it, inserted] = clients.try_emplace(fd, std::move(client_fd));
if (!inserted) {
    throw std::logic_error("Duplicate client fd");
}
Client &client = it->second;
```

如果 key 已经存在，try_emplace 不会构造新的 Client，也不会移动传入的 UniqueFd。`std::move` 本身只是值类别转换，资源转移发生在移动构造或移动赋值过程中。

成功插入后，原 `client_fd.get()` 在本项目中变为 -1。因此应在移动前保存 fd，或者移动后从新 Client 的 fd 成员获取。保存普通 int 不会复制 Socket 的所有权，也不会引起重复 close。

在当前单线程事件循环中，先 ADD 再插入 clients 也是可行的。两种顺序的关键都是保证内核注册项、用户态 Client 和 registered_events 一致；如果其中一步失败，需要正确清理资源。当前教学版本保留先插入 clients 再 ADD 的方案。若以后捕获 ADD 异常并继续运行，需要删除没有注册成功的 Client。

### 5.3 为什么不能一直监听 EPOLLOUT？

Socket 可写不代表应用层有数据需要发送。如果 output_buffer 已经为空，却仍然监听 EPOLLOUT，在 LT 模式下 epoll_wait 可能反复返回可写事件，导致 CPU 空转。

| peer_eof | output_buffer | 处理方式 |
| --- | --- | --- |
| false | 空 | EPOLLIN |
| false | 非空 | EPOLLIN \| EPOLLOUT |
| true | 非空 | EPOLLOUT |
| true | 空 | 删除监控项并释放连接 |

### 5.4 desired_events 与 update_events

```cpp
std::uint32_t desired_events(const Client &client) {
    std::uint32_t events = 0;
    if (!client.peer_eof)
        events |= EPOLLIN;
    if (!client.output_buffer.empty())
        events |= EPOLLOUT;
    return events;
}

void update_events(int epfd, Client &client) {
    std::uint32_t desired = desired_events(client);
    if (desired == client.registered_events)
        return;
    modify_event(epfd, client.fd.get(), desired);
    client.registered_events = desired;
}
```

与 poll 每轮重新构造监控集合不同，epoll 需要在监听状态变化时主动调用 MOD。

update_events 放在读写事件处理之后，因为此时 output_buffer 和 peer_eof 才能反映本轮 I/O 的结果。

必须在 MOD 成功之后更新 registered_events，避免应用层记录与内核实际状态不一致。只有已经成功注册的 Client 才能调用 update_events；满足正常关闭条件时直接清理连接，不应仅将监听掩码改成 0，因为这并不等于 DEL。

## 6. 非阻塞读写与 TCP 半关闭

### 6.1 handle_read 的返回值

| recv 返回结果 | 处理方式 | handle_read 返回值 |
| --- | --- | --- |
| n > 0 | process_input，解析完整命令并生成响应 | true |
| n == 0 | 设置 peer_eof，立即退出函数 | true |
| -1，EINTR | 重试 recv | 根据重试结果决定 |
| -1，EAGAIN 或 EWOULDBLOCK | 返回事件循环 | true |
| -1，其他不可恢复错误 | 记录错误，通知事件循环关闭连接 | false |

对于当前 LT 版本，读取成功后直接 return true，while 循环主要用于处理 EINTR。

今天出现的错误：recv 返回 0 后只设置 peer_eof，没有退出 while 循环。对 TCP 字节流，EOF 表示对端已经有序结束发送且剩余数据已读完，后续 recv 通常仍会返回 0，而不是 EAGAIN。如果不退出，单线程事件循环会被困住，其他客户端也无法通信。

### 6.2 peer_eof 不能限制 send

TCP 是全双工协议，两个传输方向相互独立。客户端调用 `shutdown(SHUT_WR)` 后，服务器仍然可以向客户端发送响应。

```cpp
if ((revents & EPOLLIN) && !client.peer_eof) {
    // handle_read
}
if (revents & EPOLLOUT) {
    // handle_write
}
```

不能在 EPOLLOUT 判断中加入 `!client.peer_eof`。否则 EOF 已经确认且 output_buffer 非空时，服务器虽然监听 EPOLLOUT，却始终跳过发送操作，导致响应无法发送、连接无法关闭，并可能产生 CPU 空转。

停止监听 EPOLLIN 也不仅仅是因为对端不再发送请求，还因为 EOF 本身属于读就绪状态，继续监听可能产生持续通知。

handle_write 继续复用 Day 8 的实现：部分发送时只移除已经被内核接受的字节；EINTR 重试；EAGAIN 保留剩余响应并等待下一次 EPOLLOUT；使用 MSG_NOSIGNAL 抑制本次发送产生的 SIGPIPE。

### 6.3 连接关闭与资源管理

正常关闭条件：

```cpp
client.peer_eof && client.output_buffer.empty()
```

满足条件时调用 close_client，而不是继续 update_events。

```cpp
void close_client(int epfd, int fd,
                  std::unordered_map<int, Client> &clients) {
    auto it = clients.find(fd);
    if (it != clients.end()) {
        remove_event(epfd, fd);
        clients.erase(it);
    }
}
```

执行顺序：DEL → erase → Client 析构 → UniqueFd 析构 → close(fd)。erase 后原来的 Client 引用和迭代器失效，必须结束本轮对该连接的处理。不要再手动 close(fd)，否则可能导致重复关闭，甚至误关闭被复用的 fd。

在没有 dup 等额外描述符引用时，关闭最后一个引用底层文件对象的 fd 也会使相应的 epoll 注册项被自动移除。本项目仍使用显式 DEL，以保持生命周期清晰。

当前版本将 EPOLLERR、EPOLLHUP 作为异常清理路径直接关闭连接。这是教学阶段的简化策略，可能丢弃挂断时尚未读取的数据或待发送响应，并不适用于所有生产服务器。正常 TCP 半关闭仍通过 EPOLLIN 和 recv 返回 0 处理。

注意：output_buffer 为空只表示待发送响应已经交给本机内核，不表示对端应用程序一定已经收到或读取全部数据。

## 7. strace 系统调用追踪

### 7.1 strace 的基本使用

strace 用于观察进程的系统调用、参数、返回值和错误码；VS Code / GDB 主要用于查看 C++ 函数、对象、变量和调用栈。

```bash
strace -e trace=epoll_create1,epoll_ctl,epoll_wait,accept,accept4,recvfrom,sendto,close \
    ./build/test_epoll_server
```

| 参数 | 作用 |
| --- | --- |
| -e trace=... | 只追踪指定的系统调用 |
| -p PID | 附加到正在运行的进程 |
| -f | 跟踪派生进程或线程 |
| -o filename | 将追踪结果保存到文件 |
| -T | 显示每次系统调用经过的时间 |
| -tt | 显示微秒级时间戳 |
| -c | 汇总系统调用次数与耗时等统计 |

当前 x86-64 Linux 环境中，C/C++ 的 recv、send 库函数分别在日志中显示为 recvfrom、sendto。库函数名称不一定与实际内核系统调用名称相同。

### 7.2 连接建立与 PING 响应

本次实际日志节选（省略地址信息、构造析构日志及部分参数）：

```text
epoll_create1(EPOLL_CLOEXEC) = 4
epoll_ctl(4, EPOLL_CTL_ADD, 3, {events=EPOLLIN, ...}) = 0
epoll_wait(4, [{events=EPOLLIN, ...}], 64, -1) = 1
accept(3, ...) = 5
epoll_ctl(4, EPOLL_CTL_ADD, 5, {events=EPOLLIN, ...}) = 0
accept(3, ...) = -1 EAGAIN

epoll_wait(4, [{events=EPOLLIN, ...}], 64, -1) = 1
recvfrom(5, "PING\n", 4096, 0, NULL, NULL) = 5
epoll_ctl(4, EPOLL_CTL_MOD, 5, {events=EPOLLIN|EPOLLOUT, ...}) = 0
epoll_wait(4, [{events=EPOLLOUT, ...}], 64, -1) = 1
sendto(5, "PONG\n", 5, MSG_NOSIGNAL, NULL, 0) = 5
epoll_ctl(4, EPOLL_CTL_MOD, 5, {events=EPOLLIN, ...}) = 0
```

fd 3 是监听 Socket，fd 4 是 epoll 实例，fd 5 是第一个客户端 Socket。最后一次 accept 返回 EAGAIN 表示当前没有其他等待接收的连接，不是服务器故障。

PING 响应过程中出现两次 MOD：第一次增加 EPOLLOUT，第二次取消 EPOLLOUT，验证了动态事件监听逻辑。

程序初始化前出现多次成功的 close(3)，很可能是动态链接器加载文件等启动操作。fd 是可以复用的整数编号，多次出现同一编号不代表重复关闭同一个对象。如果需要确认来源，可以额外追踪 openat。

### 7.3 TCP 拆包与不必要的 MOD

第二个客户端 fd 6 的实际日志节选：

```text
recvfrom(6, "PI", 4096, 0, NULL, NULL) = 2
epoll_wait(4, [{events=EPOLLIN, ...}], 64, -1) = 1
recvfrom(6, "NG\n", 4096, 0, NULL, NULL) = 3
epoll_ctl(4, EPOLL_CTL_MOD, 6, {events=EPOLLIN|EPOLLOUT, ...}) = 0
epoll_wait(4, [{events=EPOLLOUT, ...}], 64, -1) = 1
sendto(6, "PONG\n", 5, MSG_NOSIGNAL, NULL, 0) = 5
epoll_ctl(4, EPOLL_CTL_MOD, 6, {events=EPOLLIN, ...}) = 0
```

| 阶段 | input_buffer | output_buffer | 监听事件 |
| --- | --- | --- | --- |
| 初始状态 | 空 | 空 | EPOLLIN |
| 收到 PI | PI | 空 | EPOLLIN，不需要 MOD |
| 收到 NG\n 并解析 | 空 | PONG\n | MOD 为 EPOLLIN \| EPOLLOUT |
| send 成功 | 空 | 空 | MOD 为 EPOLLIN |

半条命令没有换行符，不会被解析，因此不会生成 PONG。事件发生与监听状态改变是两个不同的概念；只有 desired_events 与 registered_events 不一致时才需要 MOD。

### 7.4 连接释放

实际日志节选：

```text
recvfrom(6, "", 4096, 0, NULL, NULL) = 0
epoll_ctl(4, EPOLL_CTL_DEL, 6, NULL) = 0
~UniqueFd() is called
close(6) = 0
Client 6 disconnected, total clients: 1
epoll_wait(4, ...
```

此时第二个客户端的响应已经全部交给内核，服务器确认 EOF 后删除监控项、销毁 Client，并释放 fd 6，随后继续等待第一个客户端的事件。

本段日志验证的是响应发送完成后的关闭路径，并没有展示 EOF 已确认但仍有响应积压时单独监听 EPOLLOUT 的路径；后者已进行半关闭功能测试。由于事件可能合并，实际追踪不一定出现单独的 EPOLLOUT-only MOD。

## 8. 实验结果与当前版本的不足

### 8.1 实验结果

| 实验 | 结果 |
| --- | --- |
| epoll 基础实验：无事件、单个及多个 Socket 就绪 | PASS |
| LT 水平触发实验 | PASS |
| ADD、MOD、DEL、EEXIST、ENOENT 实验 | PASS |
| 两个 nc 客户端共享 KVStore | PASS |
| test_poll_server.py | ALL TESTS PASSED |
| 慢速客户端隔离 | PASS: slow client isolation |
| 发送受阻后的恢复 | PASS: backpressure recovery |
| test_half_close.py | PASS: half-close incomplete command |
| test_epoll_half_close.py | 收到全部三个 PONG，并读取到 EOF |
| top 空闲状态检查 | 进程状态 S，CPU 0.0% |
| strace 系统调用追踪 | 验证 ADD、MOD、DEL、拆包和连接释放 |

以上依据本次学习中实际提供的终端输出记录。top 的单次采样只能证明当时没有明显 CPU 空转，不能证明所有负载下都不存在性能问题。

### 8.2 非阻塞 I/O 不等于完整的背压控制

如果一个客户端持续发送 GET 请求却不读取响应，内核发送缓冲区可能逐渐无法接受更多数据，send 返回 EAGAIN，而应用层仍在生成响应。由于当前 output_buffer 没有上限，积压的数据可能耗尽进程内存。

| 技术 | 解决的问题 |
| --- | --- |
| 非阻塞 I/O | 避免单次 I/O 阻塞事件循环 |
| epoll | 管理多个连接的就绪事件 |
| Backpressure（背压） | 控制生产速度，防止长期超过消费能力 |
| Buffer Limit | 限制应用层缓冲区的内存占用 |

后续可以设置输入、输出缓冲区上限，设置高低水位并动态暂停、恢复读事件，或者限制全局内存占用。当前实现已经验证发送受阻后能够恢复，但尚未实现完整的应用层背压控制。

### 8.3 减少 EPOLL_CTL_MOD 的优化空间

目前单条完整 PING 请求、响应一次发送成功的情况下，日志显示请求处理路径包含两次 epoll_wait、一次 recv、两次 MOD 和一次 send，共六次相关系统调用。

后续可以在生成响应后尝试直接进行非阻塞 send。如果全部成功，则不必监听 EPOLLOUT；如果部分发送或返回 EAGAIN，则保留剩余数据并监听 EPOLLOUT。已有待发送数据时必须保持响应顺序。

在上述理想情况下，直接发送路径可减少至 epoll_wait、recv、send 三次相关系统调用。这是基于调用路径的分析，不是实测性能结果，当前版本尚未实现该优化。

## 9. 当前框架图

```mermaid
flowchart TD
    subgraph K[内核空间]
        LS[监听 Socket]
        CS[客户端 Socket 与内核收发缓冲区]
        EP[epoll 实例]
        IL[Interest List]
        RL[Ready List]
        EP --- IL
        EP --- RL
        LS -->|连接就绪| RL
        CS -->|读写就绪| RL
    end

    subgraph U[用户空间：单线程事件循环]
        WAIT[epoll_wait / events 数组]
        DIS[事件分发]
        AC[handle_accept]
        CM[clients：Client 连接管理]
        RD[handle_read]
        IB[input_buffer]
        CMD[process_input / Command Handler]
        KV[共享 KVStore]
        OB[output_buffer]
        WR[handle_write]
        UP[desired_events / update_events]
        CL[close_client / UniqueFd]

        WAIT --> DIS
        DIS -->|监听 fd| AC
        DIS -->|客户端 fd| CM
        AC --> CM
        CM -->|EPOLLIN| RD
        RD --> IB --> CMD
        CMD <--> KV
        CMD --> OB
        CM -->|EPOLLOUT| WR
        OB --> WR
        RD --> UP
        WR --> UP
        CM -->|EOF 且响应发完或异常| CL
    end

    RL -->|返回就绪事件| WAIT
    AC -->|accept| LS
    AC -->|ADD| IL
    CS -->|recv| RD
    WR -->|send| CS
    UP -->|必要时 MOD| IL
    CL -->|DEL| IL
    CL -->|close| CS
```

当前项目已经具备基于 epoll LT 的单线程、多连接、非阻塞、事件驱动 KV Server 的基本结构。下一阶段学习 ET 边缘触发，然后逐步封装 Channel、EpollPoller、EventLoop 等模块，形成 Reactor 架构。目前尚未完成完整 Reactor 封装或大规模并发性能测试。
