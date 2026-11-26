/* gateway.c —— 网关进程：让浏览器也能玩
 *
 * 浏览器只会 HTTP 和 WebSocket，不能直接用 TCP、UDP，也收不到多播。网关站在中间：
 *
 *   浏览器 ⇄ (HTTP / WebSocket) ⇄ 网关 ⇄ (TCP) ⇄ 大厅、牌桌
 *   牌桌 → (本机 UDP 多播) → 网关 → (WebSocket) → 看直播的浏览器
 *
 * 单线程，一个 select 管住所有连接 [ch7]。大厅完全不知道有网关这回事：
 * 每个网页玩家在它看来就是一个普通客户端，有自己的 TCP 连接和 UDP 心跳。
 *
 * 会话（struct sess）和浏览器连接（struct web）是分开的两样东西：
 * 刷新页面、断网，只是 web 没了；sess 和它到大厅的 TCP 还在，浏览器回来再接上。 */
#include "gateway/gateway.h"
#include "client/session.h"
#include "common/hash.h"
#include "common/net.h"
#include "common/util.h"
#include "gateway/gwproto.h"
#include "gateway/http.h"
#include "gateway/ws.h"
#include "game/holdem.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define WEBS_MAX     256
#define SESS_MAX     100        /* 大厅总共 128 个名额，留一些给机器人和终端客户端 */
#define BOTS_MAX     24
#define RX_CAP       (16 * 1024)
#define TX_CAP       (96 * 1024)
#define MSG_CAP      (PROTO_HDR_LEN + PROTO_MAX_PAYLOAD)
#define JOURNAL_CAP  (32 * 1024)
#define STATE_CAP    1024
#define CHAT_KEEP    12
#define CHAT_FRAME   400
#define IP_WS_MAX    80         /* 一个 IP 最多几条 WebSocket：教室里几十人可能共用一个出口 IP */
#define IP_SESS_MAX  60
#define IP_REQ_MAX   3000       /* 一个 IP 一口气最多几个 HTTP 请求：第一次打开网页要三十多个，全班同时点邀请就是上千个 */
#define IP_REQ_RATE  150        /* 用掉之后每秒恢复几个 */

#define HTTP_HEAD_MS    10000   /* 这么久还没发完请求头就断开（慢速攻击） */
#define HTTP_IDLE_MS    15000   /* keep-alive 空闲多久断开 */
#define LINGER_MS       2000    /* 发完之后等对方先关，免得 close 变成 RST */
#define WS_PING_MS      20000
#define WS_DEAD_MS      60000
#define UP_LOGIN_MS     8000    /* 连大厅 + 登录总共最多等多久 */
#define UP_QUIT_MS      3000
#define RELOGIN_GAP_MS  300
#define RELOGIN_TRIES   10
#define PULSE_MS        2000
#define LIVE_FRESH_MS   3500    /* 牌桌每秒至少发一份快照，这么久没有就是打完了 */

/* ---- 数据 ---- */

enum wstate { W_FREE = 0, W_HTTP, W_FILE, W_WS, W_LINGER };

struct sess;
struct web {
    enum wstate st;
    int      fd, broken;
    uint32_t ip;                 /* 限流按它算 */
    uint64_t since, last_rx, last_ping, linger_until;
    uint8_t  rx[RX_CAP];
    size_t   rx_len;
    uint8_t  tx[TX_CAP];
    size_t   tx_len;
    int      want_shutdown;      /* 发完就 shutdown(SHUT_WR)，进入 W_LINGER */
    int      file, keep_alive;   /* W_FILE：正在发的文件 */
    size_t   file_left;
    uint8_t  msg[MSG_CAP];       /* 正在拼的分片消息 */
    size_t   msg_len;
    int      msg_open;
    uint32_t seq;
    double   bucket, chat_bucket;
    uint64_t bucket_at;
    struct sess *s;
    int      watch;              /* 在看哪一桌，0 = 没看 */
};

enum ustate { U_NONE = 0, U_CONNECTING, U_HELLO, U_LOGIN, U_READY, U_QUIT, U_WAIT };

struct sess {
    int         used, dead, named;       /* named：登录成功过，token 有效 */
    char        token[33];
    char        name[NAME_CAP];
    char        secret[SECRET_CAP];      /* 登录时用完就抹掉 */
    uint8_t     secret_kind;
    uint8_t     key[LOGIN_KEY_LEN];      /* 重新登录用，不必存密码 */
    enum ustate up;
    uint64_t    up_since;
    int         relogin, tries, eof, shut;
    struct session c;                    /* 到大厅 / 牌桌的 TCP 和 UDP 心跳 */
    struct web *w;                       /* NULL = 浏览器不在 */
    uint32_t    ip;                      /* 登录时的 IP */
    uint64_t    gone_at;
    int         away;                    /* 已经告诉牌桌他走了 */

    /* 从转发的消息里顺便看出来的状态 */
    int         in_table;                /* 0 大厅 1 等开打 2 比赛中 */
    uint8_t     table, seat, nseats, max_seats;
    int         owner, my_turn;
    uint8_t     turn_flags;
    uint64_t    turn_at;

    /* 给刷新回来的浏览器重放：登录结果 + 这一手开始时的桌况 + 这一手的所有消息 */
    uint8_t     hello_ok[128], base[STATE_CAP], last[STATE_CAP], jr[JOURNAL_CAP];
    size_t      hello_ok_len, base_len, last_len, jr_len;
    uint8_t     chat[CHAT_KEEP][CHAT_FRAME];
    uint16_t    chat_len[CHAT_KEEP];
    unsigned    chat_n;
    uint32_t    tcp_tx, tcp_rx, udp_tx, udp_rx;
};

struct live {                            /* 一桌的直播 */
    int      fd;
    uint32_t epoch, seq;
    uint64_t at;
    uint8_t  pkt[PROTO_UDP_MAX];
    size_t   len;
    uint32_t hand_no, pot, bb;
    uint16_t udp_port;
    uint8_t  nseats, alive;
    char     name[NAME_CAP];
    struct sockaddr_in from;             /* 快照是从哪个 socket 发来的，弹幕必须来自同一个 */
    struct dedup dup;
};

struct bot { pid_t pid; int table; char name[NAME_CAP]; };

struct ipslot { uint32_t ip; double conn, login; uint64_t at; };

static const struct gw_cfg *cfg;
static struct web    W[WEBS_MAX];
static struct sess   S[SESS_MAX];
static struct live   L[TABLES_MAX + 1];  /* 0 号是跑马灯 */
static struct bot    B[BOTS_MAX];
static struct ipslot IP[256];
static int lfd = -1, dfd = -1;           /* 监听；问大厅在线人数用的 UDP */
static struct sockaddr_in lobby, mcast_src;
static char g_host[NAME_CAP * 2];
static uint64_t offer_at;
static struct m_offer offer;
static struct frame g_frame;
static uint8_t g_buf[PROTO_MAX_PAYLOAD];

static volatile sig_atomic_t g_stop, g_child;
static void on_stop(int sig)  { (void)sig; g_stop = 1; }
static void on_child(int sig) { (void)sig; g_child = 1; }

static struct wbuf new_wbuf(void)
{
    struct wbuf w;
    wb_init(&w, g_buf, sizeof g_buf);
    return w;
}

/* ---- 限流 ---- */

static struct ipslot *ip_slot(uint32_t ip)
{
    uint64_t now = now_ms();
    struct ipslot *old = &IP[0];
    for (size_t i = 0; i < sizeof IP / sizeof IP[0]; i++) {
        if (IP[i].ip == ip && IP[i].at) {
            double dt = (double)(now - IP[i].at) / 1000.0;
            IP[i].conn += dt * IP_REQ_RATE;
            IP[i].login += dt * 1;
            if (IP[i].conn > IP_REQ_MAX) IP[i].conn = IP_REQ_MAX;
            if (IP[i].login > 60) IP[i].login = 60;
            IP[i].at = now;
            return &IP[i];
        }
        if (IP[i].at < old->at)
            old = &IP[i];
    }
    old->ip = ip;
    old->conn = IP_REQ_MAX;
    old->login = 60;
    old->at = now;
    return old;
}

static int take(double *bucket, double n)
{
    if (*bucket < n)
        return -1;
    *bucket -= n;
    return 0;
}

/* ---- 浏览器连接：发送 ---- */

