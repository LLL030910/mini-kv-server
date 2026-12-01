# 基于 epoll ET 的单线程非阻塞 KV Server

## 1. LT 与 ET 触发机制

### 1.1 为什么学习 ET？

Day 9 已经使用 epoll LT 实现了单线程、多连接、非阻塞 KV Server，包括动态事件注册、输入输出缓冲区、TCP 半关闭和非阻塞发送恢复。

Day 9 的 `handle_read()` 每次处理读事件时只进行一次成功的 recv。如果内核接收缓冲区还有数据，依靠 LT 的后续就绪通知继续读取。Day 10 在此基础上改用 ET，并在一次读事件处理中循环读取当前可用数据。

本次保留 `test_epoll_server.cpp` 作为 LT 版本，新增 `test_epoll_et_server.cpp` 作为 ET 版本。两者复用 TcpServer、Client、Buffer、KVStore、CommandHandler 等基础模块，应用层协议保持不变。

### 1.2 LT 水平触发（Level Triggered）

LT 是 epoll 的默认触发模式。只要被监控对象仍然满足所监听的就绪条件，后续 epoll_wait 就可以继续报告该事件。

例如，Socket 接收缓冲区中有 10 字节数据，第一次收到 EPOLLIN 后只读取 5 字节，剩余数据仍然可读，下一次 epoll_wait 可以继续返回 EPOLLIN。

### 1.3 ET 边缘触发（Edge Triggered）

ET 通过在注册事件掩码中加入 `EPOLLET` 启用。它不会仅因为已有数据尚未读完，就保证后续 epoll_wait 再次报告该事件。

如果一次 EPOLLIN 通知后只读取部分数据，剩余数据可能仍在内核接收缓冲区中，而事件循环已经进入下一次等待。如果没有新的通知，剩余数据就可能长期得不到处理。

```mermaid
flowchart TD
    A[发送 HelloWorld：10 字节] --> B[第一次 epoll_wait：EPOLLIN]
    B --> C[recv 读取 Hello：5 字节]
    C --> D[内核仍有 World：5 字节]
    D --> E[LT：第二次 epoll_wait 返回 EPOLLIN]
    D --> F[ET：第二次 epoll_wait 可能超时]
    E --> G[recv 仍可读取 World]
    F --> G
```

需要注意：将 ET 理解为“从不可读变为可读时通知”有助于入门，但不能认为只有接收缓冲区从空变为非空时才会产生通知。新数据到达、注册或修改监控项等也可能导致就绪通知，多个事件还可能合并。应用程序不能依赖这些额外通知来处理之前未读尽的数据。

**epoll_wait 返回的是就绪事件通知，而不是对内核接收缓冲区中数据数量的直接查询。ET 模式下没有新的通知，并不代表没有数据可读。**

### 1.4 LT 与 ET 的区别

| 对比项 | LT | ET |
| --- | --- | --- |
| 注册读事件 | EPOLLIN | EPOLLIN \| EPOLLET |
| 是否为默认模式 | 是 | 否 |
| 已有数据未读完 | 可以继续收到通知 | 不保证再次通知 |
| 常见读取策略 | 单次读取或循环读取 | 通常循环读取到 EAGAIN、EOF 或错误 |
| 非阻塞 I/O | 推荐 | 常规循环读写实现需要配合 |
| 是否需要重新注册才能收到下一次通知 | 否 | 否 |
| 编程复杂度 | 相对较低 | 相对较高 |
| 单连接处理公平性 | 取决于调度策略 | 循环处理不受限时可能导致其他连接饥饿 |

ET 不一定比 LT 快。LT 同样可以循环读取、批量处理和发送数据，实际性能取决于事件处理策略、连接数、活跃连接比例、系统调用次数及负载等因素。

## 2. ET 与非阻塞 I/O

### 2.1 为什么通常需要循环 accept、recv 和 send？

一次监听 Socket 的 EPOLLIN 可能对应多个等待 accept 的连接；一次客户端 Socket 的 EPOLLIN 可能对应大量数据；一次 EPOLLOUT 也可能允许发送多批数据。

| 操作 | 持续处理条件 | 本轮正常结束条件 |
| --- | --- | --- |
| accept | 成功接收连接 | EAGAIN / EWOULDBLOCK |
| recv | n > 0，处理数据后继续 | EAGAIN / EWOULDBLOCK，或 EOF |
| send | n > 0，移除已发送数据后继续 | output_buffer 为空，或 EAGAIN / EWOULDBLOCK |

三个操作遇到 EINTR 时可以重试；遇到其他错误时，按照具体错误和连接状态处理。

### 2.2 为什么 ET 要配合非阻塞 Socket？

