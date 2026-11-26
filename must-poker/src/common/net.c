#include "common/net.h"
#include "common/proto.h"
#include "common/util.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

void net_ignore_sigpipe(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = SIG_IGN;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGPIPE, &sa, NULL);
}

int set_nonblock(int fd)
{
    int fl = fcntl(fd, F_GETFL, 0);
    return fl < 0 ? -1 : fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

/* ---- TCP ---- */

static int bind_addr(struct sockaddr_in *sa, const char *ip, uint16_t port)
{
    memset(sa, 0, sizeof *sa);
    sa->sin_family = AF_INET;
    sa->sin_port = htons(port);
    sa->sin_addr.s_addr = htonl(INADDR_ANY);
    if (ip && ip[0] && inet_pton(AF_INET, ip, &sa->sin_addr) != 1) {
        errno = EADDRNOTAVAIL;
        return -1;
    }
    return 0;
}

int tcp_listen(const char *ip, uint16_t port, int backlog)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;

    /* 服务器重启时旧连接可能还在 TIME_WAIT，不设这个 bind() 会报 EADDRINUSE。 */
    int on = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);

    struct sockaddr_in sa;
    if (bind_addr(&sa, ip, port) < 0 || bind(fd, (struct sockaddr *)&sa, sizeof sa) < 0 ||
        listen(fd, backlog) < 0 || set_nonblock(fd) < 0) {
        int e = errno;
        close(fd);
        errno = e;
        return -1;
    }
    return fd;
}

int tcp_accept(int lfd, struct sockaddr_in *peer)
{
    /* 监听 fd 也是非阻塞的：select 说可读之后、accept 之前，
     * 对方可能已经 RST 掉了，阻塞的 accept 会把整个大厅挂住。 */
    for (;;) {
        socklen_t len = sizeof *peer;
        int fd = accept(lfd, (struct sockaddr *)peer, &len);
        if (fd < 0 && errno == EINTR)
            continue;
        return fd;
    }
}

void tcp_tune(int fd)
{
    int on = 1;
    /* 牌局消息都很小，关掉 Nagle，否则要等 ACK 才发下一个小包。 */
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
    /* 兜底的死连接检测；默认要 2 小时才发现，所以另有 UDP 心跳。 */
    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof on);
}

static void on_alarm(int sig) { (void)sig; }

/* 带超时的 connect：SIGALRM 到点打断它，connect 返回 EINTR。
 * 关键是不要设 SA_RESTART，否则系统会自动重启 connect，闹钟就白响了。 */
static int connect_alarm(int fd, const struct sockaddr *sa, socklen_t len, int timeout_s)
{
    struct sigaction act, old;
    memset(&act, 0, sizeof act);
    act.sa_handler = on_alarm;
    sigemptyset(&act.sa_mask);
    sigaction(SIGALRM, &act, &old);

    alarm((unsigned)timeout_s);
    int rc = connect(fd, sa, len);
    int e = errno;
    alarm(0);
    sigaction(SIGALRM, &old, NULL);

    if (rc < 0 && e == EINTR)
        e = ETIMEDOUT;
    errno = e;
    return rc;
}

int tcp_connect(const char *host, uint16_t port, int timeout_s,
                struct sockaddr_in *peer, char *err, size_t errcap)
{
    char service[8];
    snprintf(service, sizeof service, "%u", (unsigned)port);

    struct addrinfo hints, *list = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    int rc = getaddrinfo(host, service, &hints, &list);
    if (rc != 0) {
        snprintf(err, errcap, "解析 %s 失败：%s", host, gai_strerror(rc));
        return -1;
    }

    int fd = -1;
    snprintf(err, errcap, "%s 没有可用的地址", host);
    for (struct addrinfo *ai = list; ai; ai = ai->ai_next) {   /* 一个名字可能对应多个 IP，逐个试 */
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0)
            continue;
        if (connect_alarm(fd, ai->ai_addr, ai->ai_addrlen, timeout_s) == 0) {
            memcpy(peer, ai->ai_addr, sizeof *peer);
            break;
        }
        snprintf(err, errcap, "连接 %s:%u 失败：%s", host, (unsigned)port, strerror(errno));
        close(fd);
        fd = -1;
    }
    freeaddrinfo(list);
    if (fd >= 0) {
        tcp_tune(fd);
        set_nonblock(fd);
    }
    return fd;
}

int addr_resolve(struct sockaddr_in *out, const char *host, uint16_t port, char *err, size_t errcap)
{
    char service[8];
    struct addrinfo hints, *list = NULL;
    snprintf(service, sizeof service, "%u", (unsigned)port);
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    int rc = getaddrinfo(host, service, &hints, &list);
    if (rc != 0 || !list) {
        snprintf(err, errcap, "解析 %s 失败：%s", host, gai_strerror(rc));
        return -1;
    }
    memcpy(out, list->ai_addr, sizeof *out);
    freeaddrinfo(list);
    return 0;
}

int tcp_connect_start(const struct sockaddr_in *to)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    if (set_nonblock(fd) < 0 ||
        (connect(fd, (const struct sockaddr *)to, sizeof *to) < 0 && errno != EINPROGRESS)) {
        int e = errno;
        close(fd);
        errno = e;
        return -1;
    }
    tcp_tune(fd);
    return fd;
}

int tcp_connect_result(int fd)
{
    int e = 0;
    socklen_t len = sizeof e;
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &len) < 0)
        return errno;
    return e;
}

