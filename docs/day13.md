# Day 13：Reactor 网络层封装——Acceptor 面试重点

## 1. Reactor 的职责划分

### Q1：Acceptor 在 Reactor 模型中有什么作用？

Acceptor 专门负责管理监听 socket、接收新的 TCP 连接，并通过新连接回调将连接 socket 的所有权交给上层。它不负责处理已建立连接的业务数据。

| 组件 | 职责 |
|---|---|
| EpollPoller | 封装 epoll_create1、epoll_ctl、epoll_wait |
| EventLoop | 管理 Channel，等待并分发就绪事件 |
| Channel | 保存 fd、监听事件、就绪事件及对应的回调函数 |
| Acceptor | 管理监听 socket，执行 accept，移交新连接 |
| TcpConnection | 管理已建立连接的生命周期及非阻塞读写 |

监听 socket 的事件分发过程：

```text
监听 socket 就绪（EPOLLIN）
    ↓
EpollPoller 获取就绪事件
    ↓
EventLoop 根据 fd 找到 Channel
    ↓
Channel::handle_event() 调用读回调
    ↓
Acceptor::handle_read() 循环 accept
    ↓
新连接回调接管连接 socket
```

### Q2：为什么 EventLoop 不直接调用 accept、recv 和 send？

EventLoop 的职责是通用事件分发，而不是执行具体的网络操作。它根据就绪事件中的 fd 找到对应的 Channel，再由 Channel 调用已绑定的回调。

- 监听 socket 的 EPOLLIN 由 Acceptor 处理，执行 accept。
- 连接 socket 的 EPOLLIN、EPOLLOUT 由连接对象处理，执行 recv、send。
- timerfd、eventfd 等其他类型的 fd 也可以通过相同机制接入。

这样能够将事件分发、资源管理和业务逻辑解耦，符合单一职责原则与开闭原则。

**注意：EventLoop 仍需要根据 fd 查找 Channel，但不需要知道 fd 对应的是哪种资源，也不需要知道具体执行什么 I/O 操作。**

## 2. TCP 连接建立与 accept

### Q3：监听 socket 与连接 socket 有什么区别？

| 对比项 | 监听 socket（listen_fd） | 连接 socket（connfd） |
|---|---|---|
| 作用 | 监听新连接 | 与特定客户端通信 |
| 创建方式 | socket → bind → listen | 服务端通过 accept 获得 |
| EPOLLIN 含义 | 通常存在可接收的新连接 | 有数据可读或读方向出现 EOF 等状态 |
| 主要操作 | accept | recv、send、shutdown |
| 数量 | 一个监听端点通常对应一个监听 socket | 每个已接收的客户端连接对应一个连接 socket |

accept 不会将监听 socket 转换为连接 socket，而是返回新的 fd，监听 socket 仍可接收其他连接。

### Q4：为什么 socket 和 accept 成功时返回 fd，而 connect 成功时返回 0？

| 系统调用 | 是否分配新 fd | 成功返回值 |
|---|---|---|
| socket | 是 | 新 fd |
| bind | 否 | 0 |
| listen | 否 | 0 |
| connect | 否 | 0 |
| accept | 是 | 新 fd |

connect 使用客户端已经通过 socket 创建的 fd 建立连接，不会再创建一个 fd。accept 从监听 socket 的待接收连接队列中取出一个连接，并返回供服务端应用程序使用的新 fd。

对于非阻塞 connect，返回 -1 且 errno 为 EINPROGRESS 通常表示连接正在建立，应等待就绪后使用 getsockopt(SO_ERROR) 判断连接是否成功。

### Q5：为什么服务端尚未调用 accept，客户端 connect 仍然能够成功？

**TCP 三次握手由内核 TCP 协议栈完成，不依赖服务端应用程序调用 accept，也不依赖 epoll。**

Linux TCP 服务端通常涉及两类队列：

| 队列 | 保存内容 |
|---|---|
| SYN Queue（半连接队列） | 正在进行握手、尚未完成连接建立的请求 |
| Accept Queue（全连接队列） | 已完成握手、等待应用程序 accept 的连接 |

正常情况下，客户端 connect 成功后，服务端内核可以已经建立对应连接，并将其放入全连接队列。服务端应用程序调用 accept 时，只是取出等待接收的连接并获得连接 fd，而不是此时才开始三次握手。

需要区分客户端 connect 成功与服务端收到最后一个 ACK 的具体时刻，两端状态并不要求严格同步。在队列积压等异常情况下，连接建立的行为也可能不同。

### Q6：客户端在服务端 accept 之前发送数据，服务端 accept 后能读取吗？

