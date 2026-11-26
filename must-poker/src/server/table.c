/* table.c —— 牌桌进程
 *
 * 游戏线程（本文件）：select 同时等本桌玩家的 TCP 和本桌的 UDP，
 * select 的超时参数就是行动倒计时 [ch7]。牌局状态只有这一个线程会碰，不需要锁。
 * 后台线程（worker.c）：写牌谱、发多播、向大厅上报 [ch9]。 */
#include "server/table.h"
#include "common/messages.h"
#include "common/net.h"
#include "common/util.h"
#include "game/eval.h"
#include "game/holdem.h"
#include "server/result.h"
#include "server/worker.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define TICK_MS     1000
#define HB_LOST_MS  10000
#define FLUSH_MS    1000
#define DANMAKU_PER_TICK 5

enum phase { PH_STARTING, PH_HAND, PH_PAUSE, PH_OVER };

struct seat {
    struct table_player *info;
    struct conn *c;
    int      connected;     /* 本进程还持有这条 TCP */
    int      closing;       /* 收到 QUIT：发完剩余数据就 shutdown */
    int      away;          /* 网关说他的浏览器走了有一会儿了；连接还在，随时可能回来 */
    int      hb_seen, hb_lost;
    uint64_t last_ping;
};

struct table {
    struct table_args *a;
    struct holdem g;
    struct worker wk;
    struct seat   s[SEATS_MAX];
    int        udp;
    uint16_t   udp_port;
    enum phase phase;
    uint64_t   deadline;    /* 当前阶段的截止时刻（行动倒计时 / 两手之间的停顿） */
    uint64_t   next_tick;
    int        state_dirty; /* 需要重发 TABLE_STATE */
    int        shown;       /* 本手摊过牌 */
    int        open[SEATS_MAX];   /* 底牌已经亮给全桌，可以公开 */
    int        runout;      /* 最后一次行动之后，一口气翻了几轮公共牌 */
    unsigned   choosing;    /* 按位：还没决定亮不亮的真人 */
    uint64_t   look_until;  /* 刚有人亮牌，至少停到这个时刻，让别人看清 */
    int        final;       /* 进入停顿时比赛已经分出胜负：停完就结束 */
    int        humans, bots;      /* 开打时各有几个 */
    int        abandoned;
    int        danmaku_left;
    uint32_t   epoch;
    char       last[TEXT_CAP];
    char       hist[PROTO_UDP_MAX - PROTO_HDR_LEN];   /* 攒够一手牌再交给后台线程 */
    size_t     hist_len;
};

static volatile sig_atomic_t g_term;
static void on_term(int sig) { (void)sig; g_term = 1; }

static struct table  T;        /* 每个牌桌进程只有一张桌；放静态区是因为任务队列有 300 KB */
static struct frame  g_frame;
static uint8_t       g_buf[PROTO_MAX_PAYLOAD];

/* ---- 发送 ---- */

/* 他选好了亮不亮（或者走了，不用等他了）。真人都选好就不必等到点 */
static void decided(int i)
{
    if (!(T.choosing & 1u << i))
        return;
    T.choosing &= ~(1u << i);
    if (T.phase != PH_PAUSE || T.choosing)
        return;
    uint64_t t = now_ms() + (uint64_t)T.a->cfg->pause_ms / 8;
    if (t < T.look_until)
        t = T.look_until;
    if (t < T.deadline)
        T.deadline = t;
}

static void drop_player(int i, const char *why)
{
    struct seat *s = &T.s[i];
    if (!s->connected)
        return;
    LOGI("%s 离开牌桌：%s", s->info->name, why);
    s->connected = 0;
    decided(i);
    close(s->c->fd);           /* 只减少引用计数，父进程那份还开着 [ch6] */
    s->c->fd = -1;
    hm_leave(&T.g, i);
    T.state_dirty = 1;
}

static void send_to(int i, uint8_t type, const struct wbuf *w)
{
    struct seat *s = &T.s[i];
    if (s->connected && !s->closing && conn_send(s->c, type, w->buf, w->len) < 0)
        drop_player(i, "发送失败");
}

static void broadcast(uint8_t type, const struct wbuf *w)
{
    for (int i = 0; i < T.a->n; i++)
        send_to(i, type, w);
}

static struct wbuf new_wbuf(void)
{
    struct wbuf w;
    wb_init(&w, g_buf, sizeof g_buf);
    return w;
}

static void send_error(int i, uint8_t code, uint32_t ref_seq, const char *text)
{
    struct m_error m = { .code = code, .ref_seq = ref_seq };
    str_copy(m.text, sizeof m.text, text);
    struct wbuf w = new_wbuf();
    enc_error(&w, &m);
    send_to(i, MSG_ERROR, &w);
}