static void web_flush(struct web *w)
{
    for (;;) {
        while (w->tx_len > 0) {
            ssize_t n = send(w->fd, w->tx, w->tx_len, 0);
            if (n > 0) {
                memmove(w->tx, w->tx + n, w->tx_len - (size_t)n);
                w->tx_len -= (size_t)n;
            } else if (n < 0 && errno == EINTR) {
                continue;
            } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                return;                /* 等 select 说可写 */
            } else {
                w->broken = 1;
                return;
            }
        }
        if (w->st != W_FILE)
            break;
        if (w->file_left == 0) {       /* 文件发完了 */
            close(w->file);
            w->file = -1;
            w->st = W_HTTP;
            w->since = now_ms();
            if (!w->keep_alive)
                w->want_shutdown = 1;
            break;
        }
        size_t want = w->file_left < TX_CAP ? w->file_left : TX_CAP;
        ssize_t k = read(w->file, w->tx, want);
        if (k <= 0) {                  /* 文件在发送途中被改短了：已经说好的长度凑不齐，只能断开 */
            w->broken = 1;
            return;
        }
        w->tx_len = (size_t)k;
        w->file_left -= (size_t)k;
    }
    if (w->want_shutdown && w->tx_len == 0 && w->st != W_LINGER) {
        /* 不直接 close：接收缓冲里还有没读的数据时 close 会发 RST，对方可能连回应都收不到。
         * 先 shutdown(SHUT_WR)，再把对方剩下的话读完 [ch6 half-close]。 */
        shutdown(w->fd, SHUT_WR);
        w->st = W_LINGER;
        w->linger_until = now_ms() + LINGER_MS;
    }
}

static int web_put(struct web *w, const void *data, size_t n)
{
    if (w->broken || TX_CAP - w->tx_len < n)
        return -1;
    memcpy(w->tx + w->tx_len, data, n);
    w->tx_len += n;
    return 0;
}

/* droppable：直播这类会被下一份覆盖的消息，对方收得慢就不发了；
 * 其余消息丢不得，发不进去只能断开，让它重连后靠重放补齐。 */
static void web_ws(struct web *w, int op, const void *data, size_t n, int droppable)
{
    uint8_t h[10];
    size_t hn = ws_head(h, op, n);
    if (w->st != W_WS || w->broken || w->want_shutdown)
        return;
    if (droppable && w->tx_len > TX_CAP / 2)
        return;
    if (TX_CAP - w->tx_len < hn + n) {
        if (!droppable)
            w->broken = 1;
        return;
    }
    web_put(w, h, hn);
    web_put(w, data, n);
    web_flush(w);
}

static void ws_bye(struct web *w, int code)
{
    uint8_t c[2] = { (uint8_t)(code >> 8), (uint8_t)code };
    web_ws(w, WS_CLOSE, c, 2, 0);
    w->want_shutdown = 1;
    web_flush(w);
}

/* 发一帧给浏览器（网关自己编号） */
static void web_frame(struct web *w, uint8_t type, const void *payload, size_t n, int droppable)
{
    uint8_t pkt[MSG_CAP];
    size_t len = proto_pack(pkt, sizeof pkt, type, ++w->seq, payload, n);
    if (len > 0)
        web_ws(w, WS_BIN, pkt, len, droppable);
}

static void gw_error(struct web *w, uint8_t code, const char *text)
{
    struct wbuf b = new_wbuf();
    put_u8(&b, code);
    put_str(&b, text);
    web_frame(w, GW_ERROR, b.buf, b.len, 0);
}

static void gw_gone(struct web *w, uint8_t why, const char *text)
{
    struct wbuf b = new_wbuf();
    put_u8(&b, why);
    put_str(&b, text);
    web_frame(w, GW_GONE, b.buf, b.len, 0);
}

static void login_err(struct web *w, uint8_t code, const char *text)
{
    struct m_error m = { .code = code };
    str_copy(m.text, sizeof m.text, text);
    struct wbuf b = new_wbuf();
    enc_error(&b, &m);
    web_frame(w, MSG_LOGIN_ERR, b.buf, b.len, 0);
}

/* ---- 会话 ---- */

static struct sess *sess_new(void)
{
    for (int i = 0; i < SESS_MAX; i++)
        if (!S[i].used) {
            memset(&S[i], 0, sizeof S[i]);
            S[i].used = 1;
            S[i].c.tcp.fd = -1;
            S[i].c.udp = -1;
            S[i].seat = 0xFF;
            return &S[i];
        }
    return NULL;
}

/* 真正释放放到主循环末尾，避免遍历途中改表 */
static void sess_kill(struct sess *s, uint8_t why, const char *text)
{
    if (s->dead)
        return;
    if (s->w) {
        if (why)
            gw_gone(s->w, why, text);
        s->w->s = NULL;
        s->w = NULL;
    }
    s->dead = 1;
}

static int up_connect(struct sess *s)
{
    int fd = tcp_connect_start(&lobby);
    if (fd < 0 || fd >= FD_SETSIZE) {
        if (fd >= 0)
            close(fd);
        return -1;
    }
    int udp = s->c.udp;                /* 重新登录时沿用原来的 UDP socket */
    session_adopt(&s->c, fd, &lobby);
    if (udp >= 0) {
        close(s->c.udp);
        s->c.udp = udp;
    }
    if (s->c.udp >= FD_SETSIZE) {
        close(s->c.udp);
        s->c.udp = -1;
    }
    s->up = U_CONNECTING;
    s->up_since = now_ms();
    s->eof = s->shut = 0;
    return 0;
}

static void up_send(struct sess *s, uint8_t type, const void *payload, size_t n)
{
    if (conn_send(&s->c.tcp, type, payload, n) == 0)
        s->tcp_tx++;
}

static void up_login(struct sess *s)
{
    struct m_login m = { .kind = KIND_HUMAN, .secret_kind = s->secret_kind };
    str_copy(m.name, sizeof m.name, s->name);
    if (s->relogin) {
        m.secret_kind = SECRET_KEY;
        hex_encode(s->key, sizeof s->key, m.secret);
    } else {
        str_copy(m.secret, sizeof m.secret, s->secret);
    }
    struct wbuf b = new_wbuf();
    enc_login(&b, &m);
    up_send(s, MSG_LOGIN, b.buf, b.len);
    memset(g_buf, 0, b.len);
    s->up = U_LOGIN;
}

static void forget_secret(struct sess *s)
{
    volatile char *p = s->secret;      /* volatile：防止编译器认为“反正不再读”而省掉 */
    for (size_t i = 0; i < sizeof s->secret; i++)
        p[i] = 0;
}

static void reset_table(struct sess *s)
{
    s->in_table = 0;
    s->table = 0;
    s->seat = 0xFF;
    s->owner = s->my_turn = s->away = 0;
    s->base_len = s->last_len = s->jr_len = 0;
}

/* ---- 重放 ---- */

static size_t pack_frame(uint8_t *out, size_t cap, const struct frame *f)
{
    return proto_pack(out, cap, f->hdr.type, f->hdr.seq, f->payload, f->hdr.length);
}

static void journal(struct sess *s, const struct frame *f)
{
    uint8_t pkt[MSG_CAP];
    size_t n = pack_frame(pkt, sizeof pkt, f);
    if (n == 0 || n > JOURNAL_CAP - s->jr_len)
        return;                        /* 一手牌的消息到不了 32 KB；万一到了，刷新后只是少几步动作 */
    memcpy(s->jr + s->jr_len, pkt, n);
    s->jr_len += n;
}

static void keep_chat(struct sess *s, const struct frame *f)
{
    unsigned i = s->chat_n++ % CHAT_KEEP;
    s->chat_len[i] = (uint16_t)pack_frame(s->chat[i], CHAT_FRAME, f);
}

static void replay_bytes(struct web *w, const uint8_t *p, size_t n)
{
    while (n >= PROTO_HDR_LEN) {       /* 一条 WebSocket 消息装一帧，所以按帧头拆开发 */
        struct msg_hdr h;
        if (proto_unpack_hdr(p, &h) != PROTO_OK || n < PROTO_HDR_LEN + (size_t)h.length)
            return;
        size_t k = PROTO_HDR_LEN + (size_t)h.length;
        web_ws(w, WS_BIN, p, k, 0);
        p += k;
        n -= k;
    }
}

static void send_session(struct web *w, const struct sess *s)
{
    struct wbuf b = new_wbuf();
    put_str(&b, s->token);
    put_str(&b, s->name);
    web_frame(w, GW_SESSION, b.buf, b.len, 0);
}

/* 浏览器走没走，只有网关知道：到牌桌的 TCP 一直替他留着。走 TCP 说，不靠 UDP 心跳猜，
 * 因为这会让牌桌关门，而 UDP 不许影响牌局。 */
static void tell_presence(struct sess *s, int here)
{
    uint8_t body = (uint8_t)here;
    s->away = !here;
    up_send(s, MSG_PRESENCE, &body, 1);
}

