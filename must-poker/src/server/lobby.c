/* lobby.c —— 大厅进程（父进程）
 *
 * 单线程，一个 select 同时等：TCP 监听口、所有大厅玩家的 TCP、一个 UDP 口 [ch7]。
 * 房主点开始时 fork 出牌桌进程，子进程继承这一桌玩家的 TCP 连接 [ch6]。
 *
 * 父进程不关这几条连接，只是暂停监听。牌桌进程正常结束、崩溃或被 kill -9，
 * 父进程回收它之后，玩家都沿原来的 TCP 连接回到大厅。 */
#include "server/lobby.h"
#include "common/conn.h"
#include "common/messages.h"
#include "common/net.h"
#include "common/util.h"
#include "game/cards.h"
#include "game/holdem.h"
#include "server/account.h"
#include "server/result.h"
#include "server/room.h"
#include "server/table.h"

#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define PLAYERS_MAX      128
#define LOGIN_TIMEOUT_MS 60000   /* 连上却不登录 */
#define CLOSE_TIMEOUT_MS 5000    /* 等客户端在半关闭之后也关闭 */
#define BAD_LOGINS_MAX   8       /* 一条连接最多登录失败几次 */
#define STATUS_STALE_MS  15000   /* 牌桌多久没上报就提醒 */
#define HISTORY_TAIL     16000   /* 下载牌谱最多发文件末尾这么多字节 */
#define SYSTEM_NAME      "大厅"  /* 服务器自己说话用的名字，玩家不能叫这个 */

enum pstate {
    P_FREE = 0,
    P_HELLO,        /* 已连接，未登录 */
    P_LOBBY,
    P_SEATED,       /* 坐在等待开打的桌上 */
    P_PLAYING,      /* 连接已交给牌桌进程，大厅不读也不写 */
    P_CLOSING       /* 已回应 QUIT 并 shutdown(SHUT_WR)，等对方 EOF */
};

struct player {
    enum pstate state;
    uint32_t    id, token;
    char        name[NAME_CAP];
    int         is_bot;
    struct conn conn;
    struct sockaddr_in peer;
    struct account *acct;
    int         table;           /* 桌号，0 = 不在桌上 */
    uint64_t    since;           /* 进入当前状态的时刻 */
    int         bad_logins;
    char        history[300];    /* 最近一场的牌谱文件 */
};

enum tstate { T_FREE = 0, T_WAITING, T_PLAYING };

struct ltable {
    enum tstate state;
    char        name[NAME_CAP];
    uint32_t    room;                         /* 房间号 */
    int         max_seats, n;
    int         seat[SEATS_MAX];              /* 玩家槽位下标；0 号是房主 */
    struct account *acct[SEATS_MAX];          /* 开打时的账户，结算用 */
    pid_t       pid;
    char        result_path[300], history_path[300];
    uint32_t    hand_no;                      /* 来自牌桌的 UDP 上报 */
    uint64_t    status_at;
    int         warned;
};

static const struct server_cfg *cfg;
static struct player P[PLAYERS_MAX];
static struct ltable T[TABLES_MAX + 1];       /* 下标就是桌号，0 号不用 */
static int      lfd = -1, ufd = -1, mfd = -1;
static uint32_t next_id = 1, tick_seq;
static char     server_name[NAME_CAP * 2];
static struct rng rng;
static struct room_pool rooms;

static struct frame g_frame;
static uint8_t      g_buf[PROTO_MAX_PAYLOAD];

static const char *const PLACES[] = {
    "大三巴", "氹仔", "路环", "妈阁", "东望洋", "官也街", "黑沙", "议事亭", "龙环葡韵", "松山"
};
#define NPLACES ((int)(sizeof PLACES / sizeof PLACES[0]))

/* ---- 信号 [ch6] ---- 处理函数里只置标志，真正的活放到主循环做 */

static volatile sig_atomic_t g_stop, g_child;
static void on_stop(int sig)  { (void)sig; g_stop = 1; }
static void on_child(int sig) { (void)sig; g_child = 1; }

static void install_signals(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sigemptyset(&sa.sa_mask);
    sa.sa_handler = on_stop;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sa.sa_handler = on_child;
    sa.sa_flags = SA_NOCLDSTOP;        /* 只关心子进程终止，不关心暂停 */
    sigaction(SIGCHLD, &sa, NULL);
    net_ignore_sigpipe();
}

/* ---- 发送 ---- */

static struct wbuf new_wbuf(void)
{
    struct wbuf w;
    wb_init(&w, g_buf, sizeof g_buf);
    return w;
}

/* 发送失败只会标记 conn.broken，由主循环末尾统一清理，避免遍历途中改表。 */
static void send_to(struct player *p, uint8_t type, const struct wbuf *w)
{
    if (p->state != P_FREE && p->state != P_PLAYING && p->state != P_CLOSING)
        conn_send(&p->conn, type, w->buf, w->len);
}

static void send_error(struct player *p, uint8_t type, uint8_t code, uint32_t ref, const char *text)
{
    struct m_error m = { .code = code, .ref_seq = ref };
    str_copy(m.text, sizeof m.text, text);
    struct wbuf w = new_wbuf();
    enc_error(&w, &m);
    send_to(p, type, &w);
}

static void send_text(struct player *p, uint8_t kind, const char *text, size_t len)
{
    size_t pos = 0;
    do {
        size_t k = len - pos;
        if (k > 1000) {                /* 在行尾切：按固定字节数切会把一个汉字劈成两半 */
            k = 1000;
            while (k > 0 && text[pos + k - 1] != '\n')
                k--;
            if (k == 0)
                k = 1000;              /* 没有换行的超长行，只好硬切 */
        }
        struct wbuf w = new_wbuf();
        put_u8(&w, kind);
        put_u8(&w, pos + k == len);    /* 最后一块 */
        put_bytes(&w, text + pos, k);
        send_to(p, MSG_HISTORY_DATA, &w);
        pos += k;
    } while (pos < len);
}