static void send_chat(const char *from, const char *text)
{
    struct m_chat m;
    str_copy(m.from, sizeof m.from, from);
    str_copy(m.text, sizeof m.text, text);
    struct wbuf w = new_wbuf();
    enc_chat(&w, &m);
    broadcast(MSG_CHAT, &w);
}

static uint8_t seat_flags(int i)
{
    const struct hm_seat *h = &T.g.seat[i];
    uint8_t f = 0;
    if (T.s[i].connected)     f |= SEAT_CONNECTED;
    if (h->alive)             f |= SEAT_ALIVE;
    if (h->alive && h->in_hand) f |= SEAT_IN_HAND;
    if (h->allin)             f |= SEAT_ALLIN;
    if (T.s[i].hb_lost)       f |= SEAT_HB_LOST;
    if (T.s[i].info->is_bot)  f |= SEAT_BOT;
    return f;
}

static void broadcast_state(void)
{
    struct m_table_state m;
    memset(&m, 0, sizeof m);
    m.table_id = T.a->id;
    m.state = TABLE_PLAYING;
    m.max_seats = T.a->max_seats;
    m.udp_port = T.udp_port;
    m.live_port = (uint16_t)(MUST_LIVE_PORT + T.a->id);
    m.room = T.a->room;
    str_copy(m.name, sizeof m.name, T.a->name);
    m.nseats = (uint8_t)T.a->n;
    for (int i = 0; i < T.a->n; i++) {
        struct m_seat_info *o = &m.seat[i];
        o->seat = (uint8_t)i;
        o->flags = seat_flags(i);
        o->place = (uint8_t)T.g.seat[i].place;
        o->player_id = T.s[i].info->id;
        o->stack = T.g.seat[i].stack;
        str_copy(o->name, sizeof o->name, T.s[i].info->name);
    }
    struct wbuf w = new_wbuf();
    enc_table_state(&w, &m);
    T.state_dirty = 0;
    broadcast(MSG_TABLE_STATE, &w);
}

/* 给观众的快照：完整、自包含、可重复。丢了哪一包都没关系，下一包会补上 [ch8]。 */
static void push_snapshot(void)
{
    struct m_snapshot m;
    memset(&m, 0, sizeof m);
    m.epoch = T.epoch;
    m.table_id = T.a->id;
    m.udp_port = T.udp_port;
    m.hand_no = (uint32_t)T.g.hand_no;
    m.pot = hm_pot(&T.g);
    m.sb = T.g.sb;
    m.bb = T.g.bb;
    m.street = (uint8_t)T.g.street;
    m.button = (uint8_t)T.g.button;
    m.to_act = T.g.to_act >= 0 ? (uint8_t)T.g.to_act : 0xFF;
    m.shown = (uint8_t)T.shown;
    m.nboard = (uint8_t)T.g.nboard;
    memcpy(m.board, T.g.board, sizeof m.board);
    m.nseats = (uint8_t)T.a->n;
    for (int i = 0; i < T.a->n; i++) {
        struct m_snap_seat *o = &m.seat[i];
        const struct hm_seat *h = &T.g.seat[i];
        o->seat = (uint8_t)i;
        o->flags = seat_flags(i);
        o->stack = h->stack;
        o->street_bet = h->street_bet;
        /* 多播谁都能收到，没亮开的底牌绝不能放进去 */
        o->c[0] = T.open[i] ? h->hole[0] : CARD_NONE;
        o->c[1] = T.open[i] ? h->hole[1] : CARD_NONE;
        str_copy(o->name, sizeof o->name, T.s[i].info->name);
    }
    m.room = T.a->room;
    str_copy(m.name, sizeof m.name, T.a->name);
    str_copy(m.last, sizeof m.last, T.last);
    m.server_port = T.a->cfg->port;

    struct wbuf w = new_wbuf();
    enc_snapshot(&w, &m);
    worker_push(&T.wk, JOB_SNAPSHOT, w.buf, w.len);
}

static void push_status(void)
{
    struct m_status m = {
        .table_id = T.a->id, .alive = (uint8_t)hm_alive(&T.g), .pid = (uint32_t)getpid(),
        .hand_no = (uint32_t)T.g.hand_no, .bb = T.g.bb, .dropped = worker_dropped(&T.wk)
    };
    struct wbuf w = new_wbuf();
    enc_status(&w, &m);
    worker_push(&T.wk, JOB_STATUS, w.buf, w.len);
}

/* ---- 牌谱 ---- */