static void attach(struct sess *s, struct web *w)
{
    if (s->w && s->w != w) {
        gw_gone(s->w, GONE_TAKEN, "你在另一个页面打开了这个账号，这里已断开");
        s->w->s = NULL;
    }
    s->w = w;
    w->s = s;
    s->gone_at = 0;
    if (s->away && s->up == U_READY)
        tell_presence(s, 1);
    send_session(w, s);

    struct wbuf b = new_wbuf();
    put_u8(&b, s->up != U_READY);
    put_u32(&b, s->turn_at ? (uint32_t)(now_ms() - s->turn_at) : 0);
    web_frame(w, GW_RESUMED, b.buf, b.len, 0);
    replay_bytes(w, s->hello_ok, s->hello_ok_len);
    for (unsigned i = s->chat_n > CHAT_KEEP ? s->chat_n - CHAT_KEEP : 0; i < s->chat_n; i++)
        replay_bytes(w, s->chat[i % CHAT_KEEP], s->chat_len[i % CHAT_KEEP]);
    replay_bytes(w, s->base, s->base_len);
    replay_bytes(w, s->jr, s->jr_len);
    web_frame(w, GW_REPLAYED, NULL, 0, 0);
    LOGI("%s 接回会话", s->name);
}

static void new_token(struct sess *s)
{
    uint8_t r[16];
    if (os_random(r, sizeof r) < 0)
        abort();                       /* 会话号可预测等于谁都能冒充 */
    hex_encode(r, sizeof r, s->token);
}

static void detach(struct web *w)
{
    struct sess *s = w->s;
    w->s = NULL;
    if (!s)
        return;
    s->w = NULL;
    s->gone_at = now_ms();
    if (!s->named)
        sess_kill(s, 0, NULL);         /* 还没登录成功就走了 */
    else
        LOGI("%s 的浏览器断开，会话先留着", s->name);
}

/* ---- 上游消息 → 浏览器 ---- */

static void forward(struct sess *s, const struct frame *f)
{
    uint8_t pkt[MSG_CAP];
    size_t n = pack_frame(pkt, sizeof pkt, f);
    if (s->w && n > 0)
        web_ws(s->w, WS_BIN, pkt, n, 0);
}

static void on_login_result(struct sess *s, const struct frame *f)
{
    struct rbuf r;
    rb_init(&r, f->payload, f->hdr.length);

    if (f->hdr.type == MSG_LOGIN_OK) {
        struct m_login_ok m;
        if (dec_login_ok(&r, &m) < 0) {
            sess_kill(s, GONE_UPSTREAM, "大厅回应的格式不对");
            return;
        }
        forget_secret(s);
        memcpy(s->key, m.key, sizeof s->key);
        session_logged_in(&s->c, &m);
        s->up = U_READY;
        s->relogin = s->tries = 0;
        reset_table(s);

        /* 密钥是给网关重新登录用的，浏览器用不着，抹掉再转发 */
        memset(m.key, 0, sizeof m.key);
        struct wbuf b = new_wbuf();
        enc_login_ok(&b, &m);
        s->hello_ok_len = proto_pack(s->hello_ok, sizeof s->hello_ok, MSG_LOGIN_OK, f->hdr.seq,
                                     b.buf, b.len);
        if (!s->named) {
            s->named = 1;
            new_token(s);
            if (s->w)
                send_session(s->w, s);
            LOGI("%s 从网页登录", s->name);
        }
        if (s->w)
            replay_bytes(s->w, s->hello_ok, s->hello_ok_len);
        return;
    }

    struct m_error m;
    if (f->hdr.type != MSG_LOGIN_ERR || dec_error(&r, &m) < 0)
        return;
    if (s->relogin) {
        if (m.code == ERR_NAME_TAKEN && ++s->tries < RELOGIN_TRIES) {
            conn_close(&s->c.tcp);     /* 大厅可能还没看到旧连接关闭，过一会儿再试 */
            s->up = U_WAIT;
            s->up_since = now_ms();
        } else {
            sess_kill(s, GONE_UPSTREAM, m.text);
        }
        return;
    }
    forget_secret(s);
    if (m.code == ERR_NAME_TAKEN && s->w) {
        /* 大厅先核对密码再查在线，所以走到这里说明密码是对的。
         * 如果在线的就是本网关的另一个会话（换了台设备登录），直接接过来。 */
        for (int i = 0; i < SESS_MAX; i++)
            if (S[i].used && !S[i].dead && S[i].named && &S[i] != s && strcmp(S[i].name, s->name) == 0) {
                struct web *w = s->w;
                s->w = NULL;
                w->s = NULL;
                new_token(&S[i]);      /* 旧设备手里的会话号作废 */
                attach(&S[i], w);
                sess_kill(s, 0, NULL);
                return;
            }
    }
    forward(s, f);
    if (s->w)
        s->w->s = NULL;                /* 浏览器连接还在，可以接着试下一次 */
    s->w = NULL;
    sess_kill(s, 0, NULL);
}

static void on_table_state(struct sess *s, const struct frame *f)
{
    struct rbuf r;
    struct m_table_state m;
    rb_init(&r, f->payload, f->hdr.length);
    if (dec_table_state(&r, &m) < 0)
        return;
    s->table = m.table_id;
    s->nseats = m.nseats;
    s->max_seats = m.max_seats;
    s->owner = 0;
    for (int i = 0; i < m.nseats; i++)
        if (m.seat[i].player_id == s->c.player_id) {
            s->seat = m.seat[i].seat;
            s->owner = m.seat[i].seat == m.owner_seat;
        }
    s->last_len = pack_frame(s->last, sizeof s->last, f);
    if (m.state == TABLE_WAITING) {
        s->in_table = 1;
        s->jr_len = 0;
        memcpy(s->base, s->last, s->last_len);
        s->base_len = s->last_len;
    } else {
        s->in_table = 2;
        session_udp_to(&s->c, m.udp_port);     /* 心跳从大厅换到牌桌进程 */
        if (s->jr_len == 0) {                  /* 还没开始第一手 */
            memcpy(s->base, s->last, s->last_len);
            s->base_len = s->last_len;
        } else {
            journal(s, f);
        }
    }
}

static void on_up_frame(struct sess *s, const struct frame *f)
{
    s->tcp_rx++;
    if (s->up == U_HELLO) {
        if (f->hdr.type == MSG_HELLO)
            up_login(s);
        return;
    }
    if (s->up == U_LOGIN) {
        on_login_result(s, f);
        return;
    }
    if (s->up != U_READY)
        return;                        /* 正在退出：剩下的话不用听了 */

    switch (f->hdr.type) {
    case MSG_TABLE_STATE:
        on_table_state(s, f);
        break;
    case MSG_HAND_START:               /* 新的一手：从这里重新记 */
        memcpy(s->base, s->last, s->last_len);
        s->base_len = s->last_len;
        s->jr_len = 0;
        s->my_turn = 0;
        s->turn_at = 0;
        journal(s, f);
        break;
    case MSG_YOUR_TURN: {
        struct rbuf r;
        struct m_turn m;
        rb_init(&r, f->payload, f->hdr.length);
        if (dec_turn(&r, &m) == 0) {
            s->turn_at = now_ms();
            s->my_turn = m.seat == s->seat;
            s->turn_flags = m.flags;
        }
        journal(s, f);
        break;
    }
    case MSG_PLAYER_ACTION:
        if (f->hdr.length > 0 && f->payload[0] == s->seat)
            s->my_turn = 0;
        journal(s, f);
        break;
    case MSG_HOLE_CARDS:
    case MSG_COMMUNITY_CARDS:
    case MSG_SHOWDOWN:
    case MSG_POT_AWARD:
    case MSG_SHOW_CARDS:
        journal(s, f);
        break;
    case MSG_HAND_END:                 /* 记下时刻：刷新回来要知道选亮不亮还剩几秒 */
        s->turn_at = now_ms();
        s->my_turn = 0;
        journal(s, f);
        break;
    case MSG_TABLE_CLOSED: {           /* 留着这一条和最后的桌况：在名次页刷新，还知道是哪一桌、第几名 */
        size_t n = s->last_len;
        reset_table(s);
        memcpy(s->base, s->last, n);
        s->base_len = n;
        s->turn_at = 0;
        journal(s, f);
        session_udp_to(&s->c, s->c.lobby_udp);
        break;
    }
    case MSG_CHAT:
        keep_chat(s, f);
        break;
    default:
        break;
    }
    forward(s, f);
}