/* ---- UDP ---- */

int udp_open(void)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd >= 0)
        set_nonblock(fd);
    return fd;
}

int udp_bind(const char *ip, uint16_t port)
{
    int fd = udp_open();
    if (fd < 0)
        return -1;
    /* 这里故意不设 SO_REUSEADDR：UDP 没有 TIME_WAIT，用不着；
     * 设了反而允许误开第二个服务器抢走一半数据报，而且两边都不报错。 */
    struct sockaddr_in sa;
    if (bind_addr(&sa, ip, port) < 0 || bind(fd, (struct sockaddr *)&sa, sizeof sa) < 0) {
        int e = errno;
        close(fd);
        errno = e;
        return -1;
    }
    return fd;
}

uint16_t sock_port(int fd)
{
    struct sockaddr_in sa;
    socklen_t len = sizeof sa;
    if (getsockname(fd, (struct sockaddr *)&sa, &len) < 0)
        return 0;
    return ntohs(sa.sin_port);
}

int udp_connect(int fd, const struct sockaddr_in *to)
{
    return connect(fd, (const struct sockaddr *)to, sizeof *to);
}

int udp_disconnect(int fd)
{
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_UNSPEC;
    if (connect(fd, (struct sockaddr *)&sa, sizeof sa) == 0)
        return 0;
    /* macOS 会返回 EAFNOSUPPORT，但连接关系其实已经解除（实测 getpeername 报 ENOTCONN）。 */
    return errno == EAFNOSUPPORT ? 0 : -1;
}

int udp_enable_broadcast(int fd)
{
    int on = 1;
    return setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &on, sizeof on);
}

/* ---- 多播 ---- */

int mcast_sender(const char *ifaddr)
{
    int fd = udp_open();
    if (fd < 0)
        return -1;
    unsigned char ttl = 1;             /* 不出局域网 [ch1.2 TTL] */
    unsigned char loop = 1;            /* 本机的观战端也要能收到，方便单机演示 */
    setsockopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof ttl);
    setsockopt(fd, IPPROTO_IP, IP_MULTICAST_LOOP, &loop, sizeof loop);
    if (ifaddr && ifaddr[0]) {
        struct in_addr ia;
        if (inet_pton(AF_INET, ifaddr, &ia) != 1 ||
            setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &ia, sizeof ia) < 0) {
            close(fd);
            return -1;
        }
    }
    return fd;
}

int mcast_receiver(const char *group, uint16_t port, const char *ifaddr)
{
    int fd = udp_open();
    if (fd < 0)
        return -1;

    /* 同一台机器上允许开多个观战端：Linux 用 SO_REUSEADDR 就够，
     * macOS / BSD 要 SO_REUSEPORT。 */
    int on = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
#ifdef __APPLE__
    setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &on, sizeof on);
#endif

    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_ANY);
    sa.sin_port = htons(port);

    struct ip_mreq mreq;
    memset(&mreq, 0, sizeof mreq);
    mreq.imr_interface.s_addr = htonl(INADDR_ANY);
    if (inet_pton(AF_INET, group, &mreq.imr_multiaddr) != 1 ||
        (ifaddr && ifaddr[0] && inet_pton(AF_INET, ifaddr, &mreq.imr_interface) != 1) ||
        bind(fd, (struct sockaddr *)&sa, sizeof sa) < 0 ||
        setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof mreq) < 0) {
        int e = errno;
        close(fd);
        errno = e;
        return -1;
    }
    return fd;
}

void mcast_addr(struct sockaddr_in *out, unsigned table_id)
{
    char ip[INET_ADDRSTRLEN];
    snprintf(ip, sizeof ip, MUST_MCAST_FMT, table_id & 0xFFu);
    addr_make(out, ip, (uint16_t)(MUST_LIVE_PORT + table_id));
}

int dedup_seen(struct dedup *d, const struct sockaddr_in *from, uint32_t seq)
{
    const unsigned n = sizeof d->seen / sizeof d->seen[0];
    uint64_t now = now_ms();
    for (unsigned i = 0; i < n; i++)
        if (d->seen[i].at != 0 && now - d->seen[i].at < 5000 && d->seen[i].seq == seq &&
            d->seen[i].ip == from->sin_addr.s_addr && d->seen[i].port == from->sin_port)
            return 1;
    d->seen[d->next % n].ip = from->sin_addr.s_addr;
    d->seen[d->next % n].port = from->sin_port;
    d->seen[d->next % n].seq = seq;
    d->seen[d->next % n].at = now;
    d->next++;
    return 0;
}

/* ---- 地址 ---- */

int addr_make(struct sockaddr_in *out, const char *ip, uint16_t port)
{
    memset(out, 0, sizeof *out);
    out->sin_family = AF_INET;
    out->sin_port = htons(port);
    return inet_pton(AF_INET, ip, &out->sin_addr) == 1 ? 0 : -1;
}

const char *addr_str(const struct sockaddr_in *a, char *buf, size_t cap)
{
    char ip[INET_ADDRSTRLEN] = "?";
    inet_ntop(AF_INET, &a->sin_addr, ip, sizeof ip);
    snprintf(buf, cap, "%s:%u", ip, (unsigned)ntohs(a->sin_port));
    return buf;
}

int addr_same_ip(const struct sockaddr_in *a, const struct sockaddr_in *b)
{
    return a->sin_addr.s_addr == b->sin_addr.s_addr;
}