假设收到 EPOLLIN 后循环 recv，第一次读取 4 字节，第二次读取剩余数据，第三次调用时已经没有数据，但对端仍然保持连接。

- 阻塞 Socket：第三次 recv 可能一直等待新数据，导致整个单线程事件循环阻塞。
- 非阻塞 Socket：第三次 recv 返回 -1，errno 为 EAGAIN 或 EWOULDBLOCK，应用程序可以结束本轮读取并处理其他连接。

监听 Socket 也需要设置为非阻塞，否则循环 accept 在处理完等待队列中的连接后可能阻塞。Linux 上 accept 得到的新 Socket 不会自动继承监听 Socket 的 O_NONBLOCK，本项目显式调用 set_nonblocking 设置客户端 Socket。

`EPOLLET` 与 `O_NONBLOCK` 是两个独立的设置：前者控制 epoll 的通知方式，后者控制 I/O 调用在暂时无法完成时的行为。注册 EPOLLET 不会自动将 Socket 设置为非阻塞。

### 2.3 recv 返回值与处理策略

| 返回结果 | 含义 | 本项目的 handle_read 处理 |
| --- | --- | --- |
| n > 0 | 实际读取了 n 字节 | process_input，继续 recv |
| n == 0 | 读到 EOF | 设置 peer_eof = true，返回 true |
| -1，EINTR | 系统调用被信号中断 | continue，重试 |
| -1，EAGAIN / EWOULDBLOCK | 当前读取操作会阻塞 | return true，等待后续通知 |
| -1，其他不可恢复错误 | 读取失败 | return false，清理连接 |

`handle_read()` 返回 true 不代表两个通信方向都正常，只表示没有发生需要立即销毁连接的读错误。EOF 和 EAGAIN 都返回 true，但前者需要额外设置 peer_eof。

recv 返回值小于请求长度称为短读。在 Linux 流式 fd 的特定条件下，可以利用短读判断当前可读数据已经耗尽，但这不是适用于所有类型 fd 和所有 I/O 场景的通用规则。本项目采用更直观的策略：继续 recv，直到 EAGAIN、EOF 或不可恢复错误。

遇到 EAGAIN 不能直接 continue，否则当前没有数据时会不断重复调用 recv，形成忙轮询，浪费 CPU。

## 3. socketpair 基础实验

实验文件：`tests/test_epoll_et.cpp`。使用 `socketpair(AF_UNIX, SOCK_STREAM, 0, fds)` 创建一对本地流式 Socket，通过 UniqueFd 管理 sender、receiver 和 epfd，将 receiver 设置为非阻塞。

### 3.1 LT 与 ET 部分读取对照实验

实验函数：`test_et_partial_read()`、`test_lt_partial_read()`。

两组实验除了注册事件掩码不同，其余流程一致：sender 发送 HelloWorld，receiver 第一次只读取 Hello，再调用 epoll_wait，最后主动读取 World 并继续读取至 EAGAIN。

| 操作 | LT | ET |
| --- | --- | --- |
| 注册事件 | EPOLLIN | EPOLLIN \| EPOLLET |
| 发送 HelloWorld | 10 字节 | 10 字节 |
| 第一次 epoll_wait | 1 | 1 |
| 第一次 recv | Hello，5 字节 | Hello，5 字节 |
| 第二次 epoll_wait（timeout = 1000 ms） | 1 | 0 |
| 第二次 recv | World，5 字节 | World，5 字节 |
| 第三次 recv | -1，EAGAIN | -1，EAGAIN |

根据实际运行结果，两个函数均正常结束，没有出现断言失败（断言启用是该验证成立的前提）。ET 实验中的第二次 epoll_wait 使用有限超时，避免没有新通知时无限等待。

关键结论：ET 的第二次 epoll_wait 返回 0 后，直接调用 recv 仍然读取到了 World，证明没有事件通知和没有可读数据是不同的概念。

### 3.2 ET 循环读取实验

实验函数：`test_et_drain_read()`，辅助函数 `drain_read(int fd)`。

receiver 每次最多读取 4 字节，将成功读取的数据按实际长度追加到 std::string，循环至 EAGAIN 或 EOF。第一次数据全部读取完毕后，再次等待确认没有新事件，然后 sender 发送 ABCDE，验证可以重新获得 EPOLLIN。

实际输出节选：

```text
read 4 bytes : Hell
read 4 bytes : oWor
read 2 bytes : ld
read 4 bytes : ABCD
read 1 bytes : E
```

两轮分别读取到完整的 HelloWorld 和 ABCDE，实验中的 epoll_wait 和内容断言均未报告失败。正常结束时 sender 仍然打开，因此按实验条件应通过 EAGAIN 退出读取循环；原始日志没有单独打印 errno。

