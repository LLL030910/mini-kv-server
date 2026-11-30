当使用阻塞IO时，第一个客户端并没有发送数据，此时第二个客户端连接服务端。

- 为什么第二个客户端已经连接成功，却没有收到响应？

  第二个客户端已经完成了 TCP 三次握手，只是服务器应用程序还没有调用 `accept()` 获取这个连接。没有打印客户端 C 的地址，只能说明服务器还没有执行到处理客户端 C 的 `accept()`，不能说明 TCP 连接没有建立。

  | 操作         | 执行方       | 作用                                |
  | ------------ | ------------ | ----------------------------------- |
  | `connect()`  | 客户端       | 发起 TCP 连接                       |
  | TCP 三次握手 | 操作系统内核 | 建立 TCP 连接                       |
  | `accept()`   | 服务器       | 从已完成连接队列中取出连接，获得 fd |

![](/home/lgj/study/projects/mini-kv-server/docs/resource/7_连接阻塞.svg)

##  I/O 多路复用

前面我们解决了两个问题：

- 阻塞 I/O：没有数据时，线程可能一直等待。
- 非阻塞 I/O：没有数据时，立即返回 EAGAIN。

但是，非阻塞 I/O 仍然有一个问题。

假设服务器需要管理 100 个客户端：

```c++
while (true) {
    for (auto &client : clients) {
        recv(client.fd, buf, sizeof(buf), 0);
    }
}
```

即使所有 Socket 都是非阻塞的，也需要不断轮询这些连接。这会产生大量无效的系统调用和 CPU 开销。

**I/O 多路复用就是为了解决这个问题。**

可以把 `poll()` 理解为：

> 我有很多个 Socket，你帮我监控它们。当其中某个 Socket 可以读写时，通知我。

这样服务器就不需要不断检查每一个客户端。

### `poll`

```c++
#include <poll.h>

// 核心数据结构
struct pollfd {
    int fd;         // 要监控的文件描述符
    short events;   // 关心的事件
    short revents;  // 实际发生的事件
};

// 核心函数
int poll(
    struct pollfd *fds,  // 需要监控的 fd 数组
    nfds_t nfds,         // 数组中 fd 的数量
    int timeout          // 等待时间，单位毫秒
);
```

常用事件：

| 事件       | 含义           |
| ---------- | -------------- |
| `POLLIN`   | 有数据可读     |
| `POLLOUT`  | 可以写入数据   |
| `POLLERR`  | 发生错误       |
| `POLLHUP`  | 连接挂断       |
| `POLLNVAL` | 文件描述符无效 |

返回值：

| 返回值 | 含义                         |
| ------ | ---------------------------- |
| `> 0`  | 有文件描述符发生了关注的事件 |
| `0`    | 超时，没有事件发生           |
| `-1`   | 发生错误，需要检查 `errno`   |

注意：返回正数表示发生事件的文件描述符数量，而不是事件标志位的数量。

### question

1. 为什么 Socket A 没有数据，Socket B 有数据，poll 仍然可以正常返回？

​	`poll()` 本身实际上是一个可能阻塞的系统调用。它会等待以下两种情况之一：（1）任意一个被监控的 fd 出现关注的事件。（2）等待时间达到 timeout。

​	关键区别在于：**poll 不需要等待所有 Socket 都有数据，只要其中一个 Socket 就绪，就可以返回。** 这就是 I/O 多路复用的核心思想。

2. poll() 返回 1，为什么不代表只发生了一个事件标志？

​	`poll()` 返回的是 `revents` 非零的 `pollfd` 数量，而不是事件标志位的数量。一个 fd 发生多个事件返回 1 ，而两个 fd 各发生一个事件返回2

## `poll` 和 `epoll` 用法

### `poll` 遍历数组

```c++
poll(fds, 2, 1000);
```

内核会更新每个 `pollfd` 的 `revents`。

poll 输入数组

| fd       | events   | revents  |
| -------- | -------- | -------- |
| socket A | `POLLIN` | 0        |
| socket B | `POLLIN` | `POLLIN` |

返回值：1，需要遍历原数组检查 revents。

因此，poll 的典型处理方式：

```c++
int n = poll(fds, nfds, -1);

if (n > 0) {
    for (int i = 0; i < nfds; ++i) {
        if (fds[i].revents & POLLIN) {
            // 处理对应 Socket
        }
    }
}
```

### `epoll` 遍历 `events`

```c++
// 1. 首先创建 epoll 实例。
int epfd = epoll_create1(0);

// 2. 然后注册 Socket：
struct epoll_event ev{};
ev.events = EPOLLIN;
ev.data.fd = client_fd;
epoll_ctl(epfd, EPOLL_CTL_ADD, client_fd, &ev);

// 3.最后等待事件：
struct epoll_event events[1024];

int n = epoll_wait(epfd, events, 1024, -1);


// 4. 处理
for (int i = 0; i < n; ++i) {
    int fd = events[i].data.fd;

    if (events[i].events & EPOLLIN) {
        // 处理这个 fd 的可读事件
    }
}
```

**最重要的区别：**

| 对比         | poll                 | epoll                   |
| ------------ | -------------------- | ----------------------- |
| 输入         | 完整监控数组         | 等待事件的输出数组      |
| 事件结果     | 更新原数组的 revents | 返回就绪事件集合        |
| 处理方式     | 遍历全部监控 fd      | 遍历本次返回的 n 个事件 |
| 管理监控对象 | 每次传入数组         | epoll_ctl 管理          |
| 等待事件     | poll                 | epoll_wait              |