static void flush_history(void)
{
    if (T.hist_len > 0)
        worker_push(&T.wk, JOB_HISTORY, T.hist, T.hist_len);
    T.hist_len = 0;
}

static void note(const char *line)     /* 记一行牌谱，同时作为快照里的“最近动作” */
{
    str_copy(T.last, sizeof T.last, line);
    if (T.hist_len + strlen(line) + 2 > sizeof T.hist)
        flush_history();
    text_append(T.hist, sizeof T.hist, &T.hist_len, "%s\n", line);
}

/* ---- 引擎事件 → 网络消息 ---- */

static const char *pname(int seat) { return T.s[seat].info->name; }

static void on_event(const struct hm_event *e)
{
    char line[TEXT_CAP], c1[16], c2[16];
    size_t pos = 0;
    struct wbuf w = new_wbuf();

    switch (e->type) {
    case HM_EV_HAND_START: {
        struct m_hand_start m = {
            .hand_no = (uint32_t)T.g.hand_no, .sb = T.g.sb, .bb = T.g.bb,
            .level = (uint8_t)T.g.level, .button = (uint8_t)e->a,
            .sb_seat = (uint8_t)e->b, .bb_seat = (uint8_t)e->c
        };
        enc_hand_start(&w, &m);
        broadcast(MSG_HAND_START, &w);
        T.shown = T.runout = 0;
        T.choosing = 0;
        memset(T.open, 0, sizeof T.open);
        text_append(line, sizeof line, &pos, "第 %d 手  盲注 %u/%u  庄家 %s",
                    T.g.hand_no, T.g.sb, T.g.bb, pname(e->a));
        note(line);
        break;
    }
    case HM_EV_HOLE: {
        struct m_hole m = { .c = { T.g.seat[e->seat].hole[0], T.g.seat[e->seat].hole[1] } };
        enc_hole(&w, &m);
        send_to(e->seat, MSG_HOLE_CARDS, &w);      /* 底牌只沿本人的 TCP 连接发；牌谱也不记 */
        break;
    }
    case HM_EV_ACTION: {
        struct m_player_action m = {
            .seat = (uint8_t)e->seat, .action = (uint8_t)e->a, .is_auto = (uint8_t)e->is_auto,
            .amount = e->amount, .street_bet = e->street_bet, .stack = e->stack, .pot = e->pot
        };
        enc_player_action(&w, &m);
        broadcast(MSG_PLAYER_ACTION, &w);
        T.runout = 0;
        text_append(line, sizeof line, &pos, "%s %s", pname(e->seat), hm_action_name(e->a));
        if (e->a == HM_BET || e->a == HM_RAISE || e->a == HM_ALLIN)
            text_append(line, sizeof line, &pos, "到 %u", e->street_bet);
        else if (e->amount > 0)
            text_append(line, sizeof line, &pos, " %u", e->amount);
        if (e->is_auto)
            text_append(line, sizeof line, &pos, "（自动）");
        note(line);
        break;
    }
    case HM_EV_STREET: {
        static const char *const NAME[] = { "翻牌前", "翻牌", "转牌", "河牌", "摊牌" };
        struct m_board m = { .street = (uint8_t)e->a, .n = (uint8_t)e->nboard };
        memcpy(m.c, T.g.board, sizeof m.c);
        enc_board(&w, &m);
        broadcast(MSG_COMMUNITY_CARDS, &w);
        T.runout++;
        text_append(line, sizeof line, &pos, "%s", NAME[e->a]);
        for (int i = 0; i < e->nboard; i++)
            text_append(line, sizeof line, &pos, " %s", card_text(T.g.board[i], c1));
        note(line);
        break;
    }
    case HM_EV_SHOWDOWN: {
        struct m_showdown m;
        memset(&m, 0, sizeof m);
        for (int i = 0; i < T.a->n; i++) {
            const struct hm_seat *h = &T.g.seat[i];
            if (!h->must_show)
                continue;                  /* 输了的人亮不亮由他自己定 */
            T.open[i] = 1;
            struct m_show_entry *o = &m.e[m.n++];
            o->seat = (uint8_t)i;
            o->c[0] = h->hole[0];
            o->c[1] = h->hole[1];
            str_copy(o->hand, sizeof o->hand, eval_name(h->hand_value));
            pos = 0;
            text_append(line, sizeof line, &pos, "%s 摊牌 %s %s（%s）", pname(i),
                        card_text(h->hole[0], c1), card_text(h->hole[1], c2), o->hand);
            note(line);
        }
        enc_showdown(&w, &m);
        broadcast(MSG_SHOWDOWN, &w);
        T.shown = 1;
        break;
    }
    case HM_EV_POT:
    case HM_EV_UNCALLED: {
        struct m_pot m = {
            .kind = e->type == HM_EV_POT ? POT_WIN : POT_UNCALLED,
            .index = (uint8_t)e->a, .seat = (uint8_t)e->seat, .amount = e->amount
        };
        enc_pot(&w, &m);
        broadcast(MSG_POT_AWARD, &w);
        text_append(line, sizeof line, &pos,
                    e->type == HM_EV_POT ? "%s 赢得 %u" : "退还 %s 没人跟的 %u",
                    pname(e->seat), e->amount);
        note(line);
        break;
    }
    case HM_EV_BUST:
        text_append(line, sizeof line, &pos, "%s 出局，第 %d 名", pname(e->seat), e->a);
        note(line);
        T.state_dirty = 1;
        break;
    case HM_EV_HAND_END:
        T.state_dirty = 1;
        break;
    case HM_EV_GAME_END:
        text_append(line, sizeof line, &pos, "%s 夺冠！", pname(e->seat));
        note(line);
        break;
    default:
        break;
    }
}