### 3.3 实验代码中的注意事项

系统调用创建资源成功后，再将 fd 交给 UniqueFd。RAII 负责资源的生命周期管理，不能替代 socketpair、epoll_create1、epoll_ctl 等系统调用的错误检查。send 也应检查返回值，较一般的发送逻辑还应处理部分发送和 EINTR。

recv 不会自动在数据末尾添加 `\0`。构造字符串或追加数据时应显式指定长度，如 `std::string(buf, n)` 或 `received.append(buf, n)`（仅在 n > 0 时使用），避免越界读取，并正确处理二进制数据。

`epoll_wait` 返回 1 只表示一个事件项就绪；还应检查事件位与关联 fd，确认返回的是预期 Socket 的 EPOLLIN。

## 4. ET Server 的改造与动态事件管理

### 4.1 从 LT 到 ET 的核心修改

| 修改位置 | Day 9（LT） | Day 10（ET） |
| --- | --- | --- |
| main：注册监听 Socket | EPOLLIN | EPOLLIN \| EPOLLET |
| handle_accept：注册客户端 Socket | EPOLLIN | EPOLLIN \| EPOLLET |
| Client.registered_events 初始注册值 | EPOLLIN | EPOLLIN \| EPOLLET |
| handle_read：recv 成功 | process_input 后 return true | process_input 后 continue |
| desired_events：初始事件掩码 | 0 | EPOLLET |

Day 9 的 handle_accept 已经循环 accept 到 EAGAIN，handle_write 已经循环 send 到 output_buffer 为空或 EAGAIN，因此无需修改它们的核心循环。Client、Buffer、KVStore、CommandHandler 等继续复用。

### 4.2 为什么 MOD 时也必须保留 EPOLLET？

`EPOLL_CTL_MOD` 替换原有的事件掩码和关联数据，而不是在原来的掩码上追加事件。如果 ADD 时设置 EPOLLET，但 MOD 时忘记携带 EPOLLET，该注册项就会恢复 LT 模式。

因此 `desired_events()` 以 EPOLLET 为初始掩码，再根据 peer_eof 和 output_buffer 状态添加 EPOLLIN、EPOLLOUT。

| peer_eof | output_buffer | 期望事件 / 操作 |
| --- | --- | --- |
| false | 空 | EPOLLIN \| EPOLLET |
| false | 非空 | EPOLLIN \| EPOLLOUT \| EPOLLET |
| true | 非空 | EPOLLOUT \| EPOLLET |
| true | 空 | 直接关闭连接，不再 MOD |

`registered_events` 保存内核已经注册的事件掩码。只有期望事件与已注册事件不一致时，`update_events()` 才执行 MOD，并在成功后更新 registered_events，减少不必要的系统调用。

### 4.3 EPOLLIN、EPOLLOUT、EPOLLET 与 EPOLLONESHOT

| 标志 | 类别 | 含义 |
| --- | --- | --- |
| EPOLLIN | 就绪事件位 | 可执行读取操作，包括读取 EOF；监听 Socket 上可表示待接收连接 |
| EPOLLOUT | 就绪事件位 | Socket 满足可写条件，不保证一次 send 能发完全部数据 |
| EPOLLET | 通知模式标志 | 使用边缘触发方式 |
| EPOLLERR / EPOLLHUP | 错误、挂断事件位 | 即使没有显式注册，也可能被报告 |
| EPOLLRDHUP | 半关闭相关事件位 | 流式 Socket 对端关闭连接或关闭发送方向，需要显式注册 |

EPOLLET 在 Linux 事件掩码中占据最高位（0x80000000），与 EPOLLIN（0x1）、EPOLLOUT（0x4）可以按位组合。本项目使用 std::uint32_t 保存事件掩码。

EPOLLET 是注册时的模式设置，不是读写就绪事件，不能通过返回的事件是否包含 EPOLLET 判断是否调用 recv。实际 strace 中 ADD 和 MOD 携带 EPOLLET，但 epoll_wait 返回的是 EPOLLIN 或 EPOLLOUT。

**ET 不是一次性触发。** 普通 ET 注册在通知后仍然有效；下一次满足通知条件时仍然可以收到事件，不需要每次 MOD 重新激活。EPOLLONESHOT 才需要显式重新激活。两种标志可以组合使用，本项目目前只使用 EPOLLET，不使用 EPOLLONESHOT 或 EPOLLRDHUP。

EPOLLIN 和 EPOLLOUT 可以同时出现，事件循环应使用两个独立的 if 分别判断，而不是 if-else if。本项目先读后写，因而同一轮新生成的响应也可以加入本轮发送。

## 5. EAGAIN、EOF 与 TCP 半关闭