/* 全服跑马灯：多播给所有感兴趣的人，丢了就丢了 [ch8] */
static void ticker(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void ticker(const char *fmt, ...)
{
    struct m_ticker m;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(m.text, sizeof m.text, fmt, ap);
    va_end(ap);
    m.server_port = cfg->port;
    LOGI("跑马灯：%s", m.text);

    uint8_t body[300], pkt[PROTO_UDP_MAX];
    struct wbuf w;
    wb_init(&w, body, sizeof body);
    enc_ticker(&w, &m);
    size_t n = proto_pack(pkt, sizeof pkt, MSG_TICKER, ++tick_seq, w.buf, w.len);
    struct sockaddr_in to;
    mcast_addr(&to, 0);
    static int warned;
    if (mfd >= 0 && sendto(mfd, pkt, n, 0, (struct sockaddr *)&to, sizeof to) < 0 && !warned) {
        warned = 1;
        LOGW("跑马灯多播失败：%s（不影响对局）", strerror(errno));
    }
}

/* ---- 桌子 ---- */

static int table_by_room(uint32_t room)        /* 返回桌号，0 = 没有 */
{
    for (int id = 1; id <= TABLES_MAX; id++)
        if (T[id].state != T_FREE && T[id].room == room)
            return id;
    return 0;
}

static struct player *table_owner(const struct ltable *t)
{
    return t->n > 0 ? &P[t->seat[0]] : NULL;
}

static void send_table_state(int id)
{
    struct ltable *t = &T[id];
    struct m_table_state m;
    memset(&m, 0, sizeof m);
    m.table_id = (uint8_t)id;
    m.state = TABLE_WAITING;
    m.max_seats = (uint8_t)t->max_seats;
    m.live_port = (uint16_t)(MUST_LIVE_PORT + id);
    m.room = t->room;
    str_copy(m.name, sizeof m.name, t->name);
    m.nseats = (uint8_t)t->n;
    for (int i = 0; i < t->n; i++) {
        struct player *p = &P[t->seat[i]];
        struct m_seat_info *o = &m.seat[i];
        o->seat = (uint8_t)i;
        o->flags = (uint8_t)(SEAT_CONNECTED | SEAT_ALIVE | (p->is_bot ? SEAT_BOT : 0));
        o->player_id = p->id;
        o->stack = cfg->start_stack;
        str_copy(o->name, sizeof o->name, p->name);
    }
    struct wbuf w = new_wbuf();
    enc_table_state(&w, &m);
    for (int i = 0; i < t->n; i++)
        send_to(&P[t->seat[i]], MSG_TABLE_STATE, &w);
}

static void leave_waiting_table(struct player *p)
{
    int id = p->table;
    struct ltable *t = &T[id];
    int me = (int)(p - P);
    for (int i = 0; i < t->n; i++)
        if (t->seat[i] == me) {
            for (int j = i; j + 1 < t->n; j++)
                t->seat[j] = t->seat[j + 1];       /* 房主走了，下一位自动成为房主 */
            t->n--;
            break;
        }
    p->table = 0;
    p->state = P_LOBBY;
    if (t->n == 0) {
        LOGI("%s没人了，关闭", t->name);
        memset(t, 0, sizeof *t);
    } else {
        send_table_state(id);
    }
}

static void player_close(struct player *p, const char *why)
{
    char a[32];
    LOGI("断开 %s %s：%s", addr_str(&p->peer, a, sizeof a), p->name[0] ? p->name : "（未登录）", why);
    if (p->state == P_SEATED)
        leave_waiting_table(p);
    conn_close(&p->conn);
    p->state = P_FREE;
}

/* ---- fork 出牌桌进程 [ch6] ---- */

static void child_close_others(int id)
{
    /* 子进程只留自己这一桌的连接。别桌、大厅玩家的 fd 不关的话：
     * 那些玩家断线时引用计数不归零，对方永远收不到 FIN。 */
    close(lfd);
    close(ufd);
    if (mfd >= 0)
        close(mfd);
    for (int i = 0; i < PLAYERS_MAX; i++)
        if (P[i].state != P_FREE && P[i].table != id && P[i].conn.fd >= 0)
            close(P[i].conn.fd);
}

static int spawn_table(int id)
{
    static struct table_args a;        /* fork 之后子进程用的是自己那份拷贝 */
    struct ltable *t = &T[id];

    memset(&a, 0, sizeof a);
    a.cfg = cfg;
    a.id = (uint8_t)id;
    a.max_seats = (uint8_t)t->max_seats;
    a.room = t->room;
    a.n = t->n;
    str_copy(a.name, sizeof a.name, t->name);
    for (int i = 0; i < t->n; i++) {
        struct player *p = &P[t->seat[i]];
        a.p[i].id = p->id;
        a.p[i].token = p->token;
        a.p[i].is_bot = p->is_bot;
        a.p[i].peer = p->peer;
        a.p[i].conn = &p->conn;
        str_copy(a.p[i].name, sizeof a.p[i].name, p->name);
    }
    snprintf(t->result_path, sizeof t->result_path, "%s/results/table%d-%ld-%u.txt",
             cfg->datadir, id, (long)time(NULL), next_id);
    snprintf(t->history_path, sizeof t->history_path, "%s/history/table%d-%ld.txt",
             cfg->datadir, id, (long)time(NULL));
    str_copy(a.result_path, sizeof a.result_path, t->result_path);
    str_copy(a.history_path, sizeof a.history_path, t->history_path);

    /* fork 前后屏蔽信号，免得子进程还没换掉处理函数就收到本该给大厅的 SIGINT */
    sigset_t block, old;
    sigemptyset(&block);
    sigaddset(&block, SIGINT);
    sigaddset(&block, SIGTERM);
    sigaddset(&block, SIGCHLD);
    sigprocmask(SIG_BLOCK, &block, &old);

    fflush(NULL);                      /* stdio 缓冲会被一起复制，不清空就会输出两遍 */
    pid_t pid = fork();
    if (pid < 0) {
        int e = errno;
        sigprocmask(SIG_SETMASK, &old, NULL);
        LOGE("fork 失败：%s", strerror(e));
        return -1;
    }

    if (pid == 0) {                    /* ---- 子进程：牌桌 ---- */
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sigemptyset(&sa.sa_mask);
        sa.sa_handler = SIG_DFL;
        sigaction(SIGCHLD, &sa, NULL);
        sigaction(SIGTERM, &sa, NULL);
        sa.sa_handler = SIG_IGN;       /* 终端 Ctrl+C 会发给整个进程组，由大厅统一收尾 */
        sigaction(SIGINT, &sa, NULL);
        sigprocmask(SIG_SETMASK, &old, NULL);

        char tag[16];
        snprintf(tag, sizeof tag, "牌桌%d", id);
        log_tag(tag);
        child_close_others(id);
        _exit(table_run(&a));          /* 不用 exit()：不能替父进程跑 atexit、刷缓冲 */
    }

    /* ---- 父进程：大厅 ---- */
    sigprocmask(SIG_SETMASK, &old, NULL);
    t->state = T_PLAYING;
    t->pid = pid;
    t->hand_no = 0;
    t->status_at = now_ms();
    t->warned = 0;
    for (int i = 0; i < t->n; i++) {
        struct player *p = &P[t->seat[i]];
        p->state = P_PLAYING;          /* fd 不关，只是不再放进 select */
        p->acct->chips -= cfg->buyin;
        p->acct->escrow += cfg->buyin;
        t->acct[i] = p->acct;
        str_copy(p->history, sizeof p->history, t->history_path);
        /* 收发缓冲里的内容已随 fork 交给子进程，父进程这份必须清空，否则会处理 / 发送两遍 */
        framer_reset(&p->conn.rx);
        p->conn.tx_len = 0;
    }
    LOGI("%s开打：牌桌进程 pid %ld，%d 人", t->name, (long)pid, t->n);
    ticker("%s开打，%d 人，奖池 %u MOP", t->name, t->n, (uint32_t)t->n * cfg->buyin);
    return 0;
}

/* ---- 回收牌桌进程 ---- */

static void on_frame(struct player *p, const struct frame *f);
static int  top_up(struct account *a);

static void process_frames(struct player *p)
{
    while (p->state != P_FREE && p->state != P_PLAYING && !p->conn.broken) {
        int rc = conn_next(&p->conn, &g_frame);
        if (rc == 0)
            return;
        if (rc < 0) {
            char a[32];
            LOGW("%s 发来的不是本协议的数据", addr_str(&p->peer, a, sizeof a));
            send_error(p, MSG_ERROR, ERR_PROTO, 0, "协议错误，连接关闭");
            p->conn.broken = 1;
            return;
        }
        if (p->state != P_CLOSING)
            on_frame(p, &g_frame);
    }
}

static void send_refund_notice(struct player *p, int id, const char *name, int reason)
{
    struct m_table_closed m;
    memset(&m, 0, sizeof m);
    m.table_id = (uint8_t)id;
    m.reason = (uint8_t)reason;
    snprintf(m.text, sizeof m.text, "%s的牌桌进程异常退出，报名费 %u MOP 已退还，其他牌桌不受影响",
             name, cfg->buyin);
    struct wbuf w = new_wbuf();
    enc_table_closed(&w, &m);
    send_to(p, MSG_TABLE_CLOSED, &w);
}

/* 提前离开、已经用另一条连接回到大厅的人：比赛打完了告诉他一声，奖金这时才入账 */
static void tell_result(const struct ltable *t, int i, int place, uint32_t prize)
{
    for (int k = 0; k < PLAYERS_MAX; k++) {
        struct player *p = &P[k];
        if (k == t->seat[i] || p->acct != t->acct[i] || (p->state != P_LOBBY && p->state != P_SEATED))
            continue;
        struct m_chat m;
        str_copy(m.from, sizeof m.from, SYSTEM_NAME);
        size_t pos = 0;
        text_append(m.text, sizeof m.text, &pos, "你离开的%s结束了：", t->name);
        if (place == 0)
            text_append(m.text, sizeof m.text, &pos, "牌桌异常，报名费已退还");
        else if (prize == 0)
            text_append(m.text, sizeof m.text, &pos, "第 %d 名", place);
        else
            text_append(m.text, sizeof m.text, &pos, "第 %d 名，奖金 %u MOP 已入账", place, prize);
        struct wbuf w = new_wbuf();
        enc_chat(&w, &m);
        send_to(p, MSG_CHAT, &w);
    }
}

static void finish_table(int id, int status)
{
    static struct table_result res;
    struct ltable t = T[id];           /* 拷一份，先把桌子腾出来 */

    /* 机器人桌提前关闭（EMPTY）也是正常结束，名次照样算数，只是没有人“夺冠” */
    int empty = WIFEXITED(status) && WEXITSTATUS(status) == TABLE_EXIT_EMPTY;
    int ok = WIFEXITED(status) && (WEXITSTATUS(status) == TABLE_EXIT_OK || empty) &&
             result_load(t.result_path, &res) == 0 && res.n == t.n;
    /* 服务器关闭时牌桌自己中止比赛：退款，但它已经通知过玩家，不必再报“异常” */
    int aborted = WIFEXITED(status) && WEXITSTATUS(status) == TABLE_EXIT_ABORTED;
    if (WIFSIGNALED(status))
        LOGW("%s的牌桌进程 %ld 被信号 %d 杀死，退还报名费", t.name, (long)t.pid, WTERMSIG(status));
    else if (!ok && !aborted)
        LOGW("%s的牌桌进程 %ld 异常退出，退出码 %d，退还报名费", t.name, (long)t.pid,
             WIFEXITED(status) ? WEXITSTATUS(status) : -1);

    memset(&T[id], 0, sizeof T[id]);
    for (int i = 0; i < t.n; i++) {
        struct account *acct = t.acct[i];
        acct->escrow -= cfg->buyin;
        if (ok) {
            uint32_t prize = hm_prize(t.n, res.p[i].place, cfg->buyin);
            acct->chips += prize;
            acct->games++;
            if (res.p[i].place == 1 && !empty) {
                acct->wins++;
                ticker("%s夺得%s冠军，奖金 %u MOP（共 %d 手）", acct->name, t.name, prize, res.hands);
            }
        } else {
            acct->chips += cfg->buyin;
        }
    }
    unlink(t.result_path);
    if (!ok && !aborted)
        ticker("%s的牌桌异常结束，报名费已退还", t.name);
    else if (ok && empty)
        ticker("%s的真人都离开了，牌局关闭", t.name);

    for (int i = 0; i < t.n; i++)
        tell_result(&t, i, ok ? res.p[i].place : 0, ok ? hm_prize(t.n, res.p[i].place, cfg->buyin) : 0);
    for (int i = 0; i < t.n; i++) {    /* 玩家沿原连接回到大厅 */
        struct player *p = &P[t.seat[i]];
        p->state = P_LOBBY;
        p->table = 0;
        p->since = now_ms();
        if (top_up(p->acct)) {
            struct m_chat m;
            str_copy(m.from, sizeof m.from, SYSTEM_NAME);
            snprintf(m.text, sizeof m.text, "你的虚拟筹码不够报名费了，已补到 %u MOP", p->acct->chips);
            struct wbuf w = new_wbuf();
            enc_chat(&w, &m);
            send_to(p, MSG_CHAT, &w);
        }
        if (ok) {
            framer_push(&p->conn.rx, res.p[i].rx, res.p[i].rx_len);
        } else {
            p->conn.rx.resync = 1;     /* 崩溃时可能正好读走了半帧，允许往后找下一帧 */
            if (!aborted)
                send_refund_notice(p, id, t.name, CLOSED_CRASHED);
        }
    }
    if (accounts_save() < 0)
        LOGE("保存账户失败：%s", strerror(errno));
    for (int i = 0; i < t.n; i++)      /* 全桌都回到大厅之后，再处理各自的残余数据 */
        process_frames(&P[t.seat[i]]);
    LOGI("%s已回收，%d 名玩家回到大厅", t.name, t.n);
}

static void reap_tables(void)
{
    int status;
    pid_t pid;
    /* 循环：多个子进程同时结束时 SIGCHLD 可能只来一次 [ch6]。
     * WNOHANG：还有别的牌桌在打，不能在这里等。 */
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0)
        for (int id = 1; id <= TABLES_MAX; id++)
            if (T[id].state == T_PLAYING && T[id].pid == pid)
                finish_table(id, status);
}