/* 引擎推进之后统一走这里：翻译事件、通知下一个行动者、给观众推快照 */
static void after_engine(void)
{
    for (int i = 0; i < T.g.nev; i++)
        on_event(&T.g.ev[i]);
    int progressed = T.g.nev > 0;
    T.g.nev = 0;

    if (!T.g.hand_active)
        flush_history();
    if (T.state_dirty)
        broadcast_state();

    if (T.g.hand_active && progressed) {
        int i = T.g.to_act;
        struct hm_legal lg;
        hm_get_legal(&T.g, i, &lg);
        struct m_turn m = {
            .seat = (uint8_t)i, .timeout_s = (uint16_t)((T.a->cfg->turn_ms + 999) / 1000),
            .to_call = lg.to_call, .min_to = lg.min_to, .max_to = lg.max_to, .pot = hm_pot(&T.g)
        };
        m.flags = (uint8_t)((lg.can_check ? TURN_CAN_CHECK : 0) |
                            (lg.can_raise ? TURN_CAN_RAISE : 0) |
                            (lg.is_bet ? TURN_IS_BET : 0));
        struct wbuf w = new_wbuf();
        enc_turn(&w, &m);
        broadcast(MSG_YOUR_TURN, &w);
        T.deadline = now_ms() + (uint64_t)T.a->cfg->turn_ms;
    }
    if (progressed)
        push_snapshot();
}

/* ---- 两手之间：看结果、选亮不亮 ---- */

/* 真人，而且还在。认输了、只是在等回大厅的不算；出局了留下来看的算 */
static int present(int i)
{
    const struct seat *s = &T.s[i];
    return !s->info->is_bot && s->connected && !s->closing && !s->away && !T.g.seat[i].leaving;
}

/* pause_ms 是留给人看清结果、选亮不亮的。客户端要先把这一手的结尾一步步放完
 * （分池、摊牌，全下之后还有一轮轮翻牌），这段时间另加。 */
static uint64_t pause_len(void)
{
    uint64_t p = (uint64_t)T.a->cfg->pause_ms;
    return p + p * (uint64_t)((T.shown ? 62 : 27) + 29 * T.runout) / 100;
}

static void begin_pause(uint64_t now)
{
    struct m_hand_end m = { .hand_no = (uint32_t)T.g.hand_no, .over = (uint8_t)hm_over(&T.g) };
    T.phase = PH_PAUSE;
    T.final = m.over;
    T.choosing = 0;
    T.look_until = 0;
    for (int i = 0; i < T.a->n; i++)
        if (hm_dealt(&T.g, i) && !T.open[i]) {
            m.can_show |= (uint8_t)(1u << i);
            if (present(i))
                T.choosing |= 1u << i;
        }
    m.pause_ms = T.final && !T.choosing ? 0 : (uint32_t)pause_len();   /* 打完了又没人要选：马上出名次 */
    T.deadline = now + m.pause_ms;
    struct wbuf w = new_wbuf();
    enc_hand_end(&w, &m);
    broadcast(MSG_HAND_END, &w);
}