### 5.1 recv 返回 EAGAIN 是否意味着接收缓冲区没有数据？

对于本项目使用的普通非阻塞 TCP 流式 Socket，recv 的长度参数大于 0、flags 为 0，若 recv 返回 -1 且 errno 为 EAGAIN / EWOULDBLOCK，表示当前没有可供本次调用读取的数据，继续等待才可能读到数据。

这里指的是内核 Socket 接收缓冲区中的可读数据，不是应用层的 `Client::input_buffer`。不能由 EAGAIN 推断网络中没有在途数据，也不能推断对端已经关闭连接。

例如，客户端仅发送 PIN，服务器第一次 recv 返回 3，第二次返回 EAGAIN：

| 位置 | 当前状态 |
| --- | --- |
| 内核接收缓冲区 | 暂无可读数据 |
| client.input_buffer | PIN，等待剩余命令字符及换行符 |
| client.output_buffer | 没有因这条不完整命令产生新的响应 |

后续客户端发送 G 和换行符时，Buffer 可以拼接并解析出完整的 PING 命令。

### 5.2 epoll_wait 返回 0、recv 返回 EAGAIN、recv 返回 0 的区别

| 情况 | 含义 | 是否可能仍有可读数据 | 后续能否收到新数据 |
| --- | --- | --- | --- |
| epoll_wait 返回 0 | 等待超时，没有返回就绪通知 | ET 下可能有 | 可能 |
| recv 返回 -1，errno 为 EAGAIN | 当前读取操作会阻塞 | 当前没有可供普通 recv 读取的数据 | 可能 |
| recv 返回 0（请求长度大于 0） | 读到 EOF | 正常关闭前的可读数据已读尽 | 该通信方向不会再收到新数据 |

三个结果来自不同的系统调用或不同的返回值，不能混淆。errno 只在系统调用返回失败时用于判断错误，不能将 EPOLLIN、EPOLLERR 等事件位与 errno 进行比较。

### 5.3 recv 返回 0 是否说明客户端进程退出？

不一定。在正常 TCP 通信且本地没有主动关闭接收方向的前提下，recv 返回 0 表示对端已经有序关闭发送方向，并且之前发送的数据已被本地应用程序读尽。

| 客户端行为 | 服务端能否读到 EOF | 客户端是否必须退出 |
| --- | --- | --- |
| 进程正常退出，最后一个 Socket 引用释放并有序关闭 | 可以 | 是 |
| 调用 close(fd)，最后一个 Socket 引用释放并有序关闭 | 可以 | 否 |
| 调用 shutdown(fd, SHUT_WR) | 可以 | 否，仍可接收响应 |
| 异常断开 / RST | 不一定，可能是 ECONNRESET 等错误 | 不一定 |

本次 large pipeline 测试使用 Python 的 `with socket.create_connection(...) as sock`。客户端收到全部响应后离开 with 作用域，Socket 自动关闭。随后服务端 strace 出现 recvfrom 返回 0。因此该实验中的 EOF 确实与客户端完成测试有关，但直接原因是 Socket 有序关闭，而不是 Python 进程退出本身。

之前的半关闭测试则调用 shutdown(SHUT_WR)，此时客户端仍然运行并等待服务端响应，服务端同样可以读到 EOF。

### 5.4 读到 EOF 后是否需要主动关闭接收方向？

不需要。对端调用 shutdown(SHUT_WR) 后，其发送方向已经关闭；对于 TCP，FIN 由内核协议栈处理，服务端 recv 返回 0 只是应用程序感知这一结果，并不负责执行半关闭操作。

| 操作 | 作用 |
| --- | --- |
| 客户端 shutdown(SHUT_WR) | 主动关闭客户端发送方向，仍可读取响应 |
| 服务端 recv 返回 0 | 确认对端发送方向已关闭且数据已读尽 |
| 服务端 shutdown(SHUT_RD) | 主动关闭本地接收方向，收到 EOF 后通常不需要再调用 |
| 服务端 shutdown(SHUT_WR) | 主动关闭本地发送方向 |
| close(fd) | 释放 fd；最后一个相关引用释放后 Socket 关闭 |

本项目通过 peer_eof 记录读方向结束，取消 EPOLLIN。如果 output_buffer 还有待发送数据，则继续监听 EPOLLOUT，尝试发送剩余响应。只有 peer_eof 为 true 且 output_buffer 为空时，才执行正常的连接清理（不可恢复错误另行处理）。

```mermaid
flowchart TD
    A[recv 返回 0] --> B[peer_eof = true]
    B --> C{output_buffer 是否为空}
    C -->|是| D[DEL 监控项]
    C -->|否| E[取消 EPOLLIN，保留 EPOLLOUT 和 EPOLLET]
    E --> F[继续非阻塞发送]
    F -->|EAGAIN| E
    F -->|全部交给内核| D
    D --> G[erase Client]
    G --> H[UniqueFd 析构并 close]
```