static void on_up_readable(struct sess *s)
{
    int n = conn_fill(&s->c.tcp);
    int rc;
    while (!s->dead && s->c.tcp.fd >= 0 && (rc = conn_next(&s->c.tcp, &g_frame)) != 0) {
        if (rc < 0)
            s->c.tcp.rx.resync = 1;    /* 牌桌进程被杀时可能只发出半帧，跳到下一帧 */
        else
            on_up_frame(s, &g_frame);
    }
    if (s->dead || (n != 0 && n != -1))
        return;
    if (s->up == U_QUIT)
        s->eof = 1;
    else if (s->up != U_WAIT)
        sess_kill(s, GONE_UPSTREAM, "游戏服务器断开了连接");
}

/* ---- 机器人：fork + exec [ch6] ---- */

static const char *const BOT_NAMES[] = {
    "杏仁饼", "凤凰卷", "花生糖", "蛋卷", "纽结糖", "肉切酥", "葡挞", "猪扒包",
    "水蟹粥", "木糠布丁", "马介休", "姜撞奶", "竹升面", "绿豆饼", "核桃酥", "芝麻糖"
};
#define NBOT_NAMES ((int)(sizeof BOT_NAMES / sizeof BOT_NAMES[0]))

static int bots_at(int table)
{
    int n = 0;
    for (int i = 0; i < BOTS_MAX; i++)
        n += B[i].pid > 0 && B[i].table == table;
    return n;
}

static void add_bot(struct sess *s, int style)
{
    if (s->in_table != 1 || !s->owner) {
        gw_error(s->w, GWE_STATE, "只有房主能在开打前加机器人");
        return;
    }
    if (s->nseats >= s->max_seats || bots_at(s->table) >= s->max_seats - 1) {
        gw_error(s->w, GWE_BOT, "这张桌子坐满了");
        return;
    }
    struct bot *b = NULL;
    for (int i = 0; i < BOTS_MAX && !b; i++)
        if (B[i].pid <= 0)
            b = &B[i];
    if (!b) {
        gw_error(s->w, GWE_BOT, "机器人都在别的桌上忙，等一会儿再加");
        return;
    }
    uint32_t pick;
    if (os_random(&pick, sizeof pick) < 0)
        pick = (uint32_t)now_ms();
    char name[NAME_CAP] = "";
    for (int k = 0; k < NBOT_NAMES * 2 && !name[0]; k++) {
        char t[NAME_CAP];
        snprintf(t, sizeof t, k < NBOT_NAMES ? "%s" : "%s2", BOT_NAMES[(pick + (uint32_t)k) % NBOT_NAMES]);
        int busy = 0;
        for (int i = 0; i < BOTS_MAX; i++)
            busy |= B[i].pid > 0 && strcmp(B[i].name, t) == 0;
        if (!busy)
            str_copy(name, sizeof name, t);
    }

    char host[INET_ADDRSTRLEN], port[8], table[8];
    inet_ntop(AF_INET, &lobby.sin_addr, host, sizeof host);
    snprintf(port, sizeof port, "%u", (unsigned)ntohs(lobby.sin_port));
    snprintf(table, sizeof table, "%u", (unsigned)s->table);

    fflush(NULL);
    pid_t pid = fork();
    if (pid < 0) {
        gw_error(s->w, GWE_BOT, "加机器人失败，稍后再试");
        LOGW("fork：%s", strerror(errno));
        return;
    }
    if (pid == 0) {
        /* 子进程马上就变成另一个程序，网关的几百个 fd 一个都不该带过去：
         * 不关的话，浏览器断开后连接的引用计数不归零，对方等不到 FIN [ch6]。 */
        for (int fd = 3; fd < FD_SETSIZE; fd++)
            close(fd);
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sigemptyset(&sa.sa_mask);
        sa.sa_handler = SIG_DFL;
        sigaction(SIGINT, &sa, NULL);
        sigaction(SIGTERM, &sa, NULL);
        sigaction(SIGCHLD, &sa, NULL);
        execl(cfg->bot_path, "bot", "-h", host, "-p", port, "-n", name, "-j", table,
              "-s", style ? "udp" : "tcp", "-d", "1500", (char *)NULL);
        _exit(127);                    /* exec 失败才会走到这里 */
    }
    b->pid = pid;
    b->table = s->table;
    str_copy(b->name, sizeof b->name, name);
    LOGI("%s 给第 %u 桌加了机器人 %s（pid %ld）", s->name, (unsigned)s->table, name, (long)pid);
}

static void del_bot(struct sess *s, const char *name)
{
    if (s->in_table == 1 && s->owner)
        for (int i = 0; i < BOTS_MAX; i++)
            if (B[i].pid > 0 && B[i].table == s->table && strcmp(B[i].name, name) == 0) {
                kill(B[i].pid, SIGTERM);
                return;
            }
    gw_error(s->w, GWE_BOT, "这个机器人不能移走");
}

static void reap_bots(void)
{
    int status;
    pid_t pid;
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0)
        for (int i = 0; i < BOTS_MAX; i++)
            if (B[i].pid == pid) {
                if (WIFEXITED(status) && WEXITSTATUS(status) == 127)
                    LOGE("启动不了机器人程序 %s", cfg->bot_path);
                memset(&B[i], 0, sizeof B[i]);
            }
}

/* ---- 浏览器请求 ---- */

static void do_login(struct web *w, const uint8_t *payload, size_t n)
{
    struct rbuf r;
    struct m_login m;
    rb_init(&r, payload, n);
    if (w->s) {
        login_err(w, ERR_STATE, "已经登录了");
        return;
    }
    if (dec_login(&r, &m) < 0) {
        login_err(w, ERR_NAME, "名字要 1～24 字节（8 个汉字以内），不能有空格");
        return;
    }
    if (m.secret_kind != SECRET_PASSWORD || !m.secret[0]) {
        login_err(w, ERR_PASSWORD, "请填写密码");
        return;
    }
    if (take(&ip_slot(w->ip)->login, 1) < 0) {
        login_err(w, ERR_FULL, "登录太频繁了，过几秒再试");
        return;
    }
    int same_ip = 0;
    for (int i = 0; i < SESS_MAX; i++)
        same_ip += S[i].used && !S[i].dead && S[i].ip == w->ip;
    struct sess *s = same_ip < IP_SESS_MAX ? sess_new() : NULL;
    if (!s) {
        login_err(w, ERR_FULL, "人数已满，请稍后再来");
        return;
    }
    s->ip = w->ip;
    str_copy(s->name, sizeof s->name, m.name);
    str_copy(s->secret, sizeof s->secret, m.secret);
    s->secret_kind = SECRET_PASSWORD;
    s->w = w;
    w->s = s;
    if (up_connect(s) < 0) {
        login_err(w, ERR_INTERNAL, "连不上游戏服务器，请稍后再试");
        w->s = NULL;
        s->w = NULL;
        sess_kill(s, 0, NULL);
    }
}

static void do_resume(struct web *w, struct rbuf *r)
{
    char token[64];
    get_str(r, token, sizeof token);
    int steal = get_u8(r);
    if (r->err || w->s)
        return;
    if (strlen(token) == 32)
        for (int i = 0; i < SESS_MAX; i++)
            if (S[i].used && !S[i].dead && S[i].named && equal_ct(S[i].token, token, 32)) {
                if (S[i].w && !steal)
                    gw_gone(w, GONE_BUSY, "这个账号正在另一个页面使用");
                else
                    attach(&S[i], w);
                return;
            }
    gw_gone(w, GONE_UNKNOWN, "登录已过期，请重新登录");
}

/* 离开比赛：这条 TCP 在牌桌进程手里，要回大厅就得先向牌桌告别，再重新连大厅 */
static void do_exit(struct sess *s)
{
    if (s->up != U_READY || s->in_table != 2) {
        gw_error(s->w, GWE_STATE, "现在不在比赛中");
        return;
    }
    up_send(s, MSG_QUIT, NULL, 0);
    s->up = U_QUIT;
    s->up_since = now_ms();
    s->relogin = 1;
    s->tries = 0;
}

static void do_logout(struct web *w)
{
    struct sess *s = w->s;
    if (!s)
        return;
    gw_gone(w, GONE_LOGOUT, "已退出登录");
    w->s = NULL;
    s->w = NULL;
    s->named = 0;                      /* 会话号立刻作废；到大厅的连接在后台按半关闭收尾 */
    if (s->up == U_READY) {
        up_send(s, MSG_QUIT, NULL, 0);
        s->up = U_QUIT;
        s->up_since = now_ms();
        s->relogin = 0;
    } else {
        sess_kill(s, 0, NULL);
    }
}

static int logged_in(const struct web *w) { return w->s && w->s->named; }