可以。只要连接已经在服务端内核建立，并且数据已经到达，对应连接的内核接收缓冲区就可以保存这些数据。

- 全连接队列保存待 accept 的连接，而不是业务数据。
- 业务数据保存在各自连接的内核接收缓冲区。
- accept 获取连接 fd，recv 才负责将数据复制到用户空间。

TCP 连接已经双向建立，不能将“尚未 accept”理解为只建立了客户端到服务端的单向连接。

## 3. ET 模式与非阻塞 accept

### Q7：多个客户端同时完成握手，为什么 epoll_wait 可能只返回一个就绪事件？

epoll 监控的是注册的 I/O 对象，而不是新连接的数量。在当前实现中，每个监听 fd 对应一个 epoll 注册项。

多个客户端连接进入同一个监听 socket 的全连接队列时，监听 socket 处于读就绪状态，多个就绪通知可能被合并。因此，一次 epoll_wait 返回的一个 EPOLLIN 事件可以对应多个待 accept 的连接。

**epoll_wait 的返回值是就绪事件条目数，不是待接收连接数量，也不是待处理字节数。**

### Q8：为什么 ET 模式下需要循环 accept，直到 EAGAIN？

ET（Edge Triggered）模式下，不能依赖 fd 持续就绪时反复收到通知。若一次 EPOLLIN 回调只 accept 一个连接，队列中的其他连接可能仍然存在，但未必会再次收到通知，造成连接处理延迟甚至长期得不到处理。

正确处理方式：

- accept 成功：接管新连接并继续接收。
- EINTR：重试。
- EAGAIN / EWOULDBLOCK：当前没有可接收的连接，结束本轮处理。
- 其他错误：根据错误类型进行相应处理，不能一概视为队列为空。

ET 模式中常见的 I/O 处理原则：

| 操作 | 本轮结束条件 |
|---|---|
| accept | EAGAIN / EWOULDBLOCK 或其他需要结束处理的错误 |
| recv | EAGAIN / EWOULDBLOCK、EOF 或不可继续的错误 |
| send | 待发送数据全部写入内核、EAGAIN / EWOULDBLOCK 或不可继续的错误 |

### Q9：为什么监听 socket 必须设置为非阻塞？

当前 Acceptor 会循环 accept。当全连接队列被取空时：

- 非阻塞监听 socket：accept 返回 -1，errno 为 EAGAIN 或 EWOULDBLOCK，事件回调可以结束。
- 阻塞监听 socket：accept 继续等待下一次新连接，导致整个单线程 EventLoop 无法处理其他 Channel 的事件。

即使已经通过 epoll 收到了 EPOLLIN，也应该使用非阻塞 I/O。就绪通知只说明某个时刻满足就绪条件，并不保证后续每一次 I/O 都不会阻塞。

### Q10：accept 返回的新 socket 会继承监听 socket 的 O_NONBLOCK 吗？accept4 有什么区别？

在 Linux 中，普通 accept 返回的新 socket 不会继承监听 socket 的 O_NONBLOCK、O_ASYNC 等文件状态标志。因此，监听 socket 和新建立的连接 socket 都需要正确设置非阻塞模式。

- 传统方式：accept 成功后，通过 fcntl(F_GETFL / F_SETFL) 设置 O_NONBLOCK。
- accept4：使用 SOCK_NONBLOCK 和 SOCK_CLOEXEC，在创建新连接 fd 时直接设置对应属性，减少额外的 fcntl 操作，并避免创建 fd 与设置 close-on-exec 之间的竞态窗口。

SOCK_NONBLOCK 控制新连接 socket 是否非阻塞，并不会将原本阻塞的监听 socket 上的 accept4 调用变成非阻塞操作。

## 4. 非阻塞 I/O 与 TCP 数据传输

### Q11：recv 返回 0 和返回 -1、errno 为 EAGAIN 有什么区别？

对于当前 TCP 字节流 socket，假设请求读取的长度大于 0，且未主动关闭本地读方向：

| 返回结果 | 含义 |
|---|---|
| n > 0 | 成功读取 n 字节 |
| n == 0 | 读到 EOF，通常是对端正常关闭写方向且已有数据已读完 |
| n == -1，EAGAIN / EWOULDBLOCK | 当前没有可读取的数据，尚未读到 EOF |
| n == -1，EINTR | 系统调用被信号中断 |
| n == -1，ECONNRESET | 连接被重置 |

**EAGAIN 表示暂时读不到数据，EOF 表示该连接的读方向已经到达字节流末尾。** 对端半关闭写方向时，另一方向仍可能继续通信。

阻塞 socket 在读到 EOF 时也会立即返回 0。errno 只应在系统调用报告失败时解释，并应在其他函数可能修改它之前保存。