send 成功仅表示数据被本地内核接受，不保证客户端应用程序已经读取。如果出现发送错误，仍需按照错误路径处理连接。

### 5.5 为什么 EOF 也会触发 EPOLLIN？

EPOLLIN 表示读取操作就绪，并不保证一定存在有效数据。当对端有序关闭发送方向且已无剩余数据时，recv 可以立即返回 0，不需要阻塞，因此 EOF 也属于读就绪。

### 5.6 drain_read 与连接所有权

基础实验中的 `drain_read(int fd)` 遇到 EOF 时只需要 break，然后返回已经读取的数据。它只借用 fd，并不拥有该资源，不应擅自调用 close，否则外部 UniqueFd 仍认为自己拥有该 fd，可能产生重复关闭，甚至误关闭后来复用相同编号的其他资源。

当前辅助函数仅返回字符串，无法让调用者区分 EAGAIN 和 EOF；对于 sender 始终打开的循环读取实验已经足够，但真实服务器必须额外保存连接状态。Client 负责连接状态，UniqueFd 负责 fd 所有权与生命周期。

## 6. ET 非阻塞发送与 fd 复用

### 6.1 EPOLLOUT 不代表一次 send 可以发送所有数据

EPOLLOUT 表示 Socket 当前满足可写条件，不代表内核发送缓冲区完全为空，也不保证一次 send 可以接收全部应用层待发送数据。

慢速客户端实验中的实际日志：

```text
Client 6 partial write: 2359296/4194368
Client 6 send EAGAIN, remaining: 1835072 bytes
Client 6 partial write: 884736/1835072
Client 6 partial write: 65536/950336
Client 6 partial write: 32768/884800
Client 6 partial write: 16384/852032
Client 6 send EAGAIN, remaining: 835648 bytes
```

| 阶段 | 本次 send 成功字节数 | output_buffer 剩余字节数 |
| --- | ---: | ---: |
| 初始 | — | 4194368 |
| 第一次部分发送 | 2359296 | 1835072 |
| 第一次 EAGAIN | 0 | 1835072 |
| 恢复发送 | 884736 | 950336 |
| 继续发送 | 65536 | 884800 |
| 继续发送 | 32768 | 852032 |
| 继续发送 | 16384 | 835648 |
| 第二次 EAGAIN | 0 | 835648 |

每次 send 成功后，只能 retrieve 实际发送的字节数，剩余数据继续保留在 output_buffer。EAGAIN 时结束本轮发送并保留 EPOLLOUT。当 TCP 发送路径重新满足可写条件后，ET 可以再次通知，服务器继续处理积压数据。

Python 测试报告 PASS: backpressure recovery，验证了该测试场景下的发送恢复。服务器只记录部分发送、EAGAIN 等情况，原日志没有显示最后一次完整发送的具体字节数。

## 7. strace 系统调用对照实验

### 7.1 实验方法

使用同一个 Python 测试脚本 `tests/test_epoll_et_server.py` 分别测试 LT Server 和 ET Server，客户端连续发送 10000 条 PING 命令，然后循环读取全部 PONG 响应。

每条请求和响应均为 5 字节，共发送 50000 字节请求，接收 50000 字节响应。测试验证响应长度及内容完全一致。

```bash
strace -s 32 \
    -e trace=epoll_create1,epoll_ctl,epoll_wait,accept,accept4,recvfrom,sendto,close \
    -o /tmp/epoll_et_trace.log \
    ./build/test_epoll_et_server
```

LT 实验使用 `./build/test_epoll_server`，输出到 `/tmp/epoll_lt_trace.log`。两台服务器分别运行，避免同时占用 8080 端口。

这里 C++ 中的 recv 和 send 在 strace 中显示为 recvfrom 和 sendto，是当前 Linux 环境下 libc 接口对应的系统调用表现。

Pipelining（流水线请求）：客户端无需等待上一条命令的响应，就可以继续发送下一条命令，随后统一接收响应。本项目依靠输入缓冲区、循环命令解析和输出缓冲区实现基础流水线处理。一次 sendall 不代表只产生一个 TCP 报文，也不保证服务端只进行一次 recv。

### 7.2 ET：一次读事件，循环读取全部请求

实际日志节选（省略部分参数与重复行）：