/* ---- 玩家请求 ---- */

static int name_ok(const char *s)
{
    size_t n = strlen(s);
    if (n == 0 || n > 24 || !utf8_ok(s))
        return 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p <= ' ')                 /* 控制字符已在解码时换成空格 */
            return 0;
        /* 看不见的字符（零宽空格、方向控制、BOM）能造出和别人一模一样的名字 */
        if (p[0] == 0xE2 && p[1] == 0x80 && ((p[2] >= 0x8B && p[2] <= 0x8F) || (p[2] >= 0xAA && p[2] <= 0xAE)))
            return 0;
        if (p[0] == 0xE2 && p[1] == 0x81 && p[2] >= 0xA0 && p[2] <= 0xAF)
            return 0;
        if ((p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF) || (p[0] == 0xE3 && p[1] == 0x80 && p[2] == 0x80) ||
            (p[0] == 0xC2 && p[1] == 0xA0))
            return 0;                  /* BOM、全角空格、不换行空格 */
    }
    return 1;
}

static const char *password_problem(const char *s)
{
    size_t n = strlen(s);
    return n < 4 ? "密码至少 4 个字符" : n > 64 ? "密码太长" : NULL;
}

/* 牌桌进程已经不管这条连接了（玩家中途退出或掉线），而且对端也关了。
 * 父进程手里还有一份 fd，用 MSG_PEEK 看一眼：只看不取，不会抢走牌桌进程要读的数据。 */
