# Day 11：Reactor 架构基础——EpollPoller 与 Channel（面试重点）

## 1. Reactor 架构

### 1.1 Reactor 是什么？与 epoll 有什么区别？

Reactor 是一种事件驱动的设计模式：通过 I/O 多路复用等待就绪事件，再将事件分发给对应的处理函数，由应用程序主动执行实际的 I/O 操作。

- Reactor 是软件架构，负责组织事件等待、分发和处理。
- epoll 是 Linux 提供的 I/O 多路复用机制，负责监控 fd 并报告就绪事件。
- Reactor 可以基于 select、poll 或 epoll 实现，二者并不是同一概念。
- epoll 报告的是就绪状态，而不是 I/O 操作已经完成；收到 EPOLLIN 后仍需要应用程序调用 recv/read 等接口。

### 1.2 Reactor 核心模块及职责

| 模块 | 主要职责 |
| --- | --- |
| EpollPoller | 封装 epoll_create1、epoll_ctl、epoll_wait，获取就绪事件 |
| Channel | 保存一个 fd、监听事件、就绪事件及其对应回调，负责事件分发 |
| EventLoop | 组织事件循环，协调 Channel 注册、更新、移除及事件分发 |
| Acceptor | 管理监听 Socket，接收新连接 |
| TcpConnection | 管理已建立连接、收发缓冲区、连接状态及生命周期 |
| TcpServer | 组织网络服务、连接管理与上层业务接口 |

```mermaid
flowchart TD
    A[内核：Socket / eventfd / timerfd] -->|就绪通知| B[EpollPoller]
    B -->|返回 fd 与 revents| C[EventLoop]
    C -->|查找并分发| D[Channel]
    D --> E[读回调]
    D --> F[写回调]
    D --> G[错误 / 关闭回调]
    E --> H[accept / recv / read 等]
    F --> I[send 等]
```

Day 11 只实现 EpollPoller、Channel 及外部事件分发流程；EventLoop、Acceptor、TcpConnection 是后续封装目标。不同网络库的具体职责划分可能不同。

**面试重点：** Reactor 的价值是解耦 I/O 多路复用、事件分发与具体业务，避免事件循环中堆积大量针对不同 fd 的特殊判断。

## 2. EpollPoller：I/O 多路复用封装

### 2.1 为什么封装 EpollPoller？

EpollPoller 在内部维护 epoll 实例和就绪事件数组，向上提供 add、modify、remove、wait 等接口。调用者不必反复传入 epfd，也不需要直接处理 epoll 系统调用的细节。

| 接口 | 含义 |
| --- | --- |
| add | EPOLL_CTL_ADD：建立监控关系 |
| modify | EPOLL_CTL_MOD：替换原有事件掩码及关联数据 |
| remove | EPOLL_CTL_DEL：删除监控关系，不关闭被监控 fd |
| wait | epoll_wait：获取当前一批就绪事件 |
| active_event | 访问本轮有效事件 |

ADD 和 MOD 使用 epoll_event.events 保存事件掩码，通过 epoll_event.data.fd 保存用于分发的 fd。epoll_data_t 是联合体，可以保存 fd、指针或整数标识，不能将其不同成员当成相互独立的数据。

### 2.2 vector 的 size、capacity 和有效事件数量

| 概念 | 含义 |
| --- | --- |
| events_.size() | 当前实际存在的 epoll_event 元素数量 |
| events_.capacity() | vector 已分配空间可容纳的元素数量 |
| active_count_ | 本次 epoll_wait 实际返回的有效事件数量 |

- resize(n) 会改变 size；reserve(n) 只保证容量至少为 n，不创建相应数量的元素。
- 使用 vector 作为 epoll_wait 的输出数组时，应先构造或 resize 出足够数量的元素，不能只调用 reserve。
- maxevents 应根据实际数组大小设置（本项目大小可安全转换为 int），不要在可能扩容的情况下写死初始大小。
- 事件数组大小只是**单次 epoll_wait 最多返回的事件数**，不是 epoll 实例最多可以监控的 fd 数量。其余就绪项可在后续等待中获取。
- active_event(index) 必须检查 index < 0 和 index >= active_count_。负数转换为无符号下标后可能产生越界访问，导致未定义行为。
- 返回的事件引用不应跨下一次 wait 保存；数据可能被覆盖，vector 扩容还可能使引用失效。

### 2.3 epoll_wait 的返回值