```text
epoll_ctl(4, EPOLL_CTL_ADD, 3, {events=EPOLLIN|EPOLLET, ...}) = 0
epoll_wait(4, [{events=EPOLLIN, ...}], 64, -1) = 1
accept(3, ...) = 5
epoll_ctl(4, EPOLL_CTL_ADD, 5, {events=EPOLLIN|EPOLLET, ...}) = 0
accept(3, ...) = -1 EAGAIN

epoll_wait(4, [{events=EPOLLIN, ...}], 64, -1) = 1
recvfrom(5, ..., 4096, ...) = 4096
...（共 12 次读取 4096 字节）
recvfrom(5, ..., 4096, ...) = 848
recvfrom(5, ..., 4096, ...) = -1 EAGAIN

epoll_ctl(4, EPOLL_CTL_MOD, 5, {events=EPOLLIN|EPOLLOUT|EPOLLET, ...}) = 0
epoll_wait(4, [{events=EPOLLOUT, ...}], 64, -1) = 1
sendto(5, ..., 50000, MSG_NOSIGNAL, ...) = 50000
epoll_ctl(4, EPOLL_CTL_MOD, 5, {events=EPOLLIN|EPOLLET, ...}) = 0

epoll_wait(4, [{events=EPOLLIN, ...}], 64, -1) = 1
recvfrom(5, "", 4096, 0, NULL, NULL) = 0
epoll_ctl(4, EPOLL_CTL_DEL, 5, NULL) = 0
close(5) = 0
```

本次请求读取阶段包含 13 次成功 recv：12 × 4096 + 848 = 50000 字节；再执行一次 recv 得到 EAGAIN，结束本轮读取。

连续的 recv 之间没有重新调用 epoll_wait。全部请求在一次读事件处理中被解析，output_buffer 积累 50000 字节响应。随后增加 EPOLLOUT，收到写事件后一次 send 将全部响应交给内核，再取消 EPOLLOUT。

每一次 ADD 和 MOD 都保留了 EPOLLET，实际日志验证了 ET 注册状态不会在动态事件修改时丢失。

注意：本次日志说明全部请求在同一轮读取中处理完毕，但不能据此断定第一次 recv 前全部 50000 字节已经同时到达内核，也不能保证其他负载下只需要一次读事件或一次 send。

### 7.3 LT：单次读取与读写交替

实际日志节选：

```text
epoll_wait(4, [{events=EPOLLIN, ...}], 64, -1) = 1
recvfrom(5, ..., 4096, ...) = 4096
epoll_ctl(4, EPOLL_CTL_MOD, 5, {events=EPOLLIN|EPOLLOUT, ...}) = 0

epoll_wait(4, [{events=EPOLLIN|EPOLLOUT, ...}], 64, -1) = 1
recvfrom(5, ..., 4096, ...) = 4096
sendto(5, ..., 8190, MSG_NOSIGNAL, ...) = 8190
epoll_ctl(4, EPOLL_CTL_MOD, 5, {events=EPOLLIN, ...}) = 0
```

LT 版本第一次读取后返回事件循环，由于还有数据可读且已经增加 EPOLLOUT，第二次 epoll_wait 同时返回 EPOLLIN 和 EPOLLOUT。本项目先读后写，所以第一次 send 可以发送前两次读取所生成的全部响应。

之后重复类似流程，直到全部 10000 条命令处理完毕。本次 LT 实验共 7 次 send，每次完成后取消 EPOLLOUT，生成新响应时重新添加 EPOLLOUT，因此产生了 14 次 MOD。

### 7.4 为什么 LT 发送 8190 或 8195 字节，而不是 8192？

每条 PING 请求长度为 5 字节，每次 recv 最多 4096 字节。由于 4096 不是 5 的整数倍，读取边界会落在命令中间。第一次 recv 读取 819 条完整命令及下一条命令的字符 P，生成 4095 字节响应，剩余 P 由 input_buffer 保存。

第二次 recv 读到 4096 字节，将前一次遗留的 P 与新数据拼接，共 4097 字节，解析 819 条完整命令，剩余 PI。两次生成的响应合计 8190 字节，而不是 8192 字节。

| recv 次数 | 读取字节 | 解析完整命令数 | input_buffer 剩余 |
| --- | ---: | ---: | --- |
| 1 | 4096 | 819 | P |
| 2 | 4096 | 819 | PI |
| 3 | 4096 | 819 | PIN |
| 4 | 4096 | 819 | PING |
| 5 | 4096 | 820 | 空 |
| 6 | 4096 | 819 | P |
| 7 | 4096 | 819 | PI |
| 8 | 4096 | 819 | PIN |
| 9 | 4096 | 819 | PING |
| 10 | 4096 | 820 | 空 |
| 11 | 4096 | 819 | P |
| 12 | 4096 | 819 | PI |
| 13 | 848 | 170 | 空 |
| 合计 | 50000 | 10000 | 空 |

