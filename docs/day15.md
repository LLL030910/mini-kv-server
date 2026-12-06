# Day 15：单线程 Reactor 整体架构与连接生命周期

## 一、Reactor 架构与事件分发

### Q1：Reactor 模式是什么？当前项目的六大核心组件分别负责什么？

**答：** Reactor 是一种事件驱动的 I/O 处理模式。通过 I/O 多路复用等待就绪事件，再将事件分发给对应的处理器，由用户态主动执行 I/O 操作。

| 组件 | 核心职责 |
| --- | --- |
| `EpollPoller` | 封装 `epoll_create1`、`epoll_ctl`、`epoll_wait`，管理 epoll fd |
| `Channel` | 绑定 fd、关注事件、实际就绪事件及对应回调，不拥有 fd |
| `EventLoop` | 等待就绪事件，根据 fd 查找 Channel 并分发事件 |
| `Acceptor` | 管理监听 socket，循环 accept，将新连接交给上层 |
| `TcpConnection` | 管理单个已连接 socket、输入输出缓冲区、读写及关闭流程 |
| `ReactorServer` | 组织网络组件，创建和管理 TcpConnection，分发业务回调并延迟销毁连接 |

这六个类是当前项目的划分方式，并非 Reactor 模式规定的固定类名。`UniqueFd`、`Buffer`、`TcpServer` 等属于辅助组件。

### Q2：监听 socket 和已连接 socket 都监听 EPOLLIN，为什么一个执行 accept，另一个执行 recv？

**答：** 两种 socket 的可读含义不同：监听 socket 可读通常表示 accept 队列中有待接收连接；已连接 socket 可读表示可以进行读取操作，例如读取数据或 EOF。

Acceptor 的监听 Channel 绑定 `Acceptor::handle_read()`；TcpConnection 的 Channel 绑定 `TcpConnection::handle_read()`。EventLoop 只根据 fd 查找 Channel 并调用 `handle_event()`，不需要判断 socket 类型。具体执行 accept 还是 recv，由 Channel 提前绑定的读回调决定。

### Q3：为什么 EventLoop 不直接调用 accept、recv 和 send，也不负责创建、销毁 TcpConnection？

**答：** 为了将通用事件分发与具体网络 I/O、连接生命周期解耦。EventLoop 还可以管理 pipe、eventfd、timerfd 等其他可被 epoll 监听的 fd，并不需要知道 Channel 属于哪种业务对象。

当前 EventLoop 保存非拥有型 `Channel*`，只负责注册、更新、注销和事件分发；ReactorServer 通过 `unique_ptr` 管理 TcpConnection 的生命周期。实际网络 I/O 由 Acceptor 和 TcpConnection 等组件执行。

### Q4：客户端 connect 成功后，为什么服务端 connection_count() 可能仍然为 0？

**答：** TCP 三次握手由内核完成，并不要求服务器应用程序先调用 accept。在正常情况下，已建立且尚未被 accept 的连接会进入监听 socket 的 accept 队列。

只有 EventLoop 处理监听 Channel 的就绪事件，Acceptor 调用 accept，ReactorServer 创建 TcpConnection 并加入 `connections_` 后，`connection_count()` 才会增加。

因此，内核中的 TCP 连接建立与用户态连接对象创建是两个不同的过程。

### Q5：为什么一次 epoll_wait 返回 1 个事件，却可以建立 3 个 TcpConnection？为什么 ET 模式要循环 accept？

**答：** epoll_wait 返回的是就绪事件条目数，而不是 TCP 连接数。一个监听 socket 的 EPOLLIN 事件可以对应 accept 队列中的多个连接。

Acceptor 应在非阻塞模式下循环 accept，直到返回 EAGAIN/EWOULDBLOCK，说明暂时没有更多待接收连接。如果每次只 accept 一次，ET 模式下剩余连接可能一直得不到处理，因为不能保证再次收到通知。

当三个连接都已经进入 accept 队列时，一轮事件处理可能返回 1 个就绪事件、创建 3 个 TcpConnection，并将 accept 队列读空。

### Q6：为什么 Reactor 使用非阻塞 I/O，却允许 epoll_wait(-1) 阻塞？