| 返回值 | 含义 |
| --- | --- |
| n > 0 | 本轮返回 n 个就绪事件项，不是数据字节数 |
| 0 | 系统调用等待超时，未返回就绪事件 |
| -1，errno == EINTR | 等待被信号中断，可根据上层策略处理 |
| -1，其他错误 | 调用失败，应进行错误处理 |

本项目将 EINTR 映射为返回 0，并清空 active_count_，由上层决定下一次等待。因此封装层 wait 返回 0 不一定意味着实际超时，也可能是信号中断。若要求严格的总等待时间，重试时应考虑剩余超时。

## 3. Channel：事件状态与回调分发

### 3.1 Channel 为什么存在？

Channel 抽象一个被监控 fd 的事件状态与处理行为。它不关心 fd 是监听 Socket、已连接 Socket、管道、eventfd 还是 timerfd，也不直接实现 accept、recv、send 等具体操作。

相同的 EPOLLIN 在不同 fd 上可能对应不同的处理逻辑：监听 Socket 执行 accept，客户端 Socket 执行 recv，eventfd 或 timerfd 执行 read 后处理对应任务。

### 3.2 events_、revents_ 与内核注册状态（高频易混点）

| 状态 | 含义 | 使用场景 |
| --- | --- | --- |
| Channel::events_ | 用户空间期望监听的事件掩码 | enable_reading、disable_writing、ADD/MOD |
| 内核注册掩码 | epoll 当前实际监控的事件 | epoll_ctl 成功后更新 |
| Channel::revents_ | 本轮实际返回的就绪事件 | handle_event 判断并分发回调 |

当前 Channel 的 enable/disable 接口只修改用户空间的 events_，不会自动执行 epoll_ctl。必须通过 EpollPoller 的 ADD/MOD 同步内核；后续由 EventLoop 统一协调。

**is_writing()** 表示期望监听 EPOLLOUT，不表示 Socket 当前可写、正在执行 send 或 output_buffer 一定非空。

事件掩码的操作：按位或 `|=` 添加标志，按位与取反 `&= ~` 清除标志，按位与 `&` 判断标志是否存在。MOD 会替换原掩码，因此 ET 模式下更新读写事件时应保留 EPOLLET。

### 3.3 常见 epoll 标志

| 标志 | 含义 |
| --- | --- |
| EPOLLIN | 读就绪，包括可能读取到 EOF；监听 Socket 上可能存在待接收连接 |
| EPOLLOUT | 写就绪，不保证一次 send 能发送所有数据 |
| EPOLLET | 边缘触发模式标志，并不是实际读写事件 |
| EPOLLERR | 错误事件，无需显式订阅也可返回 |
| EPOLLHUP | 挂断事件，无需显式订阅也可返回；可能与 EPOLLIN 同时出现 |
| EPOLLRDHUP | 对端关闭连接或关闭写方向，需要显式订阅 |

### 3.4 handle_event 的分发原则

当前学习版本采用以下简化策略：EPOLLERR 优先；EPOLLHUP 且本轮没有 EPOLLIN 时执行关闭回调并结束；否则分别判断读、写事件。

- 判断实际发生的事件必须使用 revents_，不能使用 events_。
- EPOLLHUP 与 EPOLLIN 同时出现时可能仍有数据可读，不应一概直接关闭连接。当前版本优先进入读回调，通过 recv 判断数据、EOF 和错误。
- EPOLLIN 与 EPOLLOUT 可以同时出现，应使用独立的 if，而不是 if-else if。在实际连接处理中还需判断前一回调是否已关闭连接。
- 按当前策略，EPOLLERR 应结束本轮分发，不应将 return 是否执行绑定到 error_callback_ 是否存在。

上述顺序是本项目的设计选择，并不是所有 Reactor 实现都必须遵循的规则。实际服务器应结合 SO_ERROR、EOF、连接状态及对象生命周期决定如何处理错误、挂断和读写事件。

## 4. std::function 与 Lambda 回调

`std::function<void()>` 是具有类型擦除能力的通用可调用对象包装器，可以保存符合调用签名的普通函数、Lambda、函数对象等。在 C++17 中，被存储的目标需要满足可复制构造等要求。

注册回调只是保存可调用对象，不会立即执行；handle_event 根据实际事件调用对应回调。调用空的 std::function 会抛出 std::bad_function_call，因此通常先判断其是否非空。

| Lambda 捕获方式 | 特点 |
| --- | --- |
| 值捕获 | 保存捕获对象的副本（指针值的副本不代表拥有所指对象） |
| 引用捕获 | 访问原对象，必须保证对象在回调使用期间仍然存活 |
| 捕获 this | 保存对象指针，不会自动延长对象生命周期 |

