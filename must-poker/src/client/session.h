/* session.h —— 客户端和机器人共用的网络部分：发现、连接、心跳、退出 */
#ifndef MUST_SESSION_H
#define MUST_SESSION_H

#include "common/conn.h"
#include "common/messages.h"

#include <netinet/in.h>

/* ---- 局域网发现 [ch8 广播] ---- */
struct found {
    struct sockaddr_in addr;        /* 服务器 IP + TCP 端口 */
    char     server[NAME_CAP * 2];
    unsigned players, tables;
};
int discover(struct found *out, int max, uint16_t port, int wait_ms);   /* 返回找到几台 */

/* ---- 心跳 [ch3] ---- 每秒一个 PING，用最近 32 个算延迟和丢包率 */
#define HB_RING 32
struct heartbeat {
    uint32_t seq;
    struct { uint32_t seq; uint64_t sent_us; int got; } ring[HB_RING];
    double   rtt_ms;                /* 平滑后的往返时延 */
    uint64_t next;
    int      unreachable;           /* 收到 ICMP 端口不可达 */
};

struct session {
    struct conn tcp;
    int         udp;                /* connect 过的 UDP，只收发当前服务器 / 牌桌 */
    struct sockaddr_in server;      /* TCP 对端 */
    uint16_t    lobby_udp, cur_udp;
    uint32_t    player_id, token;
    int         drop_pct;           /* --drop：人为丢弃收到的 UDP，演示牌局不受影响 */
    struct heartbeat hb;
};

int  session_open(struct session *s, const char *host, uint16_t port, char *err, size_t cap);
/* 用一条已经建好（或正在建）的 TCP 连接，网关用 */
void session_adopt(struct session *s, int fd, const struct sockaddr_in *server);
int  session_send(struct session *s, uint8_t type, const struct wbuf *w);   /* w 可为 NULL */
/* password 为空串 = 不带密码 */
int  session_login(struct session *s, const char *name, uint8_t kind, const char *password);
void session_logged_in(struct session *s, const struct m_login_ok *ok);

/* 把 UDP 换到另一个端口：大厅 ↔ 牌桌。先 AF_UNSPEC 断开再 connect [ch3]。 */
void session_udp_to(struct session *s, uint16_t port);
void session_ping(struct session *s, uint64_t now);       /* 到点才发 */
void session_on_udp(struct session *s);
/* 丢包率百分比，*samples 是统计了多少个 PING；还没有样本返回 -1 */
int  session_loss(const struct session *s, int *samples);

/* 优雅退出 [ch6]：QUIT → shutdown(SHUT_WR) → 读到 EOF。
 * 期间收到的 HISTORY_DATA 文本交给 on_text。返回 0 表示正常读到 EOF。 */
int  session_quit(struct session *s, void (*on_text)(const char *text, size_t n));
void session_close(struct session *s);

#endif
