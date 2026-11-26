#include "client/session.h"
#include "common/net.h"
#include "common/util.h"

#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

/* ---- 发现 ---- */

static void send_discover(int fd, const struct sockaddr_in *to, uint32_t nonce)
{
    uint8_t body[8], pkt[64];
    struct wbuf w;
    wb_init(&w, body, sizeof body);
    struct m_discover d = { .nonce = nonce };
    enc_discover(&w, &d);
    size_t n = proto_pack(pkt, sizeof pkt, MSG_DISCOVER, 1, w.buf, w.len);
    /* 某块网卡发不出去（没路由、没授权）很常见，忽略，其他目标照发 */
    ssize_t rc = sendto(fd, pkt, n, 0, (const struct sockaddr *)to, sizeof *to);
    (void)rc;
}

int discover(struct found *out, int max, uint16_t port, int wait_ms)
{
    int fd = udp_open();
    if (fd < 0)
        return 0;
    udp_enable_broadcast(fd);
    uint32_t nonce = (uint32_t)getpid() ^ (uint32_t)now_ms();

    struct sockaddr_in to;
    addr_make(&to, "255.255.255.255", port);       /* 受限广播，只从默认网卡出去 */
    send_discover(fd, &to, nonce);
    addr_make(&to, "127.0.0.1", port);             /* 服务器就在本机、没连网时也能找到 */
    send_discover(fd, &to, nonce);

    struct ifaddrs *list = NULL;                   /* 多网卡（如开了 VPN）：逐个网卡发定向广播 */
    if (getifaddrs(&list) == 0) {
        for (struct ifaddrs *i = list; i; i = i->ifa_next) {
            if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET ||
                !(i->ifa_flags & IFF_BROADCAST) || !i->ifa_broadaddr)
                continue;
            memcpy(&to, i->ifa_broadaddr, sizeof to);
            to.sin_port = htons(port);
            send_discover(fd, &to, nonce);
        }
        freeifaddrs(list);
    }

    int n = 0;
    uint64_t end = now_ms() + (uint64_t)wait_ms;
    for (;;) {
        uint64_t now = now_ms();
        if (now >= end || n >= max)
            break;
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(fd, &rfds);
        struct timeval tv = { .tv_sec = (time_t)((end - now) / 1000),
                              .tv_usec = (int)((end - now) % 1000 * 1000) };
        if (select(fd + 1, &rfds, NULL, NULL, &tv) <= 0)
            continue;
        uint8_t pkt[PROTO_UDP_MAX + 1];
        struct sockaddr_in from;
        socklen_t flen = sizeof from;
        ssize_t k = recvfrom(fd, pkt, sizeof pkt, 0, (struct sockaddr *)&from, &flen);
        struct msg_hdr h;
        struct rbuf r;
        struct m_offer o;
        if (k < 0 || proto_unpack_udp(pkt, (size_t)k, &h, &r) < 0 || h.type != MSG_OFFER ||
            dec_offer(&r, &o) < 0 || o.nonce != nonce)
            continue;
        int dup = 0;                               /* 同一台服务器会从多个地址各回一次 */
        for (int i = 0; i < n; i++)
            if (strcmp(out[i].server, o.server) == 0 && ntohs(out[i].addr.sin_port) == o.tcp_port)
                dup = 1;
        if (dup)
            continue;
        out[n].addr = from;                        /* 服务器 IP 就是数据报的来源地址 */
        out[n].addr.sin_port = htons(o.tcp_port);
        out[n].players = o.players;
        out[n].tables = o.tables;
        str_copy(out[n].server, sizeof out[n].server, o.server);
        n++;
    }
    close(fd);
    return n;
}

/* ---- 连接 ---- */

int session_open(struct session *s, const char *host, uint16_t port, char *err, size_t cap)
{
    memset(s, 0, sizeof *s);
    s->udp = -1;
    int fd = tcp_connect(host, port, 5, &s->server, err, cap);
    if (fd < 0)
        return -1;
    conn_init(&s->tcp, fd);
    s->udp = udp_open();
    return 0;
}

void session_adopt(struct session *s, int fd, const struct sockaddr_in *server)
{
    memset(s, 0, sizeof *s);
    s->server = *server;
    conn_init(&s->tcp, fd);
    s->udp = udp_open();
}

int session_send(struct session *s, uint8_t type, const struct wbuf *w)
{
    return conn_send(&s->tcp, type, w ? w->buf : NULL, w ? w->len : 0);
}

int session_login(struct session *s, const char *name, uint8_t kind, const char *password)
{
    struct m_login m = { .kind = kind };
    str_copy(m.name, sizeof m.name, name);
    if (password[0]) {
        m.secret_kind = SECRET_PASSWORD;
        str_copy(m.secret, sizeof m.secret, password);
    }
    uint8_t body[128];
    struct wbuf w;
    wb_init(&w, body, sizeof body);
    enc_login(&w, &m);
    return session_send(s, MSG_LOGIN, &w);
}

void session_logged_in(struct session *s, const struct m_login_ok *ok)
{
    s->player_id = ok->player_id;
    s->token = ok->token;
    s->lobby_udp = ok->udp_port;
    session_udp_to(s, ok->udp_port);
}