static int peer_gone(const struct player *p)
{
    char c;
    ssize_t n = recv(p->conn.fd, &c, 1, MSG_PEEK | MSG_DONTWAIT);
    return n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR);
}

static void login_fail(struct player *p, const struct frame *f, uint8_t code, const char *text)
{
    send_error(p, MSG_LOGIN_ERR, code, f->hdr.seq, text);
    if (++p->bad_logins >= BAD_LOGINS_MAX)
        p->conn.broken = 1;            /* 一条连接上没完没了地试，断开 */
}

/* 有人正用着这个账户（在线，或还有比赛没打完） */
static int account_busy(const struct account *a)
{
    for (int i = 0; i < PLAYERS_MAX; i++)
        if (P[i].state >= P_LOBBY && P[i].acct == a)
            return 1;
    for (int id = 1; id <= TABLES_MAX; id++)
        for (int i = 0; T[id].state == T_PLAYING && i < T[id].n; i++)
            if (T[id].acct[i] == a)
                return 1;
    return 0;
}

/* 虚拟筹码输光了就补满，没有充值 */
static int top_up(struct account *a)
{
    if (a->chips + a->escrow >= cfg->buyin)   /* 还有比赛没打完的，等结果出来再说 */
        return 0;
    a->chips = cfg->new_account_chips;
    LOGI("%s 的虚拟筹码不够报名，补到 %u", a->name, a->chips);
    return 1;
}