static void on_show(int i, struct rbuf *r, uint32_t seq)
{
    struct m_show m;
    if (dec_show(r, &m) < 0) {
        send_error(i, ERR_PROTO, seq, "SHOW 格式不对");
        return;
    }
    if (T.phase != PH_PAUSE || !hm_dealt(&T.g, i)) {
        send_error(i, ERR_STATE, seq, T.phase == PH_HAND ? "这一手还没打完，或者下一手已经开始，现在不能亮牌"
                                                         : "现在不能亮牌");
        return;
    }
    if (m.show && !T.open[i]) {
        const struct hm_seat *h = &T.g.seat[i];
        struct m_show_cards o = { .seat = (uint8_t)i, .c = { h->hole[0], h->hole[1] } };
        if (T.g.nboard >= 3) {
            card_t c[7] = { h->hole[0], h->hole[1] };
            memcpy(c + 2, T.g.board, (size_t)T.g.nboard);
            str_copy(o.hand, sizeof o.hand, eval_name(eval_best(c, 2 + T.g.nboard)));
        }
        T.open[i] = 1;
        struct wbuf w = new_wbuf();
        enc_show_cards(&w, &o);
        broadcast(MSG_SHOW_CARDS, &w);

        char line[TEXT_CAP], c1[16], c2[16];
        snprintf(line, sizeof line, "%s 亮牌 %s %s", pname(i), card_text(o.c[0], c1), card_text(o.c[1], c2));
        note(line);
        flush_history();
        push_snapshot();
        T.look_until = now_ms() + (uint64_t)T.a->cfg->pause_ms / 2;
        if (T.deadline < T.look_until)
            T.deadline = T.look_until;
    }
    decided(i);
}

/* ---- 机器人桌：真人都走了，就不陪它们打完 ---- */

static int only_bots_left(void)
{
    if (T.bots == 0 || T.humans == 0)          /* 没有机器人就打到分出胜负；全是机器人的是在练 */
        return 0;
    for (int i = 0; i < T.a->n; i++)
        if (present(i))
            return 0;
    return 1;
}

static void abandon(void)
{
    for (int i = 0; i < T.a->n; i++)
        if (!T.s[i].info->is_bot)
            hm_leave(&T.g, i);                 /* 走了算认输，排在还在打的后面 */
    hm_abandon(&T.g);
    T.g.nev = 0;                               /* 不用一个个播报出局，下面一句话说清楚 */
    T.abandoned = 1;
    T.phase = PH_OVER;
    note("真人都离开了，牌局关闭");
    LOGI("%s的真人都离开了，牌局关闭", T.a->name);
}

/* ---- 推进牌局：把所有“到点该做的事”做完，直到必须等人或等时间 ---- */

static void pump(void)
{
    for (;;) {
        uint64_t now = now_ms();
        switch (T.phase) {
        case PH_STARTING:
        case PH_PAUSE:
            hm_drop_leavers(&T.g);         /* 两手之间有人走了 */
            if (T.g.nev > 0)
                after_engine();
            /* 最后一手也要停一停，让人选亮不亮；因为别人走了才分出胜负的，不用等 */
            if (hm_over(&T.g) && (!T.final || now >= T.deadline)) {
                T.phase = PH_OVER;
                return;
            }
            if (now < T.deadline)
                return;
            if (hm_start_hand(&T.g) < 0) {
                T.phase = PH_OVER;
                return;
            }
            T.phase = PH_HAND;
            after_engine();
            continue;

        case PH_HAND:
            if (!T.g.hand_active) {
                begin_pause(now);
                continue;
            }
            if (T.g.seat[T.g.to_act].leaving || now >= T.deadline) {
                /* 已离场的人立即代劳；超时的人能过牌就过牌，否则弃牌 */
                hm_auto(&T.g);
                after_engine();
                continue;
            }
            return;

        default:
            return;
        }
    }
}

/* ---- TCP：玩家消息 ---- */

static void on_quit(int i)
{
    /* 优雅退出 [ch6 half-close]：
     * 客户端发 QUIT 后 shutdown(SHUT_WR)，等着读完我们的最后一条消息直到 EOF。
     * 这里发完也要 shutdown 而不是只 close：父进程还握着同一条连接，
     * close 只减引用计数，FIN 发不出去，客户端会一直等。 */
    struct seat *s = &T.s[i];
    char text[TEXT_CAP];
    snprintf(text, sizeof text, "你已退出%s，剩余筹码 %u 作废，名次在比赛结束后入账。再见！\n",
             T.a->name, T.g.seat[i].stack);
    struct wbuf w = new_wbuf();
    put_u8(&w, HISTORY_ME);
    put_u8(&w, 1);
    put_bytes(&w, text, strlen(text));
    send_to(i, MSG_HISTORY_DATA, &w);
    if (s->connected)
        s->closing = 1;
    decided(i);
    hm_leave(&T.g, i);
    T.state_dirty = 1;
}