static void do_watch(struct web *w, struct rbuf *r)
{
    int t = get_u8(r);
    if (r->err || t > TABLES_MAX)
        return;
    if (t > 0 && !logged_in(w)) {
        gw_error(w, GWE_STATE, "登录之后才能看直播");
        return;
    }
    w->watch = t;
    if (t > 0 && L[t].len > 0 && now_ms() - L[t].at < LIVE_FRESH_MS)
        web_ws(w, WS_BIN, L[t].pkt, L[t].len, 1);   /* 先给一份最近的，不用干等下一包 */
}

static void do_danmaku(struct web *w, struct rbuf *r)
{
    struct m_danmaku m;
    get_str(r, m.text, sizeof m.text);
    if (!logged_in(w)) {
        gw_error(w, GWE_STATE, "登录之后才能发弹幕");
        return;
    }
    if (r->err || !m.text[0] || w->watch < 1)
        return;
    struct live *l = &L[w->watch];
    if (now_ms() - l->at >= LIVE_FRESH_MS || l->udp_port == 0) {
        gw_error(w, GWE_STATE, "直播已经结束");
        return;
    }
    if (take(&w->chat_bucket, 1) < 0) {
        gw_error(w, GWE_RATE, "发得太快了，歇一秒");
        return;
    }
    str_copy(m.from, sizeof m.from, w->s->name);
    struct wbuf b = new_wbuf();
    enc_danmaku(&b, &m);
    uint8_t pkt[PROTO_UDP_MAX];
    size_t n = proto_pack(pkt, sizeof pkt, MSG_DANMAKU, ++w->seq, b.buf, b.len);
    struct sockaddr_in to = lobby;     /* 牌桌和大厅在同一台机器上，只是端口不同 */
    to.sin_port = htons(l->udp_port);
    if (n == 0 || sendto(dfd, pkt, n, 0, (struct sockaddr *)&to, sizeof to) < 0)
        gw_error(w, GWE_STATE, "弹幕没发出去");
}

static void do_ping(struct web *w, struct rbuf *r)
{
    uint32_t t = get_u32(r);
    struct sess *s = w->s;
    int samples = 0, loss = s ? session_loss(&s->c, &samples) : -1;
    struct wbuf b = new_wbuf();
    put_u32(&b, t);
    put_u32(&b, s ? (uint32_t)(s->c.hb.rtt_ms * 1000.0) : 0);
    put_u8(&b, loss < 0 ? 255 : (uint8_t)loss);
    put_u8(&b, (uint8_t)samples);
    put_u8(&b, s ? (uint8_t)s->c.hb.unreachable : 0);
    put_u32(&b, s ? s->tcp_tx : 0);
    put_u32(&b, s ? s->tcp_rx : 0);
    put_u32(&b, s ? s->udp_tx : 0);
    put_u32(&b, s ? s->udp_rx : 0);
    web_frame(w, GW_PONG, b.buf, b.len, 1);
}

static void on_message(struct web *w, const uint8_t *p, size_t n)
{
    struct msg_hdr h;
    if (n < PROTO_HDR_LEN || proto_unpack_hdr(p, &h) != PROTO_OK ||
        n != PROTO_HDR_LEN + (size_t)h.length || MSG_IS_UDP(h.type)) {
        ws_bye(w, WS_PROTOCOL);        /* 一条消息必须正好一帧，且不能冒充 UDP 消息 */
        return;
    }
    const uint8_t *body = p + PROTO_HDR_LEN;
    size_t len = h.length;
    struct rbuf r;
    rb_init(&r, body, len);
    struct sess *s = w->s;

    if (h.type >= GW_FIRST && h.type <= GW_LAST) {
        switch (h.type) {
        case GW_RESUME:  do_resume(w, &r);  return;
        case GW_LOGOUT:  do_logout(w);      return;
        case GW_WATCH:   do_watch(w, &r);   return;
        case GW_DANMAKU: do_danmaku(w, &r); return;
        case GW_PING:    do_ping(w, &r);    return;
        default:         break;
        }
        if (!s || s->up != U_READY) {
            gw_error(w, GWE_STATE, "请先登录");
            return;
        }
        if (h.type == GW_EXIT) {
            do_exit(s);
        } else if (h.type == GW_ADD_BOT) {
            int style = get_u8(&r);
            if (!r.err)
                add_bot(s, style);
        } else if (h.type == GW_DEL_BOT) {
            char name[NAME_CAP];
            get_str(&r, name, sizeof name);
            if (!r.err)
                del_bot(s, name);
        }
        return;
    }
    if (h.type == MSG_LOGIN) {
        do_login(w, body, len);
        return;
    }
    if (h.type == MSG_QUIT) {
        do_logout(w);
        return;
    }
    if (h.type == MSG_PRESENCE)
        return;                        /* 人在不在由网关说了算，浏览器不能自己报 */
    if (!s || s->up != U_READY) {
        gw_error(w, GWE_STATE, s && s->named ? "正在返回大厅，请稍等" : "请先登录");
        return;
    }
    if (h.type == MSG_CHAT && take(&w->chat_bucket, 1) < 0) {
        gw_error(w, GWE_RATE, "发得太快了，歇一秒");
        return;
    }
    if (h.type == MSG_LEAVE_TABLE && s->in_table == 1)
        reset_table(s);                /* 大厅对离桌没有回应，自己记 */
    if (s->in_table == 0 && (h.type == MSG_LIST_TABLES || h.type == MSG_CREATE_TABLE || h.type == MSG_JOIN_TABLE ||
                             h.type == MSG_JOIN_ROOM))
        s->base_len = s->jr_len = 0;   /* 看过名次、回到大厅了，不用再重放 TABLE_CLOSED */
    up_send(s, h.type, body, len);
}

static void on_ws(struct web *w)
{
    while (w->st == W_WS && !w->broken && !w->want_shutdown) {
        struct ws_frame f;
        int k = ws_next(w->rx, w->rx_len, MSG_CAP, &f);
        if (k == 0)
            return;
        if (k < 0) {
            ws_bye(w, -k);
            return;
        }
        uint64_t now = now_ms();
        double dt = (double)(now - w->bucket_at) / 1000.0;
        w->bucket_at = now;
        w->bucket = w->bucket + dt * 30 > 90 ? 90 : w->bucket + dt * 30;
        w->chat_bucket = w->chat_bucket + dt * 1.2 > 5 ? 5 : w->chat_bucket + dt * 1.2;
        if (take(&w->bucket, 1) < 0) {
            ws_bye(w, WS_POLICY);
            return;
        }

        switch (f.op) {
        case WS_BIN:
        case WS_CONT:
            if ((f.op == WS_CONT) != w->msg_open) {    /* 续帧没有开头，或上一条还没完又开新的 */
                ws_bye(w, WS_PROTOCOL);
                return;
            }
            if (f.len > MSG_CAP - w->msg_len) {
                ws_bye(w, WS_TOO_BIG);
                return;
            }
            memcpy(w->msg + w->msg_len, f.data, f.len);
            w->msg_len += f.len;
            w->msg_open = !f.fin;
            if (f.fin) {
                size_t n = w->msg_len;
                w->msg_len = 0;
                on_message(w, w->msg, n);
            }
            break;
        case WS_PING:
            web_ws(w, WS_PONG, f.data, f.len, 0);
            break;
        case WS_PONG:
            break;
        case WS_CLOSE:
            ws_bye(w, f.len >= 2 ? f.data[0] << 8 | f.data[1] : WS_NORMAL);
            return;
        case WS_TEXT:
            ws_bye(w, WS_UNSUPPORTED);
            return;
        default:
            ws_bye(w, WS_PROTOCOL);
            return;
        }
        memmove(w->rx, w->rx + k, w->rx_len - (size_t)k);
        w->rx_len -= (size_t)k;
    }
}

/* ---- HTTP ---- */

#define SECURITY_HEADERS                                                                   \
    "X-Content-Type-Options: nosniff\r\n"                                                  \
    "Referrer-Policy: same-origin\r\n"                                                     \
    "Content-Security-Policy: default-src 'self'; img-src 'self' data:; "                  \
    "connect-src 'self' ws: wss:; object-src 'none'; base-uri 'none'; "                    \
    "frame-ancestors 'none'; form-action 'self'\r\n"

static void respond(struct web *w, int status, const char *type, const char *body, int head_only)
{
    char h[768];
    size_t pos = 0;
    text_append(h, sizeof h, &pos, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
                SECURITY_HEADERS "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
                status, http_reason(status), type, strlen(body));
    web_put(w, h, pos);
    if (!head_only)
        web_put(w, body, strlen(body));
    w->want_shutdown = 1;
    web_flush(w);
}