static void on_login(struct player *p, const struct frame *f, struct rbuf *r)
{
    struct m_login m;
    const char *why;
    if (dec_login(r, &m) < 0 || !name_ok(m.name)) {
        login_fail(p, f, ERR_NAME, "名字要 1～24 字节（8 个汉字以内），不能有空格");
        return;
    }

    /* 顺序有讲究：
     * 先核对密码，再查是否在线，否则不知道密码的人也能探出谁在线；
     * 查完在线再设密码，否则别人能趁你在线、账户还没密码时，抢先替你设一个。 */
    if (strcmp(m.name, SYSTEM_NAME) == 0) {
        login_fail(p, f, ERR_NAME_TAKEN, "这个名字是系统用的，换一个吧");
        return;
    }
    struct account *acct = account_find(m.name);
    if (acct && acct->bot && m.kind != KIND_BOT) {
        login_fail(p, f, ERR_NAME_TAKEN, "这个名字是机器人的，换一个吧");
        return;
    }
    if (acct && account_check(acct, &m, now_ms(), &why) < 0) {
        login_fail(p, f, ERR_PASSWORD, why);
        return;
    }
    if (!acct && m.secret_kind == SECRET_KEY) {
        login_fail(p, f, ERR_PASSWORD, "登录已失效，请重新输入密码");
        return;
    }
    int sets_password = m.secret_kind == SECRET_PASSWORD && (!acct || acct->iters == 0);
    if (sets_password && (why = password_problem(m.secret)) != NULL) {
        login_fail(p, f, ERR_PASSWORD, why);
        return;
    }
    for (int i = 0; i < PLAYERS_MAX; i++)
        if (&P[i] != p && P[i].state >= P_LOBBY && strcmp(P[i].name, m.name) == 0 &&
            !(P[i].state == P_PLAYING && peer_gone(&P[i]))) {
            login_fail(p, f, ERR_NAME_TAKEN, "这个名字已经在线");
            return;
        }
    if (!acct) {
        acct = account_add(m.name, cfg->new_account_chips, account_busy);
        if (!acct) {
            login_fail(p, f, ERR_FULL, "账户已满");
            return;
        }
        acct->bot = m.kind == KIND_BOT;
    }
    if (sets_password && account_set_password(acct, m.secret) < 0) {
        login_fail(p, f, ERR_INTERNAL, "服务器出错，请稍后再试");
        return;
    }
    top_up(acct);
    account_new_key(acct);
    accounts_save();

    str_copy(p->name, sizeof p->name, m.name);
    p->is_bot = m.kind == KIND_BOT;
    p->acct = acct;
    p->id = next_id++;
    p->token = rng_u32(&rng);
    p->state = P_LOBBY;
    p->since = now_ms();

    struct m_login_ok ok = {
        .player_id = p->id, .token = p->token, .chips = acct->chips, .udp_port = cfg->port
    };
    memcpy(ok.key, acct->key, sizeof ok.key);
    struct wbuf w = new_wbuf();
    enc_login_ok(&w, &ok);
    send_to(p, MSG_LOGIN_OK, &w);
    LOGI("%s 登录（id %u%s）", p->name, p->id, p->is_bot ? "，机器人" : "");
}

static void on_list(struct player *p)
{
    struct m_table_list m;
    memset(&m, 0, sizeof m);
    for (int id = 1; id <= TABLES_MAX; id++) {
        struct ltable *t = &T[id];
        if (t->state == T_FREE)
            continue;
        struct m_table_entry *e = &m.t[m.n++];
        e->id = (uint8_t)id;
        e->state = t->state == T_WAITING ? TABLE_WAITING : TABLE_PLAYING;
        e->seated = (uint8_t)t->n;
        e->max_seats = (uint8_t)t->max_seats;
        e->hand_no = t->hand_no;
        e->room = t->room;
        str_copy(e->name, sizeof e->name, t->name);
        str_copy(e->owner, sizeof e->owner, table_owner(t) ? table_owner(t)->name : "");
    }
    struct wbuf w = new_wbuf();
    enc_table_list(&w, &m);
    send_to(p, MSG_TABLE_LIST, &w);
}

static int can_afford(struct player *p, uint32_t seq)
{
    if (p->acct->chips >= cfg->buyin)
        return 1;
    send_error(p, MSG_ERROR, ERR_CHIPS, seq, "筹码不够报名费");
    return 0;
}

static void on_create(struct player *p, const struct frame *f, struct rbuf *r)
{
    struct m_create m;
    if (dec_create(r, &m) < 0) {
        send_error(p, MSG_ERROR, ERR_PROTO, f->hdr.seq, "CREATE_TABLE 格式不对");
        return;
    }
    if (!can_afford(p, f->hdr.seq))
        return;
    int id = 1;
    while (id <= TABLES_MAX && T[id].state != T_FREE)
        id++;
    if (id > TABLES_MAX) {
        send_error(p, MSG_ERROR, ERR_FULL, f->hdr.seq, "桌子已满");
        return;
    }
    struct ltable *t = &T[id];
    memset(t, 0, sizeof *t);
    t->state = T_WAITING;
    t->max_seats = m.max_seats >= 2 && m.max_seats <= SEATS_MAX ? m.max_seats : SEATS_MAX;
    t->room = room_pick(&rooms, &rng, table_by_room);
    str_copy(t->name, sizeof t->name, name_ok(m.name) ? m.name : PLACES[(id - 1) % NPLACES]);
    t->seat[t->n++] = (int)(p - P);
    p->table = id;
    p->state = P_SEATED;
    p->since = now_ms();
    LOGI("%s 开了第 %d 桌 %s，房间号 %u", p->name, id, t->name, t->room);
    send_table_state(id);
}