static void on_frame(int i, const struct frame *f)
{
    struct rbuf r;
    rb_init(&r, f->payload, f->hdr.length);

    switch (f->hdr.type) {
    case MSG_ACTION: {
        struct m_action m;
        if (dec_action(&r, &m) < 0) {
            send_error(i, ERR_PROTO, f->hdr.seq, "ACTION 格式不对");
            return;
        }
        int rc = hm_act(&T.g, i, m.action, m.amount);
        if (rc != HM_OK)
            send_error(i, ERR_ACTION, f->hdr.seq, hm_strerror(rc));
        else
            after_engine();
        return;
    }
    case MSG_SHOW:
        on_show(i, &r, f->hdr.seq);
        return;
    case MSG_PRESENCE: {
        struct m_presence m;
        if (dec_presence(&r, &m) == 0) {
            T.s[i].away = !m.here;
            if (T.s[i].away)
                decided(i);
        }
        return;
    }
    case MSG_CHAT: {
        struct m_chat m;
        if (dec_chat(&r, &m) == 0 && m.text[0])
            send_chat(pname(i), m.text);
        return;
    }
    case MSG_LEAVE_TABLE:
        hm_leave(&T.g, i);
        T.state_dirty = 1;
        send_error(i, ERR_STATE, f->hdr.seq, "已认输离座，比赛结束后自动回到大厅；想立刻走请退出");
        return;
    case MSG_QUIT:
        on_quit(i);
        return;
    default:
        send_error(i, ERR_STATE, f->hdr.seq, "比赛进行中，不能使用大厅功能");
        return;
    }
}

static void process_frames(int i)
{
    struct seat *s = &T.s[i];
    while (s->connected && !s->closing && T.phase != PH_OVER) {
        int rc = conn_next(s->c, &g_frame);
        if (rc == 0)
            return;
        if (rc < 0) {
            drop_player(i, "协议错误");
            return;
        }
        on_frame(i, &g_frame);
        pump();
    }
}

static void on_readable(int i)
{
    int n = conn_fill(T.s[i].c);
    if (n > 0)
        process_frames(i);
    else if (n == 0)
        drop_player(i, "对端关闭");
    else if (n == -1)
        drop_player(i, strerror(errno));
}

static void on_writable(int i)
{
    struct seat *s = &T.s[i];
    if (conn_flush(s->c) < 0)
        drop_player(i, "发送失败");
}

/* QUIT 的玩家：剩余数据发完之后关掉写方向，并放弃自己这份 fd */
static void finish_closing(void)
{
    for (int i = 0; i < T.a->n; i++) {
        struct seat *s = &T.s[i];
        if (s->connected && s->closing && s->c->tx_len == 0) {
            shutdown(s->c->fd, SHUT_WR);   /* 作用于连接本身，立即发 FIN，不看引用计数 */
            drop_player(i, "主动退出");
        }
    }
}

/* ---- UDP：心跳、弹幕。只影响显示，绝不影响牌局 ---- */

static void on_udp(void)
{
    uint8_t pkt[PROTO_UDP_MAX + 1];
    for (int k = 0; k < 32; k++) {
        struct sockaddr_in from;
        socklen_t flen = sizeof from;
        ssize_t n = recvfrom(T.udp, pkt, sizeof pkt, 0, (struct sockaddr *)&from, &flen);
        if (n < 0)
            return;
        struct msg_hdr h;
        struct rbuf r;
        if (proto_unpack_udp(pkt, (size_t)n, &h, &r) < 0)
            continue;

        if (h.type == MSG_PING) {
            struct m_ping m;
            if (dec_ping(&r, &m) < 0)
                continue;
            for (int i = 0; i < T.a->n; i++) {
                struct seat *s = &T.s[i];
                if (s->info->id != m.player_id || s->info->token != m.token ||
                    !addr_same_ip(&s->info->peer, &from))
                    continue;
                s->last_ping = now_ms();
                s->hb_seen = 1;
                if (s->hb_lost) {
                    s->hb_lost = 0;
                    T.state_dirty = 1;
                }
                /* 原样回送 [ch3 echo server]，只把类型改成 PONG */
                uint8_t out[PROTO_UDP_MAX];
                size_t len = proto_pack(out, sizeof out, MSG_PONG, h.seq,
                                        pkt + PROTO_HDR_LEN, h.length);
                sendto(T.udp, out, len, 0, (struct sockaddr *)&from, flen);
            }
        } else if (h.type == MSG_DANMAKU) {
            struct m_danmaku m;
            if (dec_danmaku(&r, &m) == 0 && m.text[0] && T.danmaku_left > 0) {
                T.danmaku_left--;
                struct wbuf w = new_wbuf();
                enc_danmaku(&w, &m);
                worker_push(&T.wk, JOB_DANMAKU, w.buf, w.len);
            }
        }
    }
}

