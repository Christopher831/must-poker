/* net.h —— 各种 socket 的创建与选项，全部是课件里的 API */
#ifndef MUST_NET_H
#define MUST_NET_H

#include <netinet/in.h>
#include <stddef.h>
#include <stdint.h>

/* ---- TCP ---- */
/* ip 为 NULL 或空串时监听所有网卡（INADDR_ANY） */
int  tcp_listen(const char *ip, uint16_t port, int backlog);       /* [ch2.1] */
int  tcp_accept(int lfd, struct sockaddr_in *peer);                /* 非阻塞，没有新连接返回 -1 */
/* 按主机名或 IP 连接 [ch4 getaddrinfo]，timeout_s 秒连不上就放弃 [ch6 SIGALRM]。
 * 失败时 err 里是可读的原因。 */
int  tcp_connect(const char *host, uint16_t port, int timeout_s,
                 struct sockaddr_in *peer, char *err, size_t errcap);
/* 不阻塞的 connect：单线程里不能为一条连接停下来等。
 * start 立刻返回（连接多半还在进行）；select 说这个 fd 可写之后，用 result 看到底成没成。 */
int  tcp_connect_start(const struct sockaddr_in *to);
int  tcp_connect_result(int fd);       /* 0 = 连上了，否则是 errno [Socket Options：SO_ERROR] */
int  addr_resolve(struct sockaddr_in *out, const char *host, uint16_t port, char *err, size_t errcap);
void tcp_tune(int fd);                                             /* TCP_NODELAY + SO_KEEPALIVE */
int  set_nonblock(int fd);

/* ---- UDP ---- */
int  udp_bind(const char *ip, uint16_t port);   /* port = 0 时由内核挑临时端口 [ch2.2] */
int  udp_open(void);                   /* 不 bind，首次发送时内核自动分配端口 */
uint16_t sock_port(int fd);            /* getsockname 查本地端口 */
int  udp_connect(int fd, const struct sockaddr_in *to);            /* [ch3 connected UDP] */
int  udp_disconnect(int fd);                                       /* [ch3 AF_UNSPEC] */
int  udp_enable_broadcast(int fd);                                 /* [ch8 SO_BROADCAST] */

/* ---- 多播 [ch8] ---- ifaddr 为 NULL 或空串时由内核按路由表选网卡 */
int  mcast_sender(const char *ifaddr);
int  mcast_receiver(const char *group, uint16_t port, const char *ifaddr);
void mcast_addr(struct sockaddr_in *out, unsigned table_id);       /* 239.68.78.N : 5483+N */

/* UDP 可能把同一个包送达两次（无线网上的多播尤其常见）。
 * 记住最近收到的 {来源, 序号}，5 秒内再见到就是重复。 */
struct dedup {
    struct { uint32_t ip, seq; uint16_t port; uint64_t at; } seen[16];
    unsigned next;
};
int dedup_seen(struct dedup *d, const struct sockaddr_in *from, uint32_t seq);

/* ---- 地址 ---- */
int  addr_make(struct sockaddr_in *out, const char *ip, uint16_t port);
const char *addr_str(const struct sockaddr_in *a, char *buf, size_t cap);  /* "1.2.3.4:5678" */
int  addr_same_ip(const struct sockaddr_in *a, const struct sockaddr_in *b);

/* 启动时调用一次：忽略 SIGPIPE，对端已关时 send 返回 EPIPE 而不是杀掉进程。 */
void net_ignore_sigpipe(void);

#endif