**答：** 两者的阻塞范围不同。

| 对比 | 阻塞式 recv | 阻塞式 epoll_wait |
| --- | --- | --- |
| 等待对象 | 某个指定 socket | 整个 epoll 监听集合 |
| 等待期间其他 fd 就绪 | 当前线程不能及时处理 | 可以唤醒事件循环 |
| 单线程多连接处理 | 容易被空闲连接阻塞 | 可以统一等待所有连接的就绪事件 |

`epoll_wait(-1)` 在没有就绪事件时可以让线程休眠，避免忙轮询；任意被监听的 fd 产生就绪事件时，线程可以被唤醒。实际 accept、recv、send 使用非阻塞模式，避免事件处理过程中等待某个连接。

**重点：Reactor 并不是消除所有阻塞，而是将阻塞集中在统一的事件等待入口。**

### Q7：如果服务器维护 100 个空闲且已经被 accept 的客户端连接，有多少个 TcpConnection 和 Channel？

**答：** 在当前架构、所有连接均正常且没有其他额外 Channel 的情况下，有 100 个 TcpConnection、101 个 Channel（100 个客户端 Channel 加 1 个监听 Channel）和 1 个 EventLoop 线程。无就绪事件时，服务器线程通常阻塞在 epoll_wait。

## 二、连接所有权与 C++ 移动语义

### Q8：为什么 EventLoop 必须先于 Acceptor 和 TcpConnection 构造，并且最后析构？

**答：** Acceptor 和 TcpConnection 持有 EventLoop 的引用，在注册、注销 Channel 时需要访问 EventLoop。因此 EventLoop 的生命周期必须覆盖这些对象的生命周期。

C++ 成员按照声明顺序构造，按照声明顺序的逆序析构，与初始化列表的书写顺序无关。当前 ReactorServer 将 `loop_` 声明在依赖它的成员之前，并确保先清理连接，再销毁 EventLoop。

### Q9：为什么新连接回调传递 UniqueFd，而不是直接传递 int？为什么需要 std::move？

**答：** int 只能表示描述符数值，不能通过类型表达所有权。UniqueFd 是独占式 RAII 资源管理对象，禁止拷贝，允许移动，可以明确表示由谁负责关闭 fd。

当前按值传递 UniqueFd 时，具名变量 `fd` 是左值，需要通过 `std::move(fd)` 使表达式成为将亡值，从而调用移动构造函数并转移所有权。原 UniqueFd 被置为 -1，最终由 TcpConnection 的 `fd_` 持有客户端 socket。

### Q10：std::move 本身会移动资源吗？按值传递与右值引用传递有什么区别？

**答：** std::move 本身只是值类别转换，不会直接移动资源。真正的移动发生在后续移动构造或移动赋值时。

- `void f(UniqueFd fd)`：以 `f(std::move(x))` 调用时，会构造新的形参对象并转移所有权。
- `void f(UniqueFd&& fd)`：以相同方式调用时，只绑定引用，不构造新对象，也不会自动转移所有权。

右值引用形参虽然类型是右值引用，但具名表达式 `fd` 仍然是左值；需要再次使用 std::move 才能继续移动。

### Q11：为什么创建一个 TcpConnection 时可能发生多次 UniqueFd 移动构造？这些析构会关闭 socket 吗？

**答：** 当前调用链有多个按值传参边界，例如 `std::function::operator()`、Lambda 形参、`handle_new_connection()` 形参、TcpConnection 构造函数形参及其 `fd_` 成员初始化。每个需要构造新 UniqueFd 的边界都可能发生移动构造。具体次数取决于接口和实现，返回值优化也可能影响次数。

每次移动都将原 UniqueFd 的 fd 置为 -1，因此被移动对象的析构不会关闭实际 socket。移动的是描述符所有权，不是内核 socket，也没有创建新的 fd。

### Q12：为什么 unique_ptr 可以存入容器，而 TcpConnection 本身禁止拷贝和移动？

**答：** unique_ptr 的移动只转移其保存的指针和所有权，不移动指向的 TcpConnection 对象。