static void on_tick(uint64_t now)
{
    T.danmaku_left = DANMAKU_PER_TICK;
    for (int i = 0; i < T.a->n; i++) {
        struct seat *s = &T.s[i];
        if (s->connected && s->hb_seen && !s->hb_lost && now - s->last_ping > HB_LOST_MS) {
            s->hb_lost = 1;
            T.state_dirty = 1;
            LOGW("%s 的 UDP 心跳中断（只标记，不影响牌局）", s->info->name);
        }
    }
    push_snapshot();       /* 没有新动作也每秒补一份，刚加入的观众最多等 1 秒 */
    push_status();
}

/* ---- 收尾 ---- */

static void save_result(void)
{
    static struct table_result r;
    memset(&r, 0, sizeof r);
    r.hands = T.g.hand_no;
    r.n = T.a->n;
    for (int i = 0; i < T.a->n; i++) {
        struct result_player *p = &r.p[i];
        p->id = T.s[i].info->id;
        p->place = T.g.seat[i].place;
        if (T.s[i].connected && !T.s[i].closing) {
            const struct framer *rx = &T.s[i].c->rx;
            p->rx_len = rx->len;
            memcpy(p->rx, rx->buf, rx->len);
        }
    }
    if (result_save(T.a->result_path, &r) < 0)
        LOGE("写结果文件 %s 失败：%s", T.a->result_path, strerror(errno));
}

static void send_closed(int reason, const char *text)
{
    struct m_table_closed m;
    memset(&m, 0, sizeof m);
    m.table_id = T.a->id;
    m.reason = (uint8_t)reason;
    str_copy(m.text, sizeof m.text, text);
    if (reason == CLOSED_NORMAL || reason == CLOSED_EMPTY)
        for (int place = 1; place <= T.a->n; place++)
            for (int i = 0; i < T.a->n; i++)
                if (T.g.seat[i].place == place) {
                    struct m_closed_entry *o = &m.e[m.n++];
                    o->place = (uint8_t)place;
                    o->prize = hm_prize(T.a->n, place, T.a->cfg->buyin);
                    str_copy(o->name, sizeof o->name, pname(i));
                }
    struct wbuf w = new_wbuf();
    enc_table_closed(&w, &m);
    broadcast(MSG_TABLE_CLOSED, &w);
}

/* 退出前尽力把发缓冲里剩下的发完，最多等 1 秒 */
static void flush_all(void)
{
    uint64_t end = now_ms() + FLUSH_MS;
    for (;;) {
        fd_set wfds;
        FD_ZERO(&wfds);
        int maxfd = -1;
        for (int i = 0; i < T.a->n; i++)
            if (T.s[i].connected && conn_want_write(T.s[i].c)) {
                FD_SET(T.s[i].c->fd, &wfds);
                if (T.s[i].c->fd > maxfd)
                    maxfd = T.s[i].c->fd;
            }
        uint64_t now = now_ms();
        if (maxfd < 0 || now >= end)
            break;
        struct timeval tv = { .tv_sec = (time_t)((end - now) / 1000),
                              .tv_usec = (int)((end - now) % 1000 * 1000) };
        if (select(maxfd + 1, NULL, &wfds, NULL, &tv) > 0)
            for (int i = 0; i < T.a->n; i++)
                if (T.s[i].connected && T.s[i].c->fd >= 0 && FD_ISSET(T.s[i].c->fd, &wfds))
                    on_writable(i);
    }
    finish_closing();
}

/* ---- 主循环 ---- */

static int open_udp(void)
{
    T.udp = udp_bind(T.a->cfg->bind_ip, (uint16_t)(T.a->cfg->port + T.a->id));
    if (T.udp < 0) {
        LOGW("UDP %d 被占用，改用系统分配的端口", T.a->cfg->port + T.a->id);
        T.udp = udp_bind(T.a->cfg->bind_ip, 0);
    }
    if (T.udp < 0)
        return -1;
    T.udp_port = sock_port(T.udp);     /* 实际端口随 TABLE_STATE 告诉玩家 */
    return 0;
}