### Q12：send 成功后，为什么对端 recv 仍可能返回 EAGAIN？

send 成功只说明相应字节已经被本地协议栈接受，不代表数据已到达对端接收缓冲区，更不代表对端应用程序已经处理。

```text
发送端用户空间 → 本地内核发送缓冲区 → TCP 网络传输
    → 对端内核接收缓冲区 → 对端应用程序 recv
```

- send 返回正数：本地内核接受了相应字节。
- TCP ACK：对端 TCP 协议栈确认接收了相应字节。
- recv 返回正数：对端应用程序已经读取相应字节。

TCP 是字节流协议，没有应用层消息边界。即使 poll/epoll 报告可读，也不代表一条完整消息已经到达。发送和接收都需要考虑短写、短读以及非阻塞情况下的 EAGAIN。

## 5. RAII、移动语义与 fd 复用

### Q13：为什么新连接回调使用 UniqueFd，而不是直接传递 int？

Acceptor 接收新连接后，需要将 socket 的所有权明确交给上层。使用 UniqueFd 可以表达所有权转移，避免遗漏 close，并使异常发生时资源能够自动释放。

```cpp
using NewConnectionCallback = std::function<void(UniqueFd)>;
```

通过 std::move 将 UniqueFd 移交给回调，回调再将其移动到长期存活的连接对象或容器。移动后的源对象不再拥有 fd（本项目中置为 -1）。

- 未设置回调：局部 UniqueFd 在本轮循环结束时析构并关闭连接。
- 回调接管但未继续保存：回调参数的 UniqueFd 在调用结束时释放连接。
- 回调继续移动到容器或连接对象：最终由新的所有者负责关闭。
- 只保存 fd.get() 返回的整数：没有转移所有权，原所有者析构后该整数可能失效或被复用。

多个移动构造不代表创建了多个 socket，只是同一个 fd 的所有权发生转移。

### Q14：为什么 return UniqueFd(fd.get()) 是错误的，而 return fd 是正确的？

假设局部 UniqueFd 已经拥有某个 socket：

```cpp
return fd;                  // 正确：NRVO 或隐式移动
return std::move(fd);       // 可行，但通常不推荐，可能阻止 NRVO
return UniqueFd(fd.get()); // 错误：重新建立同一个 fd 的所有权
```

错误写法调用 UniqueFd(int) 带参构造函数，让两个对象认为自己拥有同一个 fd。函数退出时原局部对象析构并关闭 fd，返回对象虽然仍保存原来的整数，却已经失去对应资源。

可能后果：

1. 使用该 fd 时收到 EBADF。
2. 原 TCP 连接被提前关闭，对端可能读到 EOF（recv 返回 0），或在异常关闭时遇到连接重置。
3. fd 被操作系统重新分配后，错误的所有者可能读写或关闭另一个资源。

禁止拷贝构造只能阻止 UniqueFd 对象之间的拷贝，不能阻止程序员使用同一个 int 再次构造 UniqueFd。

**get() 返回的是借用的资源句柄，不是所有权；std::move 配合移动构造或移动赋值才会转移 UniqueFd 的所有权。RAII 保证按既定所有权释放资源，但不能保证程序员建立的所有权关系一定正确。**

### Q15：为什么 fd != -1 或 fcntl(fd, F_GETFD) 成功仍不能证明 fd 对应原来的 socket？

fd 本质上是进程文件描述符表中的索引。close 后，该整数可以被操作系统重新分配给其他文件或 socket。

- fd != -1：只说明变量没有保存约定的无效值。
- fcntl(fd, F_GETFD) 成功：只说明当前该 fd 有效，并不能证明它仍指向原来的资源。

fd 复用是网络库中资源管理、事件分发和连接生命周期管理需要重点考虑的问题。

### Q16：F_GETFD 和 F_GETFL 有什么区别？

| 操作 | 含义 | 典型标志 |
|---|---|---|
| F_GETFD / F_SETFD | 文件描述符标志 | FD_CLOEXEC |
| F_GETFL / F_SETFL | 文件访问模式和文件状态标志 | O_NONBLOCK、O_APPEND |

F_GETFD 返回 0 是合法结果，表示没有设置相应描述符标志，不代表 fd 无效。

检查 O_NONBLOCK 时必须先检查 fcntl 是否返回 -1，再检查按位与结果。否则 -1 & O_NONBLOCK 也可能是非零值，造成错误判断。

## 6. Channel 生命周期与 epoll 注册关系

### Q18：为什么 Acceptor 拥有监听 socket，而 Channel 不拥有 socket？

在本项目中，Acceptor 通过 TcpServer 中的 UniqueFd 间接拥有监听 socket；Channel 仅保存 fd 整数和事件回调，不负责 close。