`connections_.emplace(id, std::move(conn))` 成功后，原 unique_ptr 为空，容器中的 unique_ptr 接管原地址上的对象。此后应通过容器元素访问连接，而不能继续解引用原 conn。

TcpConnection 的 Channel 是成员对象，EventLoop 保存其地址，回调还可能捕获 TcpConnection 的 this 指针。禁止移动 TcpConnection 可以避免这些地址因对象搬迁而失效。

### Q13：vector<unique_ptr<TcpConnection>> 扩容时，移动的是谁？哪些地址会失效？

**答：** vector 扩容时，在新分配的内存中移动构造的是 unique_ptr 元素，而不是 TcpConnection，也不是对已经存在的对象进行移动赋值。

| 对象或地址 | 扩容后是否失效 |
| --- | --- |
| vector 迭代器 | 是 |
| 指向 vector 元素的引用或指针 | 是 |
| `unique_ptr.get()` 返回的 TcpConnection* | 否 |
| TcpConnection 内部 Channel 的地址 | 否 |
| Channel 回调捕获的 TcpConnection::this | 否 |

以上以实际发生重新分配、且未销毁对应连接对象为前提。移动资源管理者不等于移动被管理资源。

### Q14：为什么给每个 TcpConnection 设置 MessageCallback 时应该拷贝，而不是 std::move？

**答：** ReactorServer 需要保留统一的业务回调，以便为之后建立的每个连接设置回调。

如果第一次设置就使用 `std::move(message_callback_)`，服务器中的 std::function 会进入有效但未指定的被移动状态，不能保证后续仍有有效回调。常见实现中可能为空，导致后续客户端能建立连接、发送数据，却没有业务响应。

## 三、连接关闭、延迟销毁与资源回收

### Q15：客户端调用 UniqueFd::reset()，服务器如何感知连接关闭？

**答：** reset 关闭客户端 fd，并将其置为 -1。对于正常 TCP 连接，在没有其他 fd 引用同一 socket、没有特殊关闭行为等条件下，内核通常向对端发送 FIN。

服务器端即使只监听 EPOLLIN，也可以通过 recv 返回 0 检测 EOF；如果还有未读取数据，则先读出数据，再返回 0。EPOLLRDHUP 也可以用来检测对端关闭写端，但不是当前设计检测 EOF 的必要条件。

仅凭 recv 返回 0，无法区分客户端调用的是 close 还是 shutdown(SHUT_WR)。异常关闭可能表现为 EPOLLERR、ECONNRESET 等，而不一定是正常 EOF。

### Q16：为什么收到 EOF 后不能总是立即关闭服务端 socket？

**答：** EOF 仅表示对端不再发送数据，不代表对端不能继续接收响应。例如客户端调用 shutdown(SHUT_WR) 后仍然可以读取服务端响应。

TcpConnection 应记录 `peer_eof_`，处理已经收到的完整请求，并继续发送 `output_buffer_` 中尚未交给内核的数据。待输出缓冲区清空后，再关闭连接。否则可能丢失尚未发送的响应。

### Q17：为什么关闭连接时必须先注销 Channel，再关闭 fd，最后延迟销毁 TcpConnection？

**答：** 三个操作分别处理不同层面的资源。

1. `stop()`：从 epoll 监听集合和 EventLoop 的 Channel 映射中注销该连接，避免继续分发其事件。
2. `fd_.reset()`：关闭 socket fd，将 UniqueFd 置为 -1，避免重复关闭。
3. CloseCallback：将连接 ID 加入 `pending_remove_`，等本轮事件分发结束后再从 `connections_` 中 erase，释放 C++ 对象。

若先 close 再执行 epoll_ctl(DEL)，原 fd 可能已经无效，甚至被复用。Linux 在相关 open file description 的最后一个引用关闭时会自动移除对应的 epoll 注册，但不会自动清理用户态的 Channel 映射，因此不能省略用户态生命周期管理。

**重点：先解除监听关系，再释放 fd，最后安全销毁用户态对象。**

### Q18：为什么不能在 CloseCallback 中直接 connections_.erase(id)？

**答：** 因为关闭回调可能正在 Channel 的事件处理调用栈中执行：