**面试重点：** Channel 只负责何时调用处理函数，不负责如何执行具体 I/O。drain_read 不应直接放入通用 Channel，否则会把事件分发模块与 Socket 读取逻辑耦合起来。

## 5. RAII、fd 与对象所有权（重点）

### 5.1 为什么 EpollPoller 使用 UniqueFd，Channel 只保存 int？

区别在于是否拥有资源，而不是 fd 是否真实存在。Channel 中保存的 fd 同样是真实文件描述符（正常业务环境下），只是借用它。

| 对象 | 所有权 |
| --- | --- |
| EpollPoller::epfd_ | 通过 UniqueFd 拥有 epoll fd |
| Client / TcpConnection | 通过 UniqueFd 拥有客户端 Socket fd |
| Channel::fd_ | 借用 Socket 等 fd，不负责 close |
| unordered_map<int, Channel*> | 保存非拥有型指针，只建立 fd 到 Channel 的映射 |

两个 UniqueFd 不应同时接管同一个未经 dup 的 fd 编号，否则可能重复关闭，甚至关闭已经复用该编号的其他资源。

构造 EpollPoller 时，`epfd_ = UniqueFd(raw_epfd)` 已经能够调用移动赋值，不需要再对临时对象调用 std::move。移动赋值后临时对象应处于无效 fd 状态，由新的所有者负责释放资源。

### 5.2 裸指针、unique_ptr、shared_ptr 的选择

| 类型 | 语义 |
| --- | --- |
| Channel | 直接存储对象 |
| Channel* | 本项目约定为借用，不负责释放对象 |
| unique_ptr<Channel> | 独占所有权 |
| shared_ptr<Channel> | 共享所有权 |
| weak_ptr<Channel> | 非拥有型弱引用，可通过 lock 获取临时共享所有权 |

不需要共享所有权时，不必为了使用智能指针而使用 shared_ptr。裸指针可以用于非拥有型访问，但必须有清晰的生命周期约束。

### 5.3 erase、remove 和 close 的区别（重点中的重点）

| 操作 | 作用层次 | 直接效果 |
| --- | --- | --- |
| channels.erase(fd) | 用户空间 | 删除 fd 到 Channel* 的映射，不销毁指针指向的 Channel |
| poller.remove(fd) | 内核 epoll | 执行 EPOLL_CTL_DEL，删除监控项，不关闭 fd |
| close(fd) | 进程 fd 表 | 释放该 fd 编号，不会清理 C++ 哈希表或 Channel |

- erase 后，内核仍可能返回该 fd 的就绪事件。
- DEL 后，fd 仍可以进行 I/O；Channel 的 events_ 不会被自动清空。
- close 后，该编号可以被复用。若 fd 由 UniqueFd 管理，应由所有者释放，避免绕开 RAII 手动关闭。
- 如果存在 dup、fork 等产生的其他描述符引用同一打开文件描述（open file description），关闭其中一个 fd 不一定立即删除 epoll 监控项。最后一个相关描述符关闭后，监控项才会自动移除。显式 DEL 更有利于维护清晰的注册生命周期。

### 5.4 连接关闭顺序与 fd 复用

正常连接清理通常应先取消内核监控（DEL），再移除用户空间映射（erase），最后在安全时机销毁连接对象，由 RAII 关闭 fd。

但这个顺序本身不足以完全保证安全：epoll_wait 可能已经将旧事件复制到用户空间，当前回调也可能仍在执行。如果此时销毁 Channel 或立即复用 fd，旧事件可能指向无效对象，甚至被错误分发给新连接。

需要结合延迟销毁、事件分发期间的生命周期保护、注册代际标识等方案；例如由连接持有者保留对象至当前事件处理结束，或者使用带代际信息的事件标识验证旧事件。weak_ptr::lock 可以帮助保证对象存活，但单独使用不能解决所有 fd 复用问题。

**悬空指针：** 对象销毁后，原指针可能仍非空。`ptr != nullptr` 不能判断对象是否仍存活。通过悬空指针访问已销毁对象属于未定义行为，可能引起 Use After Free。

## 6. 非阻塞 I/O、ET 与单线程 Reactor

### 6.1 一次 EPOLLIN 不等于一次 recv

一次就绪通知可以触发一次读回调，而一次读回调可以执行多次 recv。ET 模式下通常需要循环读取，直到 EAGAIN/EWOULDBLOCK、EOF 或不可恢复错误。