LT 日志中的实际发送长度依次为：8190、8190、8195、8190、8195、8190、850 字节，合计 50000 字节。

这再次验证了 Day 6 的 Buffer：TCP 是字节流协议，不保留应用层消息边界。服务端必须保存不完整命令，并按协议分隔符提取完整命令，不能将一次 recv 当作一条完整消息。

### 7.5 系统调用次数统计

以下依据本次提交的两份 strace 日志统计，从 epoll 实例创建到该客户端关闭，不包含日志未显示的后续空闲等待。核心调用合计只统计 epoll_wait、epoll_ctl、recvfrom 和 sendto，ADD/MOD/DEL 为 epoll_ctl 的子项，不重复计入。

| 系统调用 | LT | ET |
| --- | ---: | ---: |
| epoll_create1 | 1 | 1 |
| accept | 2 | 2 |
| epoll_wait | 16 | 4 |
| epoll_ctl | 17 | 5 |
| 其中 ADD | 2 | 2 |
| 其中 MOD | 14 | 2 |
| 其中 DEL | 1 | 1 |
| recvfrom | 14 | 15 |
| sendto | 7 | 1 |
| 核心调用合计 | 54 | 25 |

核心调用减少 29 次，约 53.70%。ET 多出的 1 次 recvfrom 是 EAGAIN；两组均包含 13 次成功读取及 1 次 EOF。

如果进一步排除监听 Socket 注册、客户端接收和关闭等阶段，仅统计请求读取和响应发送阶段：

| 系统调用 | LT | ET |
| --- | ---: | ---: |
| epoll_wait | 14 | 2 |
| recvfrom | 13 | 14 |
| EPOLL_CTL_MOD | 14 | 2 |
| sendto | 7 | 1 |
| 合计 | 48 | 19 |

该阶段系统调用减少约 60.42%。

```mermaid
flowchart LR
    subgraph L[LT：单次读取]
        direction TB
        L1[epoll_wait：IN] --> L2[recv 一次]
        L2 --> L3[MOD 添加 OUT]
        L3 --> L4[epoll_wait：IN 和 OUT]
        L4 --> L5[recv 一次并解析]
        L5 --> L6[send 批量响应]
        L6 --> L7[MOD 取消 OUT]
        L7 -->|还有请求| L1
    end
    subgraph E[ET：循环读取]
        direction TB
        E1[epoll_wait：IN] --> E2[循环 recv 并解析]
        E2 --> E3[recv 返回 EAGAIN]
        E3 --> E4[MOD 添加 OUT]
        E4 --> E5[epoll_wait：OUT]
        E5 --> E6[send 全部响应]
        E6 --> E7[MOD 取消 OUT]
    end
```

### 7.6 ET 是否一定比 LT 性能好？

不能仅根据上述系统调用统计得出这一结论。本次比较同时改变了触发模式与读取策略：LT 每轮只进行一次成功 recv，ET 循环 recv 至 EAGAIN。响应集中生成后，EPOLLOUT 的动态注册次数和 send 次数也随之减少。

如果将 LT Server 改为同样的循环读取策略，在相同负载下也可能获得接近的系统调用次数。更严格的对照实验可以设置以下三组：

| 实验组 | 触发模式 | 读取策略 | 状态 |
| --- | --- | --- | --- |
| A | LT | 单次读取 | 已完成 |
| B | LT | 循环读取 | 尚未测试 |
| C | ET | 循环读取 | 已完成 |

A 与 B 对比可分析读取策略的影响；B 与 C 对比才更适合分析触发模式本身的影响。其他实现及测试负载应尽量保持一致。

本次实验只统计了系统调用次数，没有测量实际运行时间、QPS、吞吐量、CPU 使用率、平均延迟或 P99 延迟。因此不能将系统调用减少 53.70% 等同于吞吐量提高或延迟降低 53.70%。strace 本身也会引入额外的追踪开销，不适合直接作为生产性能测试环境。

## 8. 实验结果与当前版本的不足

### 8.1 实验结果

| 实验 | 结果 |
| --- | --- |
| socketpair LT / ET 部分读取对照 | 断言未报告失败 |
| ET 循环读取 HelloWorld | 4 + 4 + 2 字节，内容完整 |
| 新数据到达后再次触发 ET | ABCDE，4 + 1 字节，内容完整 |
| test_epoll_half_close.py | PASS: half close，收到三个 PONG |
| test_poll_server.py | PASS: slow client isolation；PASS: backpressure recovery；ALL TESTS PASSED |
| test_half_close.py | PASS: half-close incomplete command |
| test_epoll_et_server.py | PASS: large pipeline，发送和接收均为 50000 字节 |
| ET strace | ADD / MOD 保留 EPOLLET，循环 recv 至 EAGAIN |
| LT / ET strace 对照 | 核心调用 54 / 25 次，符合当前两种读取策略的预期 |