```text
Acceptor
├── TcpServer → UniqueFd → 拥有监听 fd
└── Channel → 借用监听 fd，管理事件与回调

EventLoop → 保存非拥有的 Channel* 映射
```

将资源所有权与事件注册关系解耦，可以避免 Channel 和 UniqueFd 重复关闭同一个 fd，也允许在不关闭 socket 的情况下注销和重新注册 Channel。

EventLoop 不拥有 Acceptor 和 Channel，因此必须保证 EventLoop 的生命周期长于使用它的 Acceptor，并在 Channel 被销毁之前清理注册关系。

### Q19：epoll_ctl(DEL)、channels_.erase 和 close 有什么区别？

| 操作 | 内核 epoll 注册项 | 用户态 fd → Channel 映射 | socket |
|---|---|---|---|
| epoll_ctl(EPOLL_CTL_DEL) | 移除 | 不变 | 不关闭 |
| channels_.erase(fd) | 不变 | 移除 | 不关闭 |
| close(fd) | 最后一个引用同一打开文件描述的 fd 关闭后，相关注册项自动移除 | 不变 | 当前 fd 失效 |
| EventLoop::remove_channel | 移除 | 移除 | 不关闭 |

存在 dup 等其他 fd 引用时，关闭某一个 fd 并不保证内核立即移除相关 epoll 注册项。

内核不会维护用户态的 C++ 容器。即使 close 已经导致内核删除注册项，EventLoop 中的 channels_ 仍可能保存旧指针。

### Q20：为什么必须先注销 Channel，再销毁 Channel，最后关闭 fd？

当前项目采用的清理顺序：

```text
EventLoop::remove_channel
    → 清除内核 epoll 注册项与用户态映射
    → 销毁 Channel
    → UniqueFd 析构，关闭 socket
```

如果直接销毁 Channel，channels_ 中可能留下悬垂指针；如果先 close，之后再通过旧 fd 执行 EPOLL_CTL_DEL 可能失败，而且 fd 可能被复用。

此外，已经由 epoll_wait 返回到用户态事件数组中的事件，不会因为 DEL 或 close 自动消失。即使当前不再监听，也需要妥善管理旧事件与对象生命周期，避免访问已销毁对象或误分发给复用 fd 的新对象。

**不能在 Channel 自己的 handle_event 仍然执行时直接销毁该对象。** 在当前单线程实现中，应在回调完成后再执行相应的销毁操作。

### Q21：为什么 Acceptor 析构函数需要主动注销 Channel？

UniqueFd 只负责 fd 的释放，并不会清理 EventLoop 的用户态映射。Acceptor 析构时应先解除注册关系，然后再由成员对象的析构完成资源释放。

析构函数通常是 noexcept。如果清理函数可能抛出异常，需要设计明确的异常处理策略；异常逃出 noexcept 析构函数会导致 std::terminate，也不能简单吞掉异常后留下悬垂指针。

### Q22：为什么 Acceptor stop 后客户端仍然能够 connect？重新 start 时 ET 会通知吗？

需要区分 TCP 监听状态与 Reactor 事件监听状态。

本项目的 stop 只注销并销毁监听 Channel，不关闭监听 socket，因此内核仍处于 LISTEN 状态，可以完成 TCP 握手并将新连接放入全连接队列。若长时间不 accept，队列容量有限，后续连接建立可能受到影响。

重新 start 时通过 EPOLL_CTL_ADD 注册原监听 fd。epoll 注册时会检查当前就绪状态，如果全连接队列非空，即使使用 ET 模式也可以报告 EPOLLIN，不要求注册后再有新的客户端连接到达。

**停止 epoll 监听不等于停止 TCP 监听。ET 模式也不意味着只有注册之后发生新的状态变化才能获得通知。**

## 7. 单线程 Reactor 的性能瓶颈

### Q23：如果某个新连接回调执行 5 秒，其他客户端的事件能立即处理吗？

不能。同一个单线程 EventLoop 中，Channel 的回调串行执行。某个回调耗时过长，会推迟其他就绪事件的分发。

但内核 TCP 协议栈仍然可以接收其他客户端的数据，并将数据保存在各自连接的接收缓冲区。若应用程序长时间不读取，接收缓冲区逐渐积压，TCP 流量控制可能限制对端继续发送。

**非阻塞 I/O 不等于整个应用程序不会阻塞。** 耗时计算、阻塞式磁盘 I/O、锁等待等操作都可能拖慢单线程事件循环。事件循环应避免执行耗时任务，必要时将其交给其他工作线程处理，并注意线程间的任务交接与资源同步。