```text
EventLoop::loop_once()
  -> Channel::handle_event()
    -> TcpConnection::handle_read()
      -> TcpConnection::handle_close()
        -> CloseCallback
```

若直接 erase，unique_ptr 会销毁 TcpConnection 及其成员 Channel。回调返回后，`Channel::handle_event()` 可能继续访问 `revents_` 或写回调，造成 Use-After-Free（释放后使用）。

因此 CloseCallback 只记录待删除 ID；`ReactorServer::loop_once()` 在 `EventLoop::loop_once()` 完成本批事件分发后，调用 `remove_closed_connections()` 统一销毁对象。

### Q19：为什么用独立 connection_id 管理连接，而不直接使用 fd？

**答：** fd 是进程内可复用的整数标识，旧连接关闭后，新连接可能立即获得相同的 fd。若待删除列表只保存 fd，而新连接已经使用该 fd，就可能误删新连接。

使用单调递增的独立连接 ID，可以区分旧连接和新连接的对象身份，避免延迟删除时发生容器键冲突。

但连接 ID 只解决 ReactorServer 容器层面的身份问题。如果 EventLoop 仍然仅根据 fd 分发 epoll 返回的旧事件，仍可能出现 fd 复用导致的错误分发。已返回用户态的事件数组不会因 epoll_ctl(DEL) 自动清除；完整解决这类问题还需要事件身份或代数校验等机制。

### Q20：为什么不能直接 close(fd_.get())？应该使用什么？

**答：** `get()` 仅返回描述符数值，不会解除 UniqueFd 的所有权。直接 close 后，UniqueFd 仍然保存旧值，后续析构可能再次 close 同一个数值。如果 fd 已被系统复用，就可能误关闭其他资源。

应使用 `fd_.reset()`，由 RAII 对象完成关闭并将内部描述符置为 -1。若确实需要将原始 fd 的所有权交给其他管理者，应使用 release 等显式转移接口（前提是该接口已实现）。

### Q21：连接对象销毁时，内部资源会自动释放吗？Channel 析构等于注销 epoll 吗？

**答：** 从容器 erase 持有 TcpConnection 的 unique_ptr，会自动销毁 TcpConnection，成员按声明顺序的逆序析构，Buffer、Channel、UniqueFd 等成员资源随之回收。

但是，Channel 是非拥有型事件包装对象，其析构不等于注销 epoll。当前 TcpConnection 析构函数调用 stop，确保先解除 Channel 注册，再由成员析构释放其他资源。EventLoop 必须在此期间仍然有效。

### Q22：fd 数量没有增长，是否说明不存在资源泄漏？

**答：** 不能。fd 回收与 C++ 对象回收是不同的事情。

如果每次关闭 socket 并正确 reset，却没有从 `connections_` 中 erase，进程的打开 fd 数量可能保持不变，但关闭后的 TcpConnection、Buffer、回调及容器节点仍然占用内存，形成逻辑上的内存泄漏（无用对象持续滞留）。

fd 复用是描述符数值重新分配，而不是资源泄漏。关闭后的 UniqueFd 应为 -1，不应继续保存旧的有效 fd。

## 四、网络 I/O 与业务层解耦

### Q23：为什么接收数据和处理 KV 命令要分开？MessageCallback 有什么作用？

**答：** TcpConnection 负责通用网络 I/O、缓冲区、连接状态等；MessageCallback 负责应用层业务处理。

通过回调将网络层与业务层解耦后，同一套 Reactor 网络组件原则上可以用于 Echo Server、KV Server 或 HTTP Server。更换业务协议时，主要修改消息解析和业务回调，而不必重写底层事件循环及 TCP I/O。完整 HTTP 服务还可能需要额外的超时、协议状态等机制。

### Q24：TCP 为什么需要 input_buffer？为什么 KV Server 不能直接 retrieve_all？

**答：** TCP 是字节流协议，不提供应用层消息边界。一次 recv 可能得到半条命令、一条命令或多条命令。

当前 KV 协议以换行符 `\n` 作为命令边界。MessageCallback 循环调用 `retrieve_line()`，只消费完整命令；若没有完整行，则返回 nullopt，并保留未完成数据等待后续字节。