以上根据实际提供的代码、断言运行结果、Python 测试和 strace 日志整理。额外提出的 socketpair 双向半关闭实验未提供独立的运行记录，不单独标为通过；TCP 半关闭已经通过服务器测试。

### 8.2 非阻塞 I/O 不等于完整的背压控制

如果客户端持续提交 GET 等请求却不读取响应，内核发送路径可能暂时无法继续接受数据，send 返回 EAGAIN。此时应用层仍可能继续解析请求并生成响应，output_buffer 不断增长。

ET 仅改变事件通知方式，不能限制应用层缓冲区大小。慢速客户端隔离和发送恢复测试通过，只能证明本次场景没有阻塞其他连接且可以恢复发送，不代表长期内存占用已经受到控制。

后续需要考虑输入缓冲区和输出缓冲区上限、高低水位背压、暂停与恢复读事件、全局内存限制，以及超限后的处理策略。ET 暂停读取后还需确保恢复时能够可靠地重新处理遗留数据。

### 8.3 公平性与饥饿问题

当前 handle_read 会持续 recv 到 EAGAIN。如果客户端 A 持续发送数据，读循环可能长时间占用事件循环，导致客户端 B 的就绪事件无法及时处理。大量命令解析、accept 循环和持续发送也可能产生类似的调度问题。

后续可以限制单连接每轮处理的字节数、命令数或时间，并使用用户态就绪队列重新调度尚未处理完的连接。

ET 中不能简单限制每轮只读取固定次数，然后无条件回到阻塞的 epoll_wait；因为未读完的数据不保证产生新的通知。限制处理量必须配合可靠的后续调度机制。

### 8.4 减少 EPOLL_CTL_MOD 的优化空间

当前处理路径：收到 EPOLLIN → 读取并生成响应 → MOD 添加 EPOLLOUT → 再次 epoll_wait → send → MOD 取消 EPOLLOUT。

若内核发送缓冲区已有空间，可以在生成响应后立即尝试非阻塞 send。只有部分发送或遇到 EAGAIN 且仍有待发送数据时，才需要监听 EPOLLOUT；全部发送成功时则无需增加该事件。已有积压数据时必须保持响应顺序，不能让新响应越过旧响应。

在可以立即发完响应的理想条件下，可以省去两次 MOD 和一次等待写事件的 epoll_wait。这仍属于待实现优化，尚无实测结果。

### 8.5 连接关闭的健壮性

当前事件循环沿用 Day 9 的策略：遇到 EPOLLERR 或 EPOLLHUP 直接清理连接。但 EPOLLHUP 可能与 EPOLLIN 同时出现，此时也可能存在尚未读取的数据。后续需要区分错误、完整挂断和半关闭，根据事件及连接状态决定是否先处理可读数据，而不是一概忽略。

此外，当前仍未实现完整的 Reactor 类封装、连接生命周期保护、定时器、线程池和大规模并发性能测试。

## 9. 当前框架图与后续学习

```mermaid
flowchart TD
    subgraph K[内核空间]
        LS[监听 Socket]
        CS[客户端 Socket 与内核收发缓冲区]
        IL[epoll Interest List：ET 注册]
        RL[epoll Ready List]
        IL -. 监控 .-> LS
        IL -. 监控 .-> CS
        LS -->|连接就绪通知| RL
        CS -->|读写就绪通知| RL
    end

    subgraph U[用户空间：单线程事件循环]
        WAIT[epoll_wait / events 数组]
        DIS[事件分发]
        AC[handle_accept：循环至 EAGAIN]
        CM[clients：Client 连接管理]
        RD[handle_read：循环至 EAGAIN 或 EOF]
        IB[input_buffer]
        CMD[process_input / CommandHandler]
        KV[共享 KVStore]
        OB[output_buffer]
        WR[handle_write：循环至发送完或 EAGAIN]
        UP[desired_events / update_events：保留 EPOLLET]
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

Day 10 已完成基于 epoll ET 的单线程、多连接、非阻塞 KV Server 的基本实现与功能验证。与 Day 9 相比，主要变化集中在 epoll 注册模式和循环读取策略，连接管理、应用层协议及缓冲区设计保持一致。

下一阶段逐步进行 Reactor 架构封装：Channel 保存 fd、事件及回调，EpollPoller 封装 epoll 操作，EventLoop 负责事件循环和分发，再逐步拆分 Acceptor、TcpConnection 等模块。重点关注 fd 所有权、对象生命周期及回调机制，而不是重新实现已掌握的底层 I/O 功能。