static void sit_down(struct player *p, const struct frame *f, int id)
{
    struct ltable *t = &T[id];
    if (t->state == T_PLAYING) {
        send_error(p, MSG_ERROR, ERR_STARTED, f->hdr.seq, "这一桌已经开打，不能中途加入，可以看直播");
        return;
    }
    if (t->n >= t->max_seats) {
        send_error(p, MSG_ERROR, ERR_FULL, f->hdr.seq, "这张桌子坐满了");
        return;
    }
    if (!can_afford(p, f->hdr.seq))
        return;
    t->seat[t->n++] = (int)(p - P);
    p->table = id;
    p->state = P_SEATED;
    p->since = now_ms();
    LOGI("%s 坐到第 %d 桌 %s", p->name, id, t->name);
    send_table_state(id);
}

static void on_join(struct player *p, const struct frame *f, struct rbuf *r)
{
    struct m_join m;
    if (dec_join(r, &m) < 0 || m.table_id < 1 || m.table_id > TABLES_MAX ||
        T[m.table_id].state == T_FREE)
        send_error(p, MSG_ERROR, ERR_NO_TABLE, f->hdr.seq, "没有这张桌子");
    else
        sit_down(p, f, m.table_id);
}

static void on_join_room(struct player *p, const struct frame *f, struct rbuf *r)
{
    struct m_join_room m;
    int id = dec_join_room(r, &m) == 0 ? table_by_room(m.room) : 0;
    if (id == 0)
        send_error(p, MSG_ERROR, ERR_NO_TABLE, f->hdr.seq, "没有这个房间，可能号码抄错了，或者已经散了");
    else
        sit_down(p, f, id);
}

static void on_start(struct player *p, const struct frame *f)
{
    struct ltable *t = &T[p->table];
    if (table_owner(t) != p) {
        send_error(p, MSG_ERROR, ERR_NOT_OWNER, f->hdr.seq, "只有房主能开始");
        return;
    }
    if (t->n < 2) {
        send_error(p, MSG_ERROR, ERR_STATE, f->hdr.seq, "至少要两个人");
        return;
    }
    if (spawn_table(p->table) < 0)
        send_error(p, MSG_ERROR, ERR_INTERNAL, f->hdr.seq, "开桌失败");
}

static void on_chat(struct player *p, struct rbuf *r)
{
    struct m_chat m;
    if (dec_chat(r, &m) < 0 || !m.text[0])
        return;
    str_copy(m.from, sizeof m.from, p->name);      /* 发言人以服务器记录为准，不信客户端填的 */
    struct wbuf w = new_wbuf();
    enc_chat(&w, &m);
    for (int i = 0; i < PLAYERS_MAX; i++)
        if (P[i].state == P_LOBBY || P[i].state == P_SEATED)
            send_to(&P[i], MSG_CHAT, &w);
}

static size_t my_summary(const struct player *p, char *buf, size_t cap)
{
    size_t pos = 0;
    text_append(buf, cap, &pos, "%s：筹码 %u MOP，参赛 %u 场，夺冠 %u 次\n", p->name,
                p->acct->chips + p->acct->escrow, p->acct->games, p->acct->wins);
    return pos;
}

static void on_history(struct player *p, struct rbuf *r)
{
    static char text[HISTORY_TAIL + 64];
    struct m_get_history m;
    if (dec_get_history(r, &m) < 0)
        return;
    size_t n = 0;
    if (m.kind == HISTORY_RANK) {
        struct account *top[10];
        int k = accounts_top(top, 10);
        for (int i = 0; i < k; i++)
            text_append(text, sizeof text, &n, "%2d. %s  %u MOP  参赛 %u  夺冠 %u\n", i + 1,
                        top[i]->name, top[i]->chips + top[i]->escrow, top[i]->games, top[i]->wins);
    } else if (m.kind == HISTORY_HANDS) {
        FILE *f = p->history[0] ? fopen(p->history, "r") : NULL;
        if (!f) {
            text_append(text, sizeof text, &n, "还没有牌谱\n");
        } else {
            fseek(f, 0, SEEK_END);
            long size = ftell(f);
            fseek(f, size > HISTORY_TAIL ? size - HISTORY_TAIL : 0, SEEK_SET);
            n = fread(text, 1, HISTORY_TAIL, f);
            fclose(f);
        }
    } else {
        n = my_summary(p, text, sizeof text);
    }
    send_text(p, m.kind, text, n);
}

/* QUIT：先发结算，再 shutdown(SHUT_WR) 告诉对方“我说完了”，等对方也关 [ch6 half-close] */
static void on_quit(struct player *p)
{
    char text[TEXT_CAP];
    size_t n = 0;
    if (p->state == P_SEATED)
        leave_waiting_table(p);
    if (p->acct)
        n = my_summary(p, text, sizeof text);
    text_append(text, sizeof text, &n, "再见！\n");
    send_text(p, HISTORY_ME, text, n);
    p->state = P_CLOSING;
    p->since = now_ms();
    if (p->conn.tx_len == 0)
        shutdown(p->conn.fd, SHUT_WR);
}

static void on_frame(struct player *p, const struct frame *f)
{
    struct rbuf r;
    rb_init(&r, f->payload, f->hdr.length);

    if (f->hdr.type == MSG_QUIT) {
        on_quit(p);
        return;
    }
    if (p->state == P_HELLO) {
        if (f->hdr.type == MSG_LOGIN)
            on_login(p, f, &r);
        else
            send_error(p, MSG_ERROR, ERR_STATE, f->hdr.seq, "请先登录");
        return;
    }

    switch (f->hdr.type) {
    case MSG_LIST_TABLES: on_list(p);          return;
    case MSG_CHAT:        on_chat(p, &r);      return;
    case MSG_GET_HISTORY: on_history(p, &r);   return;
    case MSG_PRESENCE:                         /* 这两种是说给牌桌听的，比赛刚好结束才会走到这里 */
    case MSG_SHOW:        return;
    case MSG_CREATE_TABLE:
        if (p->state == P_LOBBY) { on_create(p, f, &r); return; }
        break;
    case MSG_JOIN_TABLE:
        if (p->state == P_LOBBY) { on_join(p, f, &r); return; }
        break;
    case MSG_JOIN_ROOM:
        if (p->state == P_LOBBY) { on_join_room(p, f, &r); return; }
        break;
    case MSG_LEAVE_TABLE:
        if (p->state == P_SEATED) { leave_waiting_table(p); return; }
        break;
    case MSG_START:
        if (p->state == P_SEATED) { on_start(p, f); return; }
        break;
    default:
        break;
    }
    /* 比赛刚结束时，客户端可能还有一个迟到的 ACTION 在路上，走到这里属正常情况 */
    char text[TEXT_CAP];
    snprintf(text, sizeof text, "现在不能执行 %s", msg_name(f->hdr.type));
    send_error(p, MSG_ERROR, ERR_STATE, f->hdr.seq, text);
}