static void respond_error(struct web *w, int status)
{
    char body[512];
    snprintf(body, sizeof body,
             "<!doctype html><html lang=\"zh-CN\"><meta charset=\"utf-8\">"
             "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
             "<title>%d</title><h1>%d</h1><p>%s</p><p><a href=\"/\">回首页</a></p></html>\n",
             status, status, status == 404 ? "没有这个页面。" : status == 503 ? "人太多了，请稍后再来。"
                                           : "这个请求没法处理。");
    respond(w, status, "text/html; charset=utf-8", body, 0);
}

/* 普通文件才给；目录、符号链接、不存在都返回 -1 */
static int open_plain(const char *path, struct stat *st)
{
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd >= 0 && (fstat(fd, st) < 0 || !S_ISREG(st->st_mode))) {
        close(fd);
        fd = -1;
    }
    return fd;
}

static void serve_file(struct web *w, const struct http_req *r)
{
    int head_only = strcmp(r->method, "HEAD") == 0, status = 200, fd = -1;
    if (!head_only && strcmp(r->method, "GET") != 0) {
        respond_error(w, 405);
        return;
    }
    char path[600];
    struct stat st;
    size_t n = strlen(r->path);
    if (http_path_ok(r->path)) {
        snprintf(path, sizeof path, "%s%s%s", cfg->webroot, r->path, r->path[n - 1] == '/' ? "index.html" : "");
        fd = open_plain(path, &st);
    }
    if (fd < 0) {                      /* 没有这个文件：给 404 页面，状态码也要是 404 */
        status = 404;
        snprintf(path, sizeof path, "%s/404.html", cfg->webroot);
        fd = open_plain(path, &st);
        if (fd < 0) {
            respond_error(w, 404);
            return;
        }
    }
    char etag[48], h[1024];
    size_t pos = 0;
    snprintf(etag, sizeof etag, "\"%llx-%llx\"", (unsigned long long)st.st_mtime,
             (unsigned long long)st.st_size);
    int same = status == 200 && (strcmp(r->etag, etag) == 0 ||
               (strncmp(r->etag, "W/", 2) == 0 && strcmp(r->etag + 2, etag) == 0));  /* nginx 压缩后会改成弱标签 */
    if (same)
        status = 304;
    w->keep_alive = r->keep_alive;
    text_append(h, sizeof h, &pos, "HTTP/1.1 %d %s\r\n", status, http_reason(status));
    if (!same)
        text_append(h, sizeof h, &pos, "Content-Type: %s\r\nContent-Length: %llu\r\n", http_mime(path),
                    (unsigned long long)st.st_size);
    /* 页面和脚本每次都来问一声变没变（304 很便宜），字体一天问一次 */
    text_append(h, sizeof h, &pos, "ETag: %s\r\nCache-Control: %s\r\n" SECURITY_HEADERS "Connection: %s\r\n\r\n", etag,
                strncmp(r->path, "/fonts/", 7) == 0 ? "public, max-age=86400" : "no-cache",
                w->keep_alive ? "keep-alive" : "close");
    web_put(w, h, pos);
    w->file = fd;
    w->file_left = same || head_only ? 0 : (size_t)st.st_size;
    w->st = W_FILE;
    web_flush(w);
}

static void upgrade(struct web *w, const struct http_req *r)
{
    char accept[WS_ACCEPT_CAP], h[512];
    if (strcmp(r->method, "GET") != 0 || !http_has_token(r->connection, "upgrade") ||
        !http_has_token(r->upgrade, "websocket") || ws_accept_key(r->ws_key, accept) < 0) {
        respond_error(w, 400);
        return;
    }
    if (strcmp(r->ws_version, "13") != 0) {
        respond_error(w, 426);
        return;
    }
    if (!http_same_origin(r)) {        /* 别的网站的页面不许借用户的浏览器连过来 */
        respond_error(w, 403);
        return;
    }
    int same_ip = 0;
    for (int i = 0; i < WEBS_MAX; i++)
        same_ip += W[i].st == W_WS && W[i].ip == w->ip;
    if (same_ip >= IP_WS_MAX) {        /* 一个人占不满所有名额 */
        respond_error(w, 503);
        return;
    }
    int n = snprintf(h, sizeof h, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
                     "Connection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n", accept);
    web_put(w, h, (size_t)n);
    w->st = W_WS;
    w->bucket = 90;
    w->chat_bucket = 5;
    w->bucket_at = w->last_rx = w->last_ping = now_ms();
    web_flush(w);

    struct m_hello m;                  /* 和 TCP 一样，连上后的第一句话 */
    str_copy(m.banner, sizeof m.banner, MUST_BANNER);
    str_copy(m.server, sizeof m.server, g_host);
    struct wbuf b = new_wbuf();
    enc_hello(&b, &m);
    web_frame(w, MSG_HELLO, b.buf, b.len, 0);
}

static void on_http(struct web *w)
{
    while (w->st == W_HTTP && !w->broken && !w->want_shutdown) {
        struct http_req r;
        int k = http_parse((const char *)w->rx, w->rx_len, &r);
        if (k == 0)
            return;
        if (k < 0) {
            w->rx_len = 0;
            respond_error(w, -k);
            return;
        }
        memmove(w->rx, w->rx + k, w->rx_len - (size_t)k);
        w->rx_len -= (size_t)k;

        struct in_addr a;
        if (cfg->trust_proxy && r.real_ip[0] && inet_pton(AF_INET, r.real_ip, &a) == 1)
            w->ip = a.s_addr;
        if (take(&ip_slot(w->ip)->conn, 1) < 0)
            respond_error(w, 503);
        else if (strcmp(r.path, "/ws") == 0)
            upgrade(w, &r);
        else if (strcmp(r.path, "/healthz") == 0)
            respond(w, 200, "text/plain; charset=utf-8",
                    now_ms() - offer_at < 8000 && offer_at ? "ok\n" : "lobby unreachable\n", 0);
        else
            serve_file(w, &r);
    }
}

/* ---- I/O 事件 ---- */

static void on_accept(void)
{
    for (int k = 0; k < 32; k++) {
        struct sockaddr_in peer;
        int fd = tcp_accept(lfd, &peer);
        if (fd < 0)
            return;
        int i = 0;
        while (i < WEBS_MAX && W[i].st != W_FREE)
            i++;
        if (i == WEBS_MAX || fd >= FD_SETSIZE) {
            close(fd);
            continue;
        }
        struct web *w = &W[i];
        w->fd = fd;
        w->st = W_HTTP;
        w->broken = w->want_shutdown = w->keep_alive = w->msg_open = w->watch = 0;
        w->file = -1;
        w->rx_len = w->tx_len = w->file_left = w->msg_len = 0;
        w->seq = 0;
        w->s = NULL;
        w->ip = peer.sin_addr.s_addr;
        w->since = w->last_rx = now_ms();
        set_nonblock(fd);
        tcp_tune(fd);
    }
}

static void on_web_readable(struct web *w)
{
    if (w->rx_len == RX_CAP)
        return;                        /* 正在发文件时对方又塞来很多请求：先不读 */
    ssize_t n = recv(w->fd, w->rx + w->rx_len, RX_CAP - w->rx_len, 0);
    if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
        return;
    if (n <= 0) {
        w->broken = 1;
        return;
    }
    if (w->st == W_LINGER)
        return;                        /* 读出来扔掉，等对方关 */
    w->rx_len += (size_t)n;
    w->last_rx = now_ms();
    if (w->st == W_HTTP)
        on_http(w);
    if (w->st == W_WS)
        on_ws(w);
}