Echo 可以直接消费所有已接收的字节；KV Server 如果直接 retrieve_all，就可能丢失不完整命令。反过来，如果已经处理的数据不从 Buffer 中移除，则可能重复处理，并导致 Buffer 增长。

### Q25：收到三条完整命令和半条不完整命令后，Buffer 中还剩什么？若此时收到 EOF 呢？

**答：** 正常处理完成且没有发送错误导致连接提前关闭时，三条完整命令被消费，半条不完整命令仍留在服务端 TcpConnection 的 input_buffer_ 中。

如果此时对端关闭写端，由于 EOF 不是当前协议的命令结束符，不完整命令不会执行。服务器处理完完整请求和待发送响应后关闭连接，剩余不完整数据随 TcpConnection 销毁而丢弃。

### Q26：服务器成功发送响应，一定会产生 EPOLLOUT 事件吗？

**答：** 不一定。当前采用按需监听 EPOLLOUT 的策略。

当没有积压的输出数据时，TcpConnection::send 首先尝试直接发送。如果数据全部被内核发送缓冲区接收，不需要注册 EPOLLOUT。如果出现部分发送或 EAGAIN，将未发送数据加入 output_buffer，并注册 EPOLLOUT；后续可写事件到达时继续发送，直到缓冲区清空后取消写事件监听。

如果原本已有待发送数据，则新响应应追加到 output_buffer，保持发送顺序。send 成功只代表内核接收了相应字节，不代表客户端已经收到这些字节。

### Q27：为什么 send 使用 MSG_NOSIGNAL？

**答：** 向已经关闭或不可写的连接发送数据，某些情况下可能触发 SIGPIPE，默认行为可能终止整个进程。Linux 的 MSG_NOSIGNAL 可以抑制该次 send 产生的 SIGPIPE，但不能消除发送错误。程序仍需处理 EPIPE、ECONNRESET、EINTR、EAGAIN 等返回情况。

## 五、单线程 Reactor 与共享数据

### Q28：为什么不同客户端拥有独立的 MessageCallback，却能共享同一个 KVStore？

**答：** 每个 TcpConnection 拥有独立的回调对象副本，但 Lambda 使用 `[&store]` 引用捕获，所有副本访问的是同一个 KVStore，而不是各自的数据副本。

KVStore 应在 ReactorServer 之前构造，以保证 ReactorServer 及其内部回调先销毁，KVStore 后销毁。客户端连接关闭只销毁对应 TcpConnection，不会销毁共享 KVStore。当前 KVStore 是内存存储，服务器重启后不会自动恢复数据。

### Q29：为什么多个客户端并发访问服务器时，KVStore 不需要 mutex？

**答：** 当前采用单线程 Reactor，多个客户端可以并发发送请求，多个 socket 也可以同时就绪，但所有业务回调均由同一个 EventLoop 线程串行执行，因此没有多个线程同时访问 KVStore 导致的数据竞争。

**区别：多个客户端并发请求，不等于服务端多个线程并行执行业务。**

### Q30：某个客户端的 MessageCallback 调用 sleep(5)，其他客户端会受到什么影响？

**答：** sleep 会阻塞唯一的 EventLoop 线程。在该回调返回之前，其他客户端的事件不能被用户态及时处理。内核仍然可以接收数据或继续发送已经进入内核缓冲区的数据，但新的业务请求和响应会受到延迟。

非阻塞 socket 只能避免相应的 I/O 调用因等待而阻塞，并不能防止业务回调中的 sleep、阻塞磁盘 I/O、锁等待或耗时计算阻塞或占用事件循环。

### Q31：引入线程池后，多个工作线程同时访问 KVStore，需要加锁吗？

**答：** 如果多个线程直接共享当前的 unordered_map，并且存在写操作，就需要同步保护。既要考虑写写冲突，也要考虑读写冲突；纯只读访问在没有其他修改的前提下可以并发。

可以使用 mutex 统一保护读写，或使用 shared_mutex 实现多读单写，也可以采用分片锁或将存储操作交给单独线程串行执行。关键是保证共享数据访问符合线程安全要求，而不是仅保证同一时刻只有一个写线程。