/* ---- I/O 事件 ---- */

static void on_accept(void)
{
    struct sockaddr_in peer;
    int fd;
    while ((fd = tcp_accept(lfd, &peer)) >= 0) {
        char a[32];
        int slot = 0;
        while (slot < PLAYERS_MAX && P[slot].state != P_FREE)
            slot++;
        if (slot == PLAYERS_MAX || fd >= FD_SETSIZE) {   /* FD_SET 超过 FD_SETSIZE 会写越界 [ch7] */
            LOGW("人数已满，拒绝 %s", addr_str(&peer, a, sizeof a));
            close(fd);
            continue;
        }
        struct player *p = &P[slot];
        memset(p, 0, sizeof *p);
        set_nonblock(fd);
        tcp_tune(fd);
        conn_init(&p->conn, fd);
        p->peer = peer;
        p->state = P_HELLO;
        p->since = now_ms();
        LOGI("新连接 %s", addr_str(&peer, a, sizeof a));

        struct m_hello m;
        str_copy(m.banner, sizeof m.banner, MUST_BANNER);
        str_copy(m.server, sizeof m.server, server_name);
        struct wbuf w = new_wbuf();
        enc_hello(&w, &m);
        send_to(p, MSG_HELLO, &w);     /* 连上后的第一句话：Hello, MUST! */
    }
}

static void on_readable(struct player *p)
{
    int n = conn_fill(&p->conn);
    if (n > 0)
        process_frames(p);
    else if (n == 0)
        player_close(p, p->state == P_CLOSING ? "正常退出" : "对端关闭");
    else if (n == -1)
        player_close(p, strerror(errno));
}

static void on_udp(void)
{
    uint8_t pkt[PROTO_UDP_MAX + 1], out[PROTO_UDP_MAX];
    for (int k = 0; k < 64; k++) {
        struct sockaddr_in from;
        socklen_t flen = sizeof from;
        ssize_t n = recvfrom(ufd, pkt, sizeof pkt, 0, (struct sockaddr *)&from, &flen);
        if (n < 0)
            return;
        struct msg_hdr h;
        struct rbuf r;
        if (proto_unpack_udp(pkt, (size_t)n, &h, &r) < 0)
            continue;                  /* 不认识的数据报直接丢，UDP 上谁都能发 */

        if (h.type == MSG_DISCOVER) {  /* 广播找服务器 → 单播回应 [ch8] */
            struct m_discover d;
            if (dec_discover(&r, &d) < 0)
                continue;
            struct m_offer o = { .nonce = d.nonce, .tcp_port = cfg->port };
            for (int i = 0; i < PLAYERS_MAX; i++)
                o.players = (uint8_t)(o.players + (P[i].state >= P_LOBBY && !P[i].is_bot));   /* 只数真人 */
            for (int i = 1; i <= TABLES_MAX; i++)
                o.tables = (uint8_t)(o.tables + (T[i].state != T_FREE));
            str_copy(o.server, sizeof o.server, server_name);
            struct wbuf w = new_wbuf();
            enc_offer(&w, &o);
            size_t len = proto_pack(out, sizeof out, MSG_OFFER, h.seq, w.buf, w.len);
            sendto(ufd, out, len, 0, (struct sockaddr *)&from, flen);
        } else if (h.type == MSG_PING) {   /* 心跳：原样回送 [ch3 echo] */
            struct m_ping m;
            if (dec_ping(&r, &m) < 0)
                continue;
            for (int i = 0; i < PLAYERS_MAX; i++)
                if (P[i].state >= P_LOBBY && P[i].id == m.player_id && P[i].token == m.token &&
                    addr_same_ip(&P[i].peer, &from)) {
                    size_t len = proto_pack(out, sizeof out, MSG_PONG, h.seq,
                                            pkt + PROTO_HDR_LEN, h.length);
                    sendto(ufd, out, len, 0, (struct sockaddr *)&from, flen);
                }
        } else if (h.type == MSG_TABLE_STATUS) {   /* 牌桌进程经本机回环上报 */
            struct m_status m;
            if (dec_status(&r, &m) < 0 || from.sin_addr.s_addr != htonl(INADDR_LOOPBACK) ||
                m.table_id < 1 || m.table_id > TABLES_MAX)
                continue;
            struct ltable *t = &T[m.table_id];
            if (t->state == T_PLAYING && (uint32_t)t->pid == m.pid) {
                t->hand_no = m.hand_no;
                t->status_at = now_ms();
                t->warned = 0;
            }
        }
    }
}

static void on_tick(uint64_t now)
{
    for (int i = 0; i < PLAYERS_MAX; i++) {
        struct player *p = &P[i];
        if (p->state == P_HELLO && now - p->since > LOGIN_TIMEOUT_MS)
            player_close(p, "超时未登录");
        else if (p->state == P_CLOSING && now - p->since > CLOSE_TIMEOUT_MS)
            player_close(p, "半关闭后对方迟迟不关");
    }
    for (int id = 1; id <= TABLES_MAX; id++)
        if (T[id].state == T_PLAYING && !T[id].warned && now - T[id].status_at > STATUS_STALE_MS) {
            T[id].warned = 1;
            LOGW("%s已 %d 秒没有上报，牌桌进程 %ld 可能卡住了", T[id].name,
                 STATUS_STALE_MS / 1000, (long)T[id].pid);
        }
}