static void on_live(int t)
{
    struct live *l = &L[t];
    uint8_t pkt[PROTO_UDP_MAX + 1];
    for (int k = 0; k < 32; k++) {
        struct sockaddr_in from;
        socklen_t flen = sizeof from;
        ssize_t n = recvfrom(l->fd, pkt, sizeof pkt, 0, (struct sockaddr *)&from, &flen);
        struct msg_hdr h;
        struct rbuf r;
        if (n < 0)
            return;
        if (proto_unpack_udp(pkt, (size_t)n, &h, &r) < 0)
            continue;
        /* 别的机器、甚至同一台机器上的另一台服务器也可能在播，多播组和端口都一样：
         * 先看来源 IP，再看里面写的服务器端口。 */
        if (mcast_src.sin_addr.s_addr && !addr_same_ip(&mcast_src, &from))
            continue;

        if (t == 0) {
            struct m_ticker m;
            if (h.type == MSG_TICKER && dec_ticker(&r, &m) == 0 && m.server_port == cfg->port &&
                !dedup_seen(&l->dup, &from, h.seq))
                for (int i = 0; i < WEBS_MAX; i++)
                    if (W[i].st == W_WS)
                        web_ws(&W[i], WS_BIN, pkt, (size_t)n, 1);
            continue;
        }
        if (h.type == MSG_SNAPSHOT) {
            struct m_snapshot m;
            if (dec_snapshot(&r, &m) < 0 || m.table_id != t || m.server_port != cfg->port)
                continue;
            if (m.epoch != l->epoch) {
                l->epoch = m.epoch;
                l->seq = h.seq - 1;
            }
            if ((int32_t)(h.seq - l->seq) <= 0)
                continue;              /* 重复送达或比已有的还旧：UDP 两样都不保证 */
            l->seq = h.seq;
            l->at = now_ms();
            l->from = from;
            memcpy(l->pkt, pkt, (size_t)n);
            l->len = (size_t)n;
            l->hand_no = m.hand_no;
            l->pot = m.pot;
            l->bb = m.bb;
            l->udp_port = m.udp_port;
            l->nseats = m.nseats;
            l->alive = 0;
            for (int i = 0; i < m.nseats; i++)
                l->alive = (uint8_t)(l->alive + !!(m.seat[i].flags & SEAT_ALIVE));
            str_copy(l->name, sizeof l->name, m.name);
        } else if (h.type == MSG_DANMAKU) {
            struct m_danmaku m;
            if (dec_danmaku(&r, &m) < 0 || !addr_same_ip(&l->from, &from) ||
                l->from.sin_port != from.sin_port || dedup_seen(&l->dup, &from, h.seq))
                continue;
        } else {
            continue;
        }
        for (int i = 0; i < WEBS_MAX; i++)
            if (W[i].st == W_WS && W[i].watch == t && logged_in(&W[i]))      /* 看的途中退出登录了，就不再给 */
                web_ws(&W[i], WS_BIN, pkt, (size_t)n, 1);
    }
}

static void on_offer(void)
{
    uint8_t pkt[PROTO_UDP_MAX + 1];
    for (int k = 0; k < 16; k++) {
        struct sockaddr_in from;
        socklen_t flen = sizeof from;
        ssize_t n = recvfrom(dfd, pkt, sizeof pkt, 0, (struct sockaddr *)&from, &flen);
        struct msg_hdr h;
        struct rbuf r;
        struct m_offer m;
        if (n < 0)
            return;
        if (!addr_same_ip(&from, &lobby) || proto_unpack_udp(pkt, (size_t)n, &h, &r) < 0 ||
            h.type != MSG_OFFER || dec_offer(&r, &m) < 0)
            continue;
        offer = m;
        offer_at = now_ms();
    }
}

/* ---- 定时 ---- */

static void ask_lobby(void)
{
    static uint32_t nonce;
    struct m_discover d = { .nonce = ++nonce };
    uint8_t body[8], pkt[64];
    struct wbuf b;
    wb_init(&b, body, sizeof body);
    enc_discover(&b, &d);
    size_t n = proto_pack(pkt, sizeof pkt, MSG_DISCOVER, nonce, b.buf, b.len);
    ssize_t rc = sendto(dfd, pkt, n, 0, (struct sockaddr *)&lobby, sizeof lobby);
    (void)rc;                          /* 大厅没开也无所谓，下一轮再问 */
}

static void pulse(uint64_t now)
{
    static uint8_t body[1200];
    struct wbuf b;
    wb_init(&b, body, sizeof body);
    int up = offer_at && now - offer_at < 3 * PULSE_MS, n = 0;
    put_u8(&b, (uint8_t)up);
    put_u16(&b, up ? offer.players : 0);
    put_u8(&b, up ? offer.tables : 0);
    for (int t = 1; t <= TABLES_MAX; t++)
        n += L[t].at && now - L[t].at < LIVE_FRESH_MS;
    put_u8(&b, (uint8_t)n);
    for (int t = 1; t <= TABLES_MAX; t++)
        if (L[t].at && now - L[t].at < LIVE_FRESH_MS) {
            put_u8(&b, (uint8_t)t);
            put_u8(&b, L[t].alive);
            put_u8(&b, L[t].nseats);
            put_u32(&b, L[t].hand_no);
            put_u32(&b, L[t].pot);
            put_u32(&b, L[t].bb);
            put_str(&b, L[t].name);
        }
    if (b.err)
        return;
    uint8_t bare[5];                   /* 没登录的：只告诉服务器还在不在，不给正在直播的列表 */
    memcpy(bare, body, 4);
    bare[4] = 0;
    for (int i = 0; i < WEBS_MAX; i++)
        if (W[i].st == W_WS) {
            int in = logged_in(&W[i]);
            web_frame(&W[i], GW_PULSE, in ? b.buf : bare, in ? b.len : sizeof bare, 1);
        }
}

static void tick_sess(struct sess *s, uint64_t now)
{
    if (s->dead)
        return;
    switch (s->up) {
    case U_CONNECTING:
    case U_HELLO:
    case U_LOGIN:
        if (now - s->up_since > UP_LOGIN_MS) {
            if (s->named)
                sess_kill(s, GONE_UPSTREAM, "游戏服务器没有回应");
            else {
                if (s->w) {
                    login_err(s->w, ERR_INTERNAL, "游戏服务器没有回应，请稍后再试");
                    s->w->s = NULL;
                    s->w = NULL;
                }
                sess_kill(s, 0, NULL);
            }
            return;
        }
        break;
    case U_QUIT:
        if (!s->shut && s->c.tcp.tx_len == 0 && !s->eof) {
            shutdown(s->c.tcp.fd, SHUT_WR);    /* 我说完了，等对方说完 [ch6 half-close] */
            s->shut = 1;
        }
        if (s->eof || now - s->up_since > UP_QUIT_MS) {
            conn_close(&s->c.tcp);
            if (!s->relogin)
                sess_kill(s, 0, NULL);
            else if (up_connect(s) < 0)
                sess_kill(s, GONE_UPSTREAM, "连不上游戏服务器");
        }
        return;
    case U_WAIT:
        if (now - s->up_since > RELOGIN_GAP_MS && up_connect(s) < 0)
            sess_kill(s, GONE_UPSTREAM, "连不上游戏服务器");
        return;
    case U_READY:
        break;
    default:
        return;
    }

    if (s->w) {
        uint32_t before = s->c.hb.seq;
        session_ping(&s->c, now);      /* 浏览器在，才替他发心跳：不在时别人会看到“心跳中断” */
        s->udp_tx += s->c.hb.seq != before;
        return;
    }
    if (!s->gone_at)
        return;
    if (s->in_table == 2) {
        if (!s->away && now - s->gone_at >= (uint64_t)cfg->leave_s * 1000)
            tell_presence(s, 0);
        if (s->my_turn && now - s->gone_at >= (uint64_t)cfg->auto_s * 1000 && now - s->turn_at > 1000) {
            uint8_t body[5] = { s->turn_flags & TURN_CAN_CHECK ? HM_CHECK : HM_FOLD, 0, 0, 0, 0 };
            s->my_turn = 0;
            up_send(s, MSG_ACTION, body, sizeof body);   /* 不让全桌每次都等他的倒计时走完 */
        }
    } else if (now - s->gone_at > (uint64_t)cfg->hold_s * 1000) {
        LOGI("%s 一直没回来，会话结束", s->name);
        s->named = 0;
        up_send(s, MSG_QUIT, NULL, 0);
        s->up = U_QUIT;
        s->up_since = now;
        s->relogin = 0;
    }
}

static void tick_web(struct web *w, uint64_t now)
{
    switch (w->st) {
    case W_HTTP:
        if (now - w->since > (w->rx_len > 0 ? HTTP_HEAD_MS : HTTP_IDLE_MS))
            w->broken = 1;
        break;
    case W_FILE:
        if (now - w->last_rx > 60000 && now - w->since > 60000)
            w->broken = 1;             /* 请求了却迟迟不收 */
        break;
    case W_WS:
        if (now - w->last_rx > WS_DEAD_MS) {
            w->broken = 1;
        } else if (now - w->last_ping > WS_PING_MS) {
            w->last_ping = now;
            web_ws(w, WS_PING, "must", 4, 0);
        }
        break;
    case W_LINGER:
        if (now > w->linger_until)
            w->broken = 1;
        break;
    default:
        break;
    }
}