| recv 返回结果 | 处理方式 |
| --- | --- |
| n > 0 | 追加实际读取的 n 字节，继续读取 |
| n == 0（请求长度大于 0） | 读到 EOF，结束本轮读取，并由连接层记录读方向结束 |
| -1，EINTR | 重试 |
| -1，EAGAIN / EWOULDBLOCK | 当前读取会阻塞，结束本轮读取并等待后续通知 |
| -1，其他不可恢复错误 | 退出循环并执行错误处理 |

遗漏其他错误分支可能导致 recv 持续失败并形成忙轮询。测试辅助函数可以抛出异常，但生产服务器通常应将连接级错误限制在对应连接内。

void drain_read 无法区分 EOF 和 EAGAIN，适用于简单实验，不足以完整表达真实 TCP 连接状态。后续应通过返回状态或连接成员变量区分两者。

### 6.2 非阻塞 Socket 是否意味着服务器一定不会阻塞？

不是。O_NONBLOCK 只改变相关 I/O 操作在暂时无法完成时的行为，并不会让回调自动异步或并行执行。

单线程 Reactor 中，如果 Channel A 的回调没有返回，即使 Channel B 已经就绪，B 也无法在该线程中获得分发。耗时计算、阻塞磁盘 I/O、死循环、持续读写都可能影响其他连接。

其中持续占用事件循环导致其他连接无法及时处理属于饥饿（Starvation），不一定意味着线程在内核中处于阻塞状态。

ET 模式下若为了公平性限制单次读取量，必须安排用户态后续调度，不能在未读尽时直接回到阻塞的 epoll_wait 并期待一定收到新的通知。

## 7. EventLoop 的职责与事件处理流程

EventLoop 不只是一个 while 循环。它负责协调 EpollPoller、Channel 注册状态和事件分发，构成 Reactor 的调度核心。

本项目下一阶段计划由 EventLoop 维护 EpollPoller 及 fd 到 Channel 的映射，提供 loop、quit、update_channel 和 remove_channel 等接口。其他网络库也可能将映射表放在 Poller 内部。

事件分发流程：

1. 调用 EpollPoller::wait 获取一批就绪事件。
2. 通过事件关联的 fd（或安全的注册标识）查找 Channel。
3. 将返回的事件保存到 Channel::revents_。
4. 调用 Channel::handle_event，执行已注册的回调。
5. 继续处理其他事件，然后进入下一轮等待。

不能假定 epoll_wait 一次返回所有就绪 fd，也不能依赖 fd 大小或注册顺序决定事件返回顺序。

后续 EventLoop 还需协调 ADD/MOD/DEL、维护用户空间与内核注册状态一致性、管理循环退出。若要从其他线程唤醒阻塞的 epoll_wait，仅修改 quit 标志不够，还需要唤醒机制（如 eventfd），并正确处理线程间同步。

## 8. 问题

### 8.1 为什么 EpollPoller 使用 UniqueFd，而 Channel 只使用 int？

Channel 中的 `fd_` 在真实服务器中同样是一个真正的文件描述符。它可能是监听 Socket 的 fd，也可能是客户端 Socket 的 fd，甚至以后可以是 eventfd 或 timerfd。

真正的区别不是 fd 是不是真实存在，而是**谁拥有这个 fd，谁负责关闭它**。

![](/home/lgj/study/projects/mini-kv-server/docs/resource/11_资源拥有.svg)

- EpollPoller 拥有 epoll fd，因此使用 UniqueFd。
- Client 拥有客户端 Socket fd，因此使用 UniqueFd。
- Channel 只是借用 Socket fd，用来管理事件和回调，因此使用 int。

### 8.2 `channel` 中为什么不直接调用 `recv` 和 send？

​	将事件分发逻辑与具体的事件处理逻辑解耦。

同一个 Channel 类可以服务于不同类型的 fd。

| Channel 对应的对象  | 触发事件 | 回调实际执行的操作       |
| ------------------- | -------- | ------------------------ |
| 监听 Socket         | EPOLLIN  | accept                   |
| 客户端 Socket       | EPOLLIN  | recv                     |
| 客户端 Socket       | EPOLLOUT | send                     |
| timerfd（后续学习） | EPOLLIN  | 读取定时器并执行定时任务 |
| eventfd（后续学习） | EPOLLIN  | 读取通知并处理任务       |
| 管道                | EPOLLIN  | read                     |

Channel 根本不需要知道自己监控的是哪种类型的 fd。

### 8.3 什么有了 EpollPoller 和 Channel，还需要 EventLoop？

EpollPoller 负责获取就绪事件，Channel 负责处理自己的事件，而 EventLoop 负责组织整个等待、查找、分发、注册更新和循环退出过程。