## 六、Linux 系统调用与工程基础

### Q32：为什么同一个客户端 fd 可能连续执行两次 F_GETFL 和 F_SETFL？

**答：** 当前设计中 Acceptor 接收连接后会设置非阻塞，TcpConnection 为保证自身收到的 socket 满足非阻塞要求，也可能再次调用 set_nonblocking。

F_GETFL 读取文件状态标志，F_SETFL 设置状态标志；`flags | O_NONBLOCK` 保留其他标志并开启非阻塞。已经设置过 O_NONBLOCK 时，再执行相同的按位或不会改变该标志，但会产生冗余系统调用。

Linux 的普通 accept 返回的新 socket 不继承监听 socket 的 O_NONBLOCK。可以明确组件间的职责、在已设置非阻塞时跳过 F_SETFL，或使用 accept4 的 SOCK_NONBLOCK（还可配合 SOCK_CLOEXEC）。O_NONBLOCK 与 close-on-exec 是不同属性。

### Q33：为什么 strace 中 epoll_wait 可能耗时很长？Ctrl+C 后出现 EINTR 是什么意思？

**答：** epoll_wait 的耗时包括线程等待就绪事件的时间，不代表业务请求处理耗时。没有事件时休眠属于正常行为。

信号可能中断 epoll_wait，使其返回 -1 并设置 errno 为 EINTR。Ctrl+C 通常产生 SIGINT；在默认处理方式下，进程会被终止，内核回收进程资源，但普通 C++ 析构和应用层清理流程不一定执行（默认 SIGINT 终止不会执行正常的 C++ 栈展开）。这不等同于优雅退出。

### Q34：strace 能看到什么，不能看到什么？

**答：** strace 用于观察系统调用、参数、返回值、错误码、信号等信息，可以分析 epoll、accept、recv、send、close 等内核交互行为。普通用户态 C++ 函数调用，例如 `handle_command()`、`KVStore::set()`、`connections_.erase()`，不会直接作为系统调用出现，需要结合源码或调试器分析。

### Q35：CMake 中 add_executable、target_link_libraries、add_test 有什么区别？

**答：** add_executable 创建可执行文件构建目标，target_link_libraries 配置目标的链接依赖，add_test 将测试命令注册到 CTest。CTest 根据注册信息执行测试，通过退出状态等判断结果；它不会直接理解 C++ 的断言逻辑。定义 NDEBUG 后 assert 会被禁用，因此依赖 assert 的测试需确保断言开启。共享固定端口的测试若并行运行，可能因端口占用失败。

## 七、完整 Reactor 调用链（面试口述）

### Q36：请结合自己的项目，说明一个 TCP 连接从建立、处理 KV 请求到关闭的完整过程。

**答：**

**建立连接：** ReactorServer 启动 Acceptor，将监听 Channel 注册到 EventLoop。客户端完成 TCP 握手后，监听 socket 产生 EPOLLIN，EpollPoller 从 epoll_wait 获取事件，EventLoop 找到对应 Channel 并执行 Acceptor 的读回调。Acceptor 循环 accept 至 EAGAIN，将新 fd 的所有权交给 ReactorServer。ReactorServer 创建 TcpConnection，设置消息和关闭回调，纳入连接容器，并将客户端 Channel 注册到 EventLoop。

**处理请求：** 已连接 socket 收到数据后产生 EPOLLIN。EventLoop 分发事件，TcpConnection 循环 recv，将字节追加到 input_buffer，直到 EAGAIN 或 EOF 等退出条件。MessageCallback 提取完整命令，通过 CommandHandler 访问共享 KVStore，再调用 TcpConnection::send 返回响应。若无法一次发送完，则利用 output_buffer 和 EPOLLOUT 继续发送。

**关闭连接：** 正常情况下，recv 返回 0 表示对端 EOF。处理完整请求和待发送响应后，TcpConnection 注销 Channel、关闭 fd，并触发 CloseCallback 记录连接 ID。ReactorServer 在本轮事件分发结束后删除连接对象，避免回调尚未结束时发生 Use-After-Free。