static void sweep(void)
{
    for (int i = 0; i < WEBS_MAX; i++)
        if (W[i].st != W_FREE && W[i].broken) {
            detach(&W[i]);
            if (W[i].file >= 0)
                close(W[i].file);
            close(W[i].fd);
            W[i].file = W[i].fd = -1;
            W[i].st = W_FREE;
        }
    for (int i = 0; i < SESS_MAX; i++) {
        struct sess *s = &S[i];
        if (!s->used)
            continue;
        if (!s->dead && s->c.tcp.broken && s->up != U_WAIT) {
            if (s->up == U_QUIT)
                s->eof = 1;
            else if (s->named || !s->w)
                sess_kill(s, GONE_UPSTREAM, "游戏服务器断开了连接");
            else {
                login_err(s->w, ERR_INTERNAL, "连不上游戏服务器，请稍后再试");
                s->w->s = NULL;
                s->w = NULL;
                sess_kill(s, 0, NULL);
            }
        }
        if (s->dead) {
            forget_secret(s);
            session_close(&s->c);
            s->used = 0;
        }
    }
}

/* ---- 启动与主循环 ---- */

static int open_all(void)
{
    char err[256];
    if (addr_resolve(&lobby, cfg->host, cfg->port, err, sizeof err) < 0) {
        LOGE("%s", err);
        return -1;
    }
    lfd = tcp_listen(cfg->bind_ip, cfg->listen_port, 128);
    if (lfd < 0) {
        LOGE("TCP %u：%s", (unsigned)cfg->listen_port, strerror(errno));
        return -1;
    }
    dfd = udp_open();
    if (dfd < 0)
        return -1;
    if (cfg->mcast_if[0] && addr_make(&mcast_src, cfg->mcast_if, 0) < 0) {
        LOGE("-i 要填 IP 地址");
        return -1;
    }
    int ok = 0;
    for (unsigned t = 0; t <= TABLES_MAX; t++) {     /* 一桌一个多播组、一个端口 [ch8] */
        struct sockaddr_in g;
        char ip[INET_ADDRSTRLEN];
        mcast_addr(&g, t);
        inet_ntop(AF_INET, &g.sin_addr, ip, sizeof ip);
        L[t].fd = mcast_receiver(ip, ntohs(g.sin_port), cfg->mcast_if);
        ok += L[t].fd >= 0;
    }
    if (ok <= TABLES_MAX)
        LOGW("有 %d 个直播频道收不了：%s（打牌不受影响）", TABLES_MAX + 1 - ok, strerror(errno));
    if (gethostname(g_host, sizeof g_host) < 0)
        str_copy(g_host, sizeof g_host, "gateway");
    g_host[sizeof g_host - 1] = '\0';
    if (access(cfg->bot_path, X_OK) < 0)
        LOGW("找不到机器人程序 %s，网页上的“加机器人”用不了", cfg->bot_path);
    return 0;
}

static void install_signals(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sigemptyset(&sa.sa_mask);
    sa.sa_handler = on_stop;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sa.sa_handler = on_child;
    sa.sa_flags = SA_NOCLDSTOP;
    sigaction(SIGCHLD, &sa, NULL);
    net_ignore_sigpipe();
}

static void add_fd(fd_set *set, int fd, int *maxfd)
{
    FD_SET(fd, set);
    if (fd > *maxfd)
        *maxfd = fd;
}

static int up_reading(const struct sess *s)
{
    return s->used && !s->dead && s->c.tcp.fd >= 0 && !s->eof && s->up >= U_HELLO && s->up <= U_QUIT;
}

int gateway_run(const struct gw_cfg *c)
{
    cfg = c;
    log_tag("网关");
    install_signals();
    for (int t = 0; t <= TABLES_MAX; t++)
        L[t].fd = -1;
    if (open_all() < 0)
        return 1;
    LOGI("网页在 http://%s:%u/ ，大厅 %s:%u，网页目录 %s", cfg->bind_ip[0] ? cfg->bind_ip : "本机",
         (unsigned)cfg->listen_port, cfg->host, (unsigned)cfg->port, cfg->webroot);

    uint64_t next_pulse = 0;
    while (!g_stop) {
        if (g_child) {
            g_child = 0;
            reap_bots();
        }
        fd_set rfds, wfds;             /* 每一轮都要重新填 [ch7] */
        FD_ZERO(&rfds);
        FD_ZERO(&wfds);
        int maxfd = -1;
        add_fd(&rfds, lfd, &maxfd);
        add_fd(&rfds, dfd, &maxfd);
        for (int t = 0; t <= TABLES_MAX; t++)
            if (L[t].fd >= 0)
                add_fd(&rfds, L[t].fd, &maxfd);
        for (int i = 0; i < WEBS_MAX; i++)
            if (W[i].st != W_FREE) {
                if (W[i].rx_len < RX_CAP)
                    add_fd(&rfds, W[i].fd, &maxfd);
                if (W[i].tx_len > 0)
                    add_fd(&wfds, W[i].fd, &maxfd);
            }
        for (int i = 0; i < SESS_MAX; i++) {
            struct sess *s = &S[i];
            if (!s->used || s->dead)
                continue;
            if (s->up == U_CONNECTING)
                add_fd(&wfds, s->c.tcp.fd, &maxfd);   /* 连接有了结果，fd 会变成可写 */
            if (up_reading(s))
                add_fd(&rfds, s->c.tcp.fd, &maxfd);
            if (s->up != U_CONNECTING && s->up != U_WAIT && conn_want_write(&s->c.tcp))
                add_fd(&wfds, s->c.tcp.fd, &maxfd);
            if (s->c.udp >= 0)
                add_fd(&rfds, s->c.udp, &maxfd);
        }
        struct timeval tv = { .tv_sec = 0, .tv_usec = 250000 };
        int n = select(maxfd + 1, &rfds, &wfds, NULL, &tv);
        if (n < 0 && errno != EINTR) {
            LOGE("select：%s", strerror(errno));
            break;
        }

        if (n > 0) {
            if (FD_ISSET(dfd, &rfds))
                on_offer();
            for (int t = 0; t <= TABLES_MAX; t++)
                if (L[t].fd >= 0 && FD_ISSET(L[t].fd, &rfds))
                    on_live(t);
            for (int i = 0; i < SESS_MAX; i++) {
                struct sess *s = &S[i];
                if (!s->used || s->dead)
                    continue;
                int fd = s->c.tcp.fd;
                if (s->c.udp >= 0 && FD_ISSET(s->c.udp, &rfds)) {
                    s->udp_rx++;
                    session_on_udp(&s->c);
                }
                if (fd < 0)
                    continue;
                if (s->up == U_CONNECTING && FD_ISSET(fd, &wfds)) {
                    int e = tcp_connect_result(fd);
                    if (e != 0) {
                        errno = e;
                        s->c.tcp.broken = 1;
                    } else {
                        s->up = U_HELLO;
                    }
                    continue;          /* 这一轮它还不在读集合里 */
                }
                if (FD_ISSET(fd, &wfds))
                    conn_flush(&s->c.tcp);
                if (up_reading(s) && FD_ISSET(fd, &rfds))
                    on_up_readable(s);
            }
            for (int i = 0; i < WEBS_MAX; i++) {
                struct web *w = &W[i];
                if (w->st == W_FREE || w->broken)
                    continue;
                int fd = w->fd;
                if (FD_ISSET(fd, &wfds)) {
                    web_flush(w);
                    if (w->st == W_HTTP && w->rx_len > 0 && !w->broken)
                        on_http(w);    /* 上一个文件发完了，接着处理排队的请求 */
                }
                if (FD_ISSET(fd, &rfds) && !w->broken)
                    on_web_readable(w);
            }
            if (FD_ISSET(lfd, &rfds))
                on_accept();           /* 放最后：新连接可能复用本轮刚关掉的 fd 号 */
        }

        uint64_t now = now_ms();
        for (int i = 0; i < SESS_MAX; i++)
            if (S[i].used)
                tick_sess(&S[i], now);
        for (int i = 0; i < WEBS_MAX; i++)
            if (W[i].st != W_FREE)
                tick_web(&W[i], now);
        if (now >= next_pulse) {
            next_pulse = now + PULSE_MS;
            ask_lobby();
            pulse(now);
        }
        sweep();
    }

    LOGI("正在关闭……");
    for (int i = 0; i < WEBS_MAX; i++)
        if (W[i].st == W_WS) {
            gw_gone(&W[i], GONE_RESTART, "服务器正在更新，请稍后刷新");
            ws_bye(&W[i], WS_GOING_AWAY);
        }
    for (int i = 0; i < BOTS_MAX; i++)
        if (B[i].pid > 0)
            kill(B[i].pid, SIGTERM);
    for (int i = 0; i < SESS_MAX; i++)
        if (S[i].used)
            session_close(&S[i].c);
    close(lfd);
    return 0;
}