/* ---- 启动、关闭 ---- */

static int make_dirs(void)
{
    char path[300];
    mkdir(cfg->datadir, 0755);
    snprintf(path, sizeof path, "%s/results", cfg->datadir);
    mkdir(path, 0755);
    snprintf(path, sizeof path, "%s/history", cfg->datadir);
    if (mkdir(path, 0755) < 0 && errno != EEXIST)
        return -1;
    return 0;
}

static int open_all(void)
{
    if (make_dirs() < 0 || accounts_open(cfg->datadir) < 0) {
        LOGE("数据目录 %s 不可用：%s", cfg->datadir, strerror(errno));
        return -1;
    }
    lfd = tcp_listen(cfg->bind_ip, cfg->port, 64);
    if (lfd < 0) {
        LOGE("TCP %u：%s", (unsigned)cfg->port, strerror(errno));
        return -1;
    }
    ufd = udp_bind(cfg->bind_ip, cfg->port);   /* 与 TCP 同号：两者的端口空间互相独立 [ch1.2] */
    if (ufd < 0) {
        LOGE("UDP %u：%s", (unsigned)cfg->port, strerror(errno));
        return -1;
    }
    mfd = mcast_sender(cfg->mcast_if);
    if (mfd < 0)
        LOGW("多播不可用：%s", strerror(errno));
    if (gethostname(server_name, sizeof server_name) < 0)   /* [ch4] */
        str_copy(server_name, sizeof server_name, "unknown");
    server_name[sizeof server_name - 1] = '\0';
    rng_init_os(&rng);
    return 0;
}

static void shutdown_all(void)
{
    LOGI("正在关闭……");
    for (int id = 1; id <= TABLES_MAX; id++)
        if (T[id].state == T_PLAYING)
            kill(T[id].pid, SIGTERM);

    uint64_t end = now_ms() + 3000;    /* 给牌桌 3 秒收尾，不听话的直接杀 */
    for (;;) {
        int left = 0;
        reap_tables();
        for (int id = 1; id <= TABLES_MAX; id++)
            left += T[id].state == T_PLAYING;
        if (left == 0)
            break;
        if (now_ms() > end)
            for (int id = 1; id <= TABLES_MAX; id++)
                if (T[id].state == T_PLAYING)
                    kill(T[id].pid, SIGKILL);
        struct timeval tv = { .tv_sec = 0, .tv_usec = 50000 };
        select(0, NULL, NULL, NULL, &tv);
    }

    for (int i = 0; i < PLAYERS_MAX; i++)
        if (P[i].state != P_FREE) {
            send_error(&P[i], MSG_ERROR, ERR_SHUTDOWN, 0, "服务器关闭");
            conn_close(&P[i].conn);
        }
    accounts_save();
    close(lfd);
    close(ufd);
    if (mfd >= 0)
        close(mfd);
}

/* ---- 主循环 [ch7] ---- */

static int lobby_side(const struct player *p)
{
    return p->state != P_FREE && p->state != P_PLAYING && p->conn.fd >= 0;
}

int lobby_run(const struct server_cfg *c)
{
    cfg = c;
    log_tag("大厅");
    install_signals();
    if (open_all() < 0)
        return 1;
    LOGI("%s 已启动：TCP %u，UDP %u", server_name, (unsigned)cfg->port, (unsigned)cfg->port);

    uint64_t next_tick = now_ms() + 1000;
    while (!g_stop) {
        if (g_child) {
            g_child = 0;
            reap_tables();
        }

        fd_set rfds, wfds;
        FD_ZERO(&rfds);
        FD_ZERO(&wfds);
        FD_SET(lfd, &rfds);
        FD_SET(ufd, &rfds);
        int maxfd = lfd > ufd ? lfd : ufd;
        for (int i = 0; i < PLAYERS_MAX; i++) {
            if (!lobby_side(&P[i]))
                continue;
            FD_SET(P[i].conn.fd, &rfds);
            if (conn_want_write(&P[i].conn))
                FD_SET(P[i].conn.fd, &wfds);
            if (P[i].conn.fd > maxfd)
                maxfd = P[i].conn.fd;
        }

        /* 信号若恰好在检查标志之后、进 select 之前到达，最多晚 1 秒处理 */
        struct timeval tv = { .tv_sec = 1, .tv_usec = 0 };
        int n = select(maxfd + 1, &rfds, &wfds, NULL, &tv);
        if (n < 0 && errno != EINTR) {     /* EINTR：SIGCHLD 等打断，回到循环开头处理 */
            LOGE("select：%s", strerror(errno));
            break;
        }

        if (n > 0) {
            if (FD_ISSET(ufd, &rfds))
                on_udp();
            for (int i = 0; i < PLAYERS_MAX; i++) {
                struct player *p = &P[i];
                if (lobby_side(p) && FD_ISSET(p->conn.fd, &wfds)) {
                    conn_flush(&p->conn);
                    if (p->state == P_CLOSING && p->conn.tx_len == 0)
                        shutdown(p->conn.fd, SHUT_WR);
                }
                if (lobby_side(p) && FD_ISSET(p->conn.fd, &rfds))
                    on_readable(p);
            }
            /* accept 放最后：本轮关掉的 fd 号可能立刻被新连接复用，
             * 放前面的话 FD_ISSET 会把旧结果误认到新连接头上。 */
            if (FD_ISSET(lfd, &rfds))
                on_accept();
        }

        for (int i = 0; i < PLAYERS_MAX; i++)
            if (lobby_side(&P[i]) && P[i].conn.broken)
                player_close(&P[i], "连接出错");

        uint64_t now = now_ms();
        if (now >= next_tick) {
            on_tick(now);
            next_tick = now + 1000;
        }
    }
    shutdown_all();
    return 0;
}