/* ---- 心跳 ---- */

void session_udp_to(struct session *s, uint16_t port)
{
    if (s->udp < 0 || port == 0 || port == s->cur_udp)
        return;
    struct sockaddr_in to = s->server;             /* 同一台服务器，只换端口 */
    to.sin_port = htons(port);
    udp_disconnect(s->udp);
    if (udp_connect(s->udp, &to) < 0)
        return;
    s->cur_udp = port;
    memset(&s->hb, 0, sizeof s->hb);               /* 换了对象，统计重新开始 */
}

void session_ping(struct session *s, uint64_t now)
{
    struct heartbeat *hb = &s->hb;
    if (s->cur_udp == 0 || now < hb->next)
        return;
    hb->next = now + 1000;
    hb->seq++;

    uint8_t body[16], pkt[64];
    struct wbuf w;
    wb_init(&w, body, sizeof body);
    struct m_ping m = { .player_id = s->player_id, .token = s->token, .t_ms = (uint32_t)now };
    enc_ping(&w, &m);
    size_t n = proto_pack(pkt, sizeof pkt, MSG_PING, hb->seq, w.buf, w.len);

    hb->ring[hb->seq % HB_RING].seq = hb->seq;
    hb->ring[hb->seq % HB_RING].sent_us = now_us();
    hb->ring[hb->seq % HB_RING].got = 0;
    if (send(s->udp, pkt, n, 0) < 0 && errno == ECONNREFUSED)
        hb->unreachable = 1;       /* connect 过的 UDP 才收得到这个错误：对端端口没人监听 */
}

void session_on_udp(struct session *s)
{
    uint8_t pkt[PROTO_UDP_MAX + 1];
    for (;;) {
        ssize_t n = recv(s->udp, pkt, sizeof pkt, 0);
        if (n < 0) {
            if (errno == ECONNREFUSED)
                s->hb.unreachable = 1;
            return;
        }
        if (s->drop_pct > 0 && rand() % 100 < s->drop_pct)
            continue;                              /* 假装这一包在路上丢了 */
        struct msg_hdr h;
        struct rbuf r;
        struct m_ping m;
        if (proto_unpack_udp(pkt, (size_t)n, &h, &r) < 0 || h.type != MSG_PONG ||
            dec_ping(&r, &m) < 0 || m.token != s->token)
            continue;
        struct heartbeat *hb = &s->hb;
        if (hb->ring[h.seq % HB_RING].seq != h.seq || hb->ring[h.seq % HB_RING].got)
            continue;                              /* 太旧或重复的回应 */
        hb->ring[h.seq % HB_RING].got = 1;
        hb->unreachable = 0;
        double rtt = (double)(now_us() - hb->ring[h.seq % HB_RING].sent_us) / 1000.0;
        hb->rtt_ms = hb->rtt_ms <= 0 ? rtt : hb->rtt_ms * 0.8 + rtt * 0.2;
    }
}

int session_loss(const struct session *s, int *samples)
{
    int sent = 0, lost = 0;
    uint64_t now = now_us();
    for (int i = 0; i < HB_RING; i++) {
        if (s->hb.ring[i].seq == 0)
            continue;
        if (!s->hb.ring[i].got && now - s->hb.ring[i].sent_us < 1000000)
            continue;                              /* 刚发出去、还没回来的不能算丢 */
        sent++;
        lost += !s->hb.ring[i].got;
    }
    *samples = sent;
    return sent ? lost * 100 / sent : -1;
}

/* ---- 退出 ---- */

static int wait_fd(int fd, int for_write, int ms)
{
    fd_set set;
    FD_ZERO(&set);
    FD_SET(fd, &set);
    struct timeval tv = { .tv_sec = ms / 1000, .tv_usec = ms % 1000 * 1000 };
    return select(fd + 1, for_write ? NULL : &set, for_write ? &set : NULL, NULL, &tv);
}

int session_quit(struct session *s, void (*on_text)(const char *text, size_t n))
{
    static struct frame f;
    if (s->tcp.fd < 0 || session_send(s, MSG_QUIT, NULL) < 0)
        return -1;
    while (s->tcp.tx_len > 0)
        if (wait_fd(s->tcp.fd, 1, 2000) <= 0 || conn_flush(&s->tcp) < 0)
            return -1;

    shutdown(s->tcp.fd, SHUT_WR);                  /* 我说完了，但还要听你说 */

    s->tcp.rx.resync = 1;
    uint64_t end = now_ms() + 5000;
    while (now_ms() < end) {
        while (conn_next(&s->tcp, &f) == 1)
            if (f.hdr.type == MSG_HISTORY_DATA && f.hdr.length >= 2 && on_text)
                on_text((const char *)f.payload + 2, f.hdr.length - 2u);
        if (wait_fd(s->tcp.fd, 0, 500) <= 0)
            continue;
        int n = conn_fill(&s->tcp);
        if (n == 0)
            return 0;                              /* 读到 EOF：对方也说完了 */
        if (n == -1)
            return -1;
    }
    return -1;
}

void session_close(struct session *s)
{
    conn_close(&s->tcp);
    if (s->udp >= 0)
        close(s->udp);
    s->udp = -1;
}