static void wait_io(void)
{
    /* fd_set 和 timeout 都会被 select 改写，每一轮都必须重新填 [ch7 两个常见错误] */
    fd_set rfds, wfds;
    FD_ZERO(&rfds);
    FD_ZERO(&wfds);
    FD_SET(T.udp, &rfds);
    int maxfd = T.udp;
    for (int i = 0; i < T.a->n; i++) {
        struct seat *s = &T.s[i];
        if (!s->connected)
            continue;
        if (!s->closing)
            FD_SET(s->c->fd, &rfds);
        if (conn_want_write(s->c))
            FD_SET(s->c->fd, &wfds);
        if (s->c->fd > maxfd)
            maxfd = s->c->fd;
    }

    uint64_t now = now_ms();
    uint64_t next = T.deadline < T.next_tick ? T.deadline : T.next_tick;
    uint64_t wait = next > now ? next - now : 0;
    struct timeval tv = { .tv_sec = (time_t)(wait / 1000), .tv_usec = (int)(wait % 1000 * 1000) };

    int n = select(maxfd + 1, &rfds, &wfds, NULL, &tv);
    if (n <= 0)
        return;                        /* 超时，或被信号打断（EINTR）：回主循环处理 */

    if (FD_ISSET(T.udp, &rfds))
        on_udp();
    for (int i = 0; i < T.a->n; i++) {
        struct seat *s = &T.s[i];
        if (s->connected && FD_ISSET(s->c->fd, &wfds))
            on_writable(i);
        if (s->connected && !s->closing && T.phase != PH_OVER && FD_ISSET(s->c->fd, &rfds))
            on_readable(i);
    }
}

int table_run(struct table_args *args)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_term;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);

    memset(&T, 0, sizeof T);
    T.a = args;
    T.epoch = (uint32_t)time(NULL) ^ ((uint32_t)getpid() << 16);
    if (open_udp() < 0) {
        LOGE("打不开 UDP：%s", strerror(errno));
        return TABLE_EXIT_ERROR;
    }
    /* 线程在 fork 之后才创建：在已有多个线程的进程里 fork，
     * 子进程只剩调用者一个线程，其他线程持有的锁会永远解不开。 */
    if (worker_start(&T.wk, args->id, args->cfg->port, args->cfg->mcast_if,
                     args->history_path) < 0) {
        LOGE("后台线程启动失败：%s", strerror(errno));
        return TABLE_EXIT_ERROR;
    }

    struct rng rng;
    if (args->cfg->seed)
        rng_init_seed(&rng, args->cfg->seed + args->id);
    else
        rng_init_os(&rng);
    hm_init(&T.g, args->n, args->cfg->start_stack, args->cfg->hands_per_level, &rng);

    for (int i = 0; i < args->n; i++) {
        T.s[i].info = &args->p[i];
        T.s[i].c = args->p[i].conn;
        T.s[i].connected = args->p[i].conn->fd >= 0;
        if (args->p[i].is_bot)
            T.bots++;
        else
            T.humans++;
        if (!T.s[i].connected)
            hm_leave(&T.g, i);
    }
    LOGI("%s开打，%d 人，UDP %u", args->name, args->n, (unsigned)T.udp_port);

    char line[TEXT_CAP];
    snprintf(line, sizeof line, "===== %s（第 %u 桌）%d 人赛 =====", args->name,
             (unsigned)args->id, args->n);
    note(line);
    broadcast_state();

    T.phase = PH_STARTING;
    T.deadline = now_ms() + (uint64_t)args->cfg->start_ms;
    T.next_tick = now_ms();

    /* 大厅 fork 之前可能已经多读了几个字节到收缓冲，select 不会再通知，先处理掉 */
    for (int i = 0; i < args->n; i++)
        process_frames(i);

    while (!g_term) {
        pump();
        if (T.state_dirty)
            broadcast_state();
        finish_closing();
        if (T.phase != PH_OVER && only_bots_left()) {
            if (hm_over(&T.g))
                T.phase = PH_OVER;             /* 胜负已分，只是在等人选亮不亮 */
            else
                abandon();
        }
        if (T.phase == PH_OVER)
            break;
        uint64_t now = now_ms();
        if (now >= T.next_tick) {
            on_tick(now);
            T.next_tick = now + TICK_MS;
        }
        wait_io();
    }

    flush_history();
    push_snapshot();
    int code;
    if (T.phase == PH_OVER) {
        worker_stop(&T.wk);            /* 先等牌谱写完 */
        save_result();                 /* 从这里起不能再读玩家的 socket */
        if (T.abandoned)
            send_closed(CLOSED_EMPTY, "真人玩家都离开了，和机器人的牌局到此为止");
        else
            send_closed(CLOSED_NORMAL, "比赛结束");
        code = T.abandoned ? TABLE_EXIT_EMPTY : TABLE_EXIT_OK;
    } else {
        worker_stop(&T.wk);
        send_closed(CLOSED_ABORTED, "服务器正在关闭，报名费已退还");
        code = TABLE_EXIT_ABORTED;
    }
    flush_all();
    LOGI("%s结束，共 %d 手，后台队列丢弃 %u 个任务", args->name, T.g.hand_no, T.wk.dropped);
    return code;
}
