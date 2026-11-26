/* client.c —— 玩家客户端（终端版）
 *
 * 单线程，一个 select 同时等四样东西 [ch7]：
 *   键盘（fd 0）、TCP（牌局）、connect 过的 UDP（心跳）、多播 UDP（跑马灯）。
 *
 * 键盘用 read(0) 自己切行，不用 fgets(stdin)：stdio 会一次多读几行放进自己的缓冲，
 * 之后 select 看不到这些数据，第二条命令就会“卡住”直到再敲一次回车。 */
#include "client/session.h"
#include "common/net.h"
#include "common/util.h"
#include "game/cards.h"
#include "game/holdem.h"

#include <arpa/inet.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static struct session S;
static struct frame   F;
static uint8_t        g_buf[1024];

static int  g_tty, g_need_prompt = 1, g_quit;
static char g_name[NAME_CAP], g_password[SECRET_CAP];
static int  g_ticker = -1;                    /* 跑马灯多播 socket */

static int     g_in_table;                    /* 0 大厅，1 等开打，2 比赛中 */
static uint8_t g_seat = 0xFF;
static struct m_table_state g_tbl;
static struct m_turn g_turn;
static int     g_my_turn, g_udp_warned;
static card_t  g_hole[2] = { CARD_NONE, CARD_NONE };

/* ---- 输出 ---- */

static const char *C(const char *code) { return g_tty ? code : ""; }
#define RESET  C("\033[0m")
#define BOLD   C("\033[1m")
#define DIM    C("\033[2m")
#define RED    C("\033[31m")
#define GREEN  C("\033[1;32m")
#define YELLOW C("\033[1;33m")
#define CYAN   C("\033[1;36m")
#define PURPLE C("\033[35m")

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
    va_list ap;
    if (g_tty)
        printf("\r\033[K");                   /* 盖掉提示符那一行 */
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    putchar('\n');
    g_need_prompt = 1;
}

static void prompt(void)
{
    if (!g_need_prompt)
        return;
    g_need_prompt = 0;
    if (g_tty)
        printf("%s%s> %s", g_my_turn ? GREEN : DIM, g_my_turn ? "轮到你" : "", RESET);
    fflush(stdout);
}

static const char *card(card_t c, char b[32])
{
    return g_tty ? card_ansi(c, b) : card_text(c, b);
}

static const char *who(uint8_t seat)
{
    if (seat == g_seat)
        return "你";
    for (int i = 0; i < g_tbl.nseats; i++)
        if (g_tbl.seat[i].seat == seat)
            return g_tbl.seat[i].name;
    return "?";
}

static void print_text(const char *text, size_t n)     /* 多行文本：保留换行，去掉其他控制字符 */
{
    static int at_line_start = 1;             /* 一段文本会分几块到达，块尾不一定是行尾 */
    if (g_tty && at_line_start)
        printf("\r\033[K");
    for (size_t i = 0; i < n; i++) {
        unsigned char ch = (unsigned char)text[i];
        if (ch >= 0x20 || ch == '\n')
            putchar(ch);
    }
    if (n > 0)
        at_line_start = text[n - 1] == '\n';
    g_need_prompt = 1;
}

static void help(void)
{
    say("%s大厅%s  list 桌子列表 | create [名字] [人数] 开桌 | join 桌号或房间号 | start 开始 | leave 离桌", BOLD, RESET);
    say("%s牌桌%s  fold 弃牌 | check 过牌 | call 跟注 | bet 数额 | raise 加到多少 | allin 全下", BOLD, RESET);
    say("      一手打完：show 亮出底牌 | muck 不亮（不理会就是不亮）");
    say("%s其他%s  chat 内容 | say 弹幕 | me 我的战绩 | rank 排行榜 | hands 牌谱 | net 网络状况 | quit", BOLD, RESET);
    say("%s      命令也可以用首字母或中文，如 f、弃牌；输入 /must 有彩蛋%s", DIM, RESET);
}

/* ---- 发送 ---- */

static struct wbuf new_wbuf(void)
{
    struct wbuf w;
    wb_init(&w, g_buf, sizeof g_buf);
    return w;
}

static void send_action(uint8_t action, uint32_t amount)
{
    struct m_action m = { .action = action, .amount = amount };
    struct wbuf w = new_wbuf();
    enc_action(&w, &m);
    session_send(&S, MSG_ACTION, &w);
}

static void send_show(uint8_t show)
{
    struct m_show m = { .show = show };
    struct wbuf w = new_wbuf();
    enc_show(&w, &m);
    session_send(&S, MSG_SHOW, &w);
}

static void send_history(uint8_t kind)
{
    struct m_get_history m = { .kind = kind };
    struct wbuf w = new_wbuf();
    enc_get_history(&w, &m);
    session_send(&S, MSG_GET_HISTORY, &w);
}

static void send_danmaku(const char *text)
{
    struct m_danmaku m;
    str_copy(m.from, sizeof m.from, g_name);
    str_copy(m.text, sizeof m.text, text);
    struct wbuf w = new_wbuf();
    enc_danmaku(&w, &m);
    uint8_t pkt[PROTO_UDP_MAX];
    size_t n = proto_pack(pkt, sizeof pkt, MSG_DANMAKU, 1, w.buf, w.len);
    if (S.udp >= 0 && send(S.udp, pkt, n, 0) < 0)
        say("%s弹幕没发出去：%s%s", DIM, strerror(errno), RESET);
}

/* ---- 键盘命令 ---- */

static int is(const char *cmd, const char *a, const char *b, const char *c)
{
    return strcmp(cmd, a) == 0 || strcmp(cmd, b) == 0 || strcmp(cmd, c) == 0;
}

static void on_command(char *line)
{
    while (*line == ' ')
        line++;
    if (!*line)
        return;
    char *arg = line + strcspn(line, " ");
    if (*arg) {
        *arg++ = '\0';
        while (*arg == ' ')
            arg++;
    }

    if (is(line, "fold", "f", "弃牌"))              send_action(HM_FOLD, 0);
    else if (is(line, "check", "k", "过牌"))        send_action(HM_CHECK, 0);
    else if (is(line, "call", "c", "跟注"))         send_action(HM_CALL, 0);
    else if (is(line, "allin", "a", "全下"))        send_action(HM_ALLIN, 0);
    else if (is(line, "bet", "b", "下注"))          send_action(HM_BET, (uint32_t)strtoul(arg, NULL, 10));
    else if (is(line, "raise", "r", "加注"))        send_action(HM_RAISE, (uint32_t)strtoul(arg, NULL, 10));
    else if (is(line, "show", "亮", "亮牌"))        send_show(1);
    else if (is(line, "muck", "m", "不亮"))         send_show(0);
    else if (is(line, "list", "l", "列表"))         session_send(&S, MSG_LIST_TABLES, NULL);
    else if (is(line, "start", "s", "开始"))        session_send(&S, MSG_START, NULL);
    else if (is(line, "leave", "离桌", "离开")) {
        session_send(&S, MSG_LEAVE_TABLE, NULL);
        if (g_in_table == 1) {
            g_in_table = 0;
            say("已离桌");
        }
    } else if (is(line, "create", "开桌", "建桌")) {
        struct m_create m;
        memset(&m, 0, sizeof m);
        char name[NAME_CAP] = "";
        int seats = 0;
        if (sscanf(arg, "%d", &seats) != 1)
            sscanf(arg, "%31s %d", name, &seats);
        str_copy(m.name, sizeof m.name, name);
        m.max_seats = seats > 0 && seats < 256 ? (uint8_t)seats : 0;
        struct wbuf w = new_wbuf();
        enc_create(&w, &m);
        session_send(&S, MSG_CREATE_TABLE, &w);
    } else if (is(line, "join", "j", "加入")) {
        unsigned long n = strtoul(arg, NULL, 10);
        struct wbuf w = new_wbuf();
        if (n > TABLES_MAX) {                 /* 桌号最多两位，六位的是房间号 */
            struct m_join_room m = { .room = (uint32_t)n };
            enc_join_room(&w, &m);
            session_send(&S, MSG_JOIN_ROOM, &w);
        } else {
            struct m_join m = { .table_id = (uint8_t)n };
            enc_join(&w, &m);
            session_send(&S, MSG_JOIN_TABLE, &w);
        }
    } else if (is(line, "chat", "聊天", "说")) {
        struct m_chat m;
        memset(&m, 0, sizeof m);
        str_copy(m.text, sizeof m.text, arg);
        struct wbuf w = new_wbuf();
        enc_chat(&w, &m);
        session_send(&S, MSG_CHAT, &w);
    } else if (is(line, "say", "弹幕", "danmaku")) {
        send_danmaku(arg);
    } else if (is(line, "me", "我", "战绩")) {
        send_history(HISTORY_ME);
    } else if (is(line, "rank", "排行", "排行榜")) {
        send_history(HISTORY_RANK);
    } else if (is(line, "hands", "牌谱", "history")) {
        send_history(HISTORY_HANDS);
    } else if (is(line, "net", "网络", "延迟")) {
        int samples, loss = session_loss(&S, &samples);
        char a[32];
        if (S.hb.unreachable)
            say("%sUDP 不可达%s（端口 %u）", RED, RESET, (unsigned)S.cur_udp);
        else if (loss < 0)
            say("心跳刚开始，还没有数据");
        else
            say("服务器 %s  UDP 端口 %u  往返 %.2f ms  最近 %d 个心跳丢了 %d%%%s",
                addr_str(&S.server, a, sizeof a), (unsigned)S.cur_udp, S.hb.rtt_ms, samples, loss,
                S.drop_pct ? "（含人为模拟）" : "");
    } else if (strcmp(line, "/must") == 0) {
        say("%s        意诚格物%s", CYAN, RESET);
        say("%s  澳门科技大学 · 网络程序设计%s", DIM, RESET);
    } else if (is(line, "quit", "q", "退出")) {
        g_quit = 1;
    } else if (is(line, "help", "h", "帮助")) {
        help();
    } else {
        say("不认识的命令 %s，输入 help 查看", line);
    }
}

static void on_stdin(void)
{
    static char buf[1024];
    static size_t len;
    ssize_t n = read(STDIN_FILENO, buf + len, sizeof buf - 1 - len);
    if (n <= 0) {
        g_quit = 1;                           /* Ctrl+D，或管道里的脚本结束了 */
        return;
    }
    len += (size_t)n;
    g_need_prompt = 1;
    for (;;) {                                /* 一次 read 可能拿到多行 */
        buf[len] = '\0';
        char *nl = memchr(buf, '\n', len);
        if (!nl)
            break;
        *nl = '\0';
        if (nl > buf && nl[-1] == '\r')
            nl[-1] = '\0';
        on_command(buf);
        size_t used = (size_t)(nl - buf) + 1;
        memmove(buf, buf + used, len - used);
        len -= used;
    }
    if (len == sizeof buf - 1)
        len = 0;                              /* 一行太长，丢弃 */
}

/* ---- 服务器消息 ---- */

static void on_table_state(struct rbuf *r)
{
    struct m_table_state m;
    if (dec_table_state(r, &m) < 0)
        return;
    for (int i = 0; i < m.nseats; i++)
        if (m.seat[i].player_id == S.player_id)
            g_seat = m.seat[i].seat;

    if (m.state == TABLE_WAITING) {
        g_in_table = 1;
        g_tbl = m;
        say("%s【%s】%s第 %u 桌，房间号 %s%u%s，等待中 %u/%u，房主 %s", CYAN, m.name, RESET, (unsigned)m.table_id,
            BOLD, m.room, RESET, (unsigned)m.nseats, (unsigned)m.max_seats, who(m.owner_seat));
        for (int i = 0; i < m.nseats; i++)
            say("   %d. %s%s", i + 1, m.seat[i].name, m.seat[i].flags & SEAT_BOT ? "（机器人）" : "");
        if (g_seat == m.owner_seat && m.nseats >= 2)
            say("   人够了，输入 start 开始");
        return;
    }

    if (g_in_table != 2) {
        g_in_table = 2;
        say("%s【%s】比赛开始，%u 人%s  观战：spectator %u（多播端口 %u）", CYAN, m.name,
            (unsigned)m.nseats, RESET, (unsigned)m.table_id, (unsigned)m.live_port);
    } else {
        for (int i = 0; i < m.nseats && i < g_tbl.nseats; i++) {
            uint8_t was = g_tbl.seat[i].flags, now = m.seat[i].flags;
            if (m.seat[i].place > 1 && g_tbl.seat[i].place == 0)
                say("%s%s 出局，第 %u 名%s", RED, who((uint8_t)i), (unsigned)m.seat[i].place, RESET);
            if ((was & SEAT_CONNECTED) && !(now & SEAT_CONNECTED))
                say("%s%s 离线%s", DIM, who((uint8_t)i), RESET);
            if (!(was & SEAT_HB_LOST) && (now & SEAT_HB_LOST))
                say("%s%s 的心跳中断，可能掉线%s", DIM, who((uint8_t)i), RESET);
            if ((was & SEAT_HB_LOST) && !(now & SEAT_HB_LOST))
                say("%s%s 的心跳恢复%s", DIM, who((uint8_t)i), RESET);
        }
    }
    g_tbl = m;
    session_udp_to(&S, m.udp_port);           /* 心跳从大厅换到牌桌进程 */
}

static void on_turn(struct rbuf *r)
{
    g_my_turn = 0;
    if (dec_turn(r, &g_turn) < 0 || g_turn.seat != g_seat)
        return;
    g_my_turn = 1;
    char b1[32], b2[32], opt[256];
    size_t pos = 0;
    if (g_turn.flags & TURN_CAN_CHECK)
        text_append(opt, sizeof opt, &pos, "check 过牌");
    else
        text_append(opt, sizeof opt, &pos, "call 跟注 %u", g_turn.to_call);
    if (g_turn.flags & TURN_CAN_RAISE)
        text_append(opt, sizeof opt, &pos, " | %s %u～%u | allin 全下",
                    g_turn.flags & TURN_IS_BET ? "bet" : "raise", g_turn.min_to, g_turn.max_to);
    text_append(opt, sizeof opt, &pos, " | fold 弃牌");
    say("%s轮到你%s（%u 秒）  底牌 %s %s  底池 %u  %s%s", GREEN, RESET, (unsigned)g_turn.timeout_s,
        card(g_hole[0], b1), card(g_hole[1], b2), g_turn.pot, opt, g_tty ? "\a" : "");
}

static void on_frame(const struct frame *f)
{
    struct rbuf r;
    char b1[32], b2[32];
    rb_init(&r, f->payload, f->hdr.length);

    switch (f->hdr.type) {
    case MSG_HELLO: {
        struct m_hello m;
        if (dec_hello(&r, &m) < 0)
            break;
        say("%s%s%s  （%s）", CYAN, m.banner, RESET, m.server);
        session_login(&S, g_name, KIND_HUMAN, g_password);
        break;
    }
    case MSG_LOGIN_OK: {
        struct m_login_ok m;
        if (dec_login_ok(&r, &m) < 0)
            break;
        session_logged_in(&S, &m);
        say("%s 登录成功，筹码 %s%u MOP%s", g_name, YELLOW, m.chips, RESET);
        say("%s仅虚拟筹码，负责任博彩%s", DIM, RESET);
        help();
        session_send(&S, MSG_LIST_TABLES, NULL);
        break;
    }
    case MSG_LOGIN_ERR: {
        struct m_error m;
        if (dec_error(&r, &m) == 0)
            say("%s登录失败：%s%s", RED, m.text, RESET);
        g_quit = 1;
        break;
    }
    case MSG_ERROR: {
        struct m_error m;
        if (dec_error(&r, &m) == 0)
            say("%s%s%s", RED, m.text, RESET);
        break;
    }
    case MSG_TABLE_LIST: {
        struct m_table_list m;
        if (dec_table_list(&r, &m) < 0)
            break;
        if (m.n == 0)
            say("还没有桌子，输入 create 开一桌");
        for (int i = 0; i < m.n; i++) {
            const struct m_table_entry *e = &m.t[i];
            if (e->state == TABLE_WAITING)
                say("  第 %u 桌 %s  房间号 %u  等待中 %u/%u  房主 %s", (unsigned)e->id, e->name, e->room,
                    (unsigned)e->seated, (unsigned)e->max_seats, e->owner);
            else
                say("  第 %u 桌 %s  房间号 %u  比赛中 %u 人  第 %u 手", (unsigned)e->id, e->name, e->room,
                    (unsigned)e->seated, e->hand_no);
        }
        break;
    }
    case MSG_TABLE_STATE:
        on_table_state(&r);
        break;
    case MSG_HAND_START: {
        struct m_hand_start m;
        if (dec_hand_start(&r, &m) < 0)
            break;
        g_my_turn = 0;
        g_hole[0] = g_hole[1] = CARD_NONE;
        say("%s──────── 第 %u 手  盲注 %u/%u  庄家 %s ────────%s", BOLD, m.hand_no, m.sb, m.bb,
            who(m.button), RESET);
        break;
    }
    case MSG_HOLE_CARDS: {
        struct m_hole m;
        if (dec_hole(&r, &m) < 0)
            break;
        memcpy(g_hole, m.c, 2);
        say("你的底牌  %s %s", card(m.c[0], b1), card(m.c[1], b2));
        break;
    }
    case MSG_YOUR_TURN:
        on_turn(&r);
        break;
    case MSG_PLAYER_ACTION: {
        struct m_player_action m;
        if (dec_player_action(&r, &m) < 0)
            break;
        if (m.seat == g_seat)
            g_my_turn = 0;
        char amt[32] = "";
        if (m.action == HM_BET || m.action == HM_RAISE || m.action == HM_ALLIN)
            snprintf(amt, sizeof amt, "到 %u", m.street_bet);
        else if (m.amount > 0)
            snprintf(amt, sizeof amt, " %u", m.amount);
        int big = m.action == HM_ALLIN;
        say("  %s %s%s%s%s  %s（剩 %u，底池 %u）%s%s", who(m.seat), big ? RED : "",
            hm_action_name(m.action), amt, big ? RESET : "", DIM, m.stack, m.pot, RESET,
            m.is_auto ? "  [超时或离线，自动]" : "");
        break;
    }
    case MSG_COMMUNITY_CARDS: {
        static const char *const NAME[] = { "", "翻牌", "转牌", "河牌" };
        struct m_board m;
        if (dec_board(&r, &m) < 0)
            break;
        char line[256];
        size_t pos = 0;
        for (int i = 0; i < m.n; i++)
            text_append(line, sizeof line, &pos, " %s", card(m.c[i], b1));
        say("%s%s%s%s", CYAN, NAME[m.street <= 3 ? m.street : 0], RESET, line);
        break;
    }
    case MSG_SHOWDOWN: {
        struct m_showdown m;
        if (dec_showdown(&r, &m) < 0)
            break;
        for (int i = 0; i < m.n; i++)
            say("  %s 亮牌 %s %s  %s", who(m.e[i].seat), card(m.e[i].c[0], b1),
                card(m.e[i].c[1], b2), m.e[i].hand);
        break;
    }
    case MSG_POT_AWARD: {
        struct m_pot m;
        if (dec_pot(&r, &m) < 0)
            break;
        if (m.kind == POT_UNCALLED)
            say("  %s退还 %s 没人跟的 %u%s", DIM, who(m.seat), m.amount, RESET);
        else
            say("%s  %s 赢得%s %u%s", YELLOW, who(m.seat), m.index == 0 ? "底池" : "边池", m.amount, RESET);
        break;
    }
    case MSG_HAND_END: {
        struct m_hand_end m;
        if (dec_hand_end(&r, &m) < 0)
            break;
        g_my_turn = 0;
        if (g_seat < SEATS_MAX && (m.can_show >> g_seat & 1) && m.pause_ms >= 1000)
            say("  %s%u 秒后%s。输入 show 亮出底牌，不理会就是不亮%s", DIM, m.pause_ms / 1000,
                m.over ? "出名次" : "开下一手", RESET);
        break;
    }
    case MSG_SHOW_CARDS: {
        struct m_show_cards m;
        if (dec_show_cards(&r, &m) == 0)
            say("  %s 亮牌 %s %s  %s", who(m.seat), card(m.c[0], b1), card(m.c[1], b2), m.hand);
        break;
    }
    case MSG_CHAT: {
        struct m_chat m;
        if (dec_chat(&r, &m) == 0)
            say("%s%s：%s%s", PURPLE, m.from, m.text, RESET);
        break;
    }
    case MSG_HISTORY_DATA:
        if (f->hdr.length >= 2)
            print_text((const char *)f->payload + 2, f->hdr.length - 2u);
        break;
    case MSG_TABLE_CLOSED: {
        struct m_table_closed m;
        if (dec_table_closed(&r, &m) < 0)
            break;
        say("%s════ %s ════%s", m.reason == CLOSED_NORMAL ? CYAN : RED, m.text, RESET);
        for (int i = 0; i < m.n; i++) {
            char prize[32] = "";
            if (m.e[i].prize)
                snprintf(prize, sizeof prize, "  奖金 %u MOP", m.e[i].prize);
            say("   第 %u 名 %s%s%s%s", (unsigned)m.e[i].place, m.e[i].name, YELLOW, prize, RESET);
        }
        g_in_table = 0;
        g_my_turn = 0;
        g_seat = 0xFF;
        session_udp_to(&S, S.lobby_udp);      /* 心跳换回大厅 */
        say("已回到大厅，输入 list 查看桌子");
        break;
    }
    default:
        break;
    }
}

static void on_ticker(void)
{
    static struct dedup dup;
    uint8_t pkt[PROTO_UDP_MAX + 1];
    struct sockaddr_in from;
    socklen_t flen = sizeof from;
    ssize_t n = recvfrom(g_ticker, pkt, sizeof pkt, 0, (struct sockaddr *)&from, &flen);
    struct msg_hdr h;
    struct rbuf r;
    struct m_ticker m;
    if (n < 0 || (S.drop_pct > 0 && rand() % 100 < S.drop_pct))
        return;
    if (proto_unpack_udp(pkt, (size_t)n, &h, &r) == 0 && h.type == MSG_TICKER &&
        dec_ticker(&r, &m) == 0 && m.server_port == ntohs(S.server.sin_port) &&
        !dedup_seen(&dup, &from, h.seq))
        say("%s【跑马灯】%s%s", PURPLE, m.text, RESET);
}

/* ---- 主循环 ---- */

static int run(void)
{
    while (!g_quit) {
        int rc;
        while ((rc = conn_next(&S.tcp, &F)) != 0) {
            if (rc < 0)
                S.tcp.rx.resync = 1;          /* 牌桌进程被杀时可能只发出半帧，跳到下一帧 */
            else
                on_frame(&F);
        }
        if (g_quit)
            break;
        uint64_t now = now_ms();
        session_ping(&S, now);
        if (S.hb.unreachable && !g_udp_warned) {
            g_udp_warned = 1;
            say("%s服务器 UDP 端口不可达（牌局走 TCP，不受影响）%s", DIM, RESET);
        } else if (!S.hb.unreachable) {
            g_udp_warned = 0;
        }
        prompt();

        fd_set rfds, wfds;
        FD_ZERO(&rfds);
        FD_ZERO(&wfds);
        FD_SET(STDIN_FILENO, &rfds);
        FD_SET(S.tcp.fd, &rfds);
        FD_SET(S.udp, &rfds);
        int maxfd = S.tcp.fd > S.udp ? S.tcp.fd : S.udp;
        if (g_ticker >= 0) {
            FD_SET(g_ticker, &rfds);
            if (g_ticker > maxfd)
                maxfd = g_ticker;
        }
        if (conn_want_write(&S.tcp))
            FD_SET(S.tcp.fd, &wfds);
        struct timeval tv = { .tv_sec = 1, .tv_usec = 0 };
        int n = select(maxfd + 1, &rfds, &wfds, NULL, &tv);
        if (n < 0 && errno != EINTR)
            return 1;
        if (n <= 0)
            continue;
        if (FD_ISSET(S.tcp.fd, &wfds))
            conn_flush(&S.tcp);
        if (FD_ISSET(S.udp, &rfds))
            session_on_udp(&S);
        if (g_ticker >= 0 && FD_ISSET(g_ticker, &rfds))
            on_ticker();
        if (FD_ISSET(S.tcp.fd, &rfds)) {
            int k = conn_fill(&S.tcp);
            if (k == 0 || k == -1) {
                while (conn_next(&S.tcp, &F) == 1)
                    on_frame(&F);
                say("%s服务器断开了连接%s", RED, RESET);
                return 1;
            }
        }
        if (FD_ISSET(STDIN_FILENO, &rfds))
            on_stdin();
    }
    return 0;
}

/* 进主循环之前问一句。一次读一个字节，绝不多读后面的命令。 */
static void ask(const char *question, char *out, size_t cap)
{
    size_t n = 0;
    char ch;
    printf("%s", question);
    fflush(stdout);
    while (read(STDIN_FILENO, &ch, 1) == 1 && ch != '\n')
        if (n + 1 < cap && ch != '\r')
            out[n++] = ch;
    out[n] = '\0';
}

/* 同上，但不回显 */
static void ask_secret(const char *question, char *out, size_t cap)
{
    struct termios old, quiet;
    int tty = tcgetattr(STDIN_FILENO, &old) == 0;
    if (tty) {
        quiet = old;
        quiet.c_lflag &= ~(tcflag_t)ECHO;
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &quiet);
    }
    ask(question, out, cap);
    if (tty) {
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &old);
        putchar('\n');
    }
}

static int pick_server(char *host, size_t cap, uint16_t *port, int list_only)
{
    struct found f[8];
    printf("正在局域网里找服务器（UDP 广播）……\n");
    int n = discover(f, 8, *port, 1200);
    if (n == 0) {
        printf("没找到。可能是网络屏蔽了广播，用 -h 主机名 直接连接。\n");
        return -1;
    }
    for (int i = 0; i < n; i++) {
        char a[32];
        printf("  %d. %s  %s  在线 %u 人，%u 张桌\n", i + 1, f[i].server,
               addr_str(&f[i].addr, a, sizeof a), f[i].players, f[i].tables);
    }
    if (list_only)
        return 0;
    int k = 0;
    if (n > 1) {
        char line[16];
        ask("连哪一台？输入编号：", line, sizeof line);
        k = atoi(line) - 1;
        if (k < 0 || k >= n)
            k = 0;
    }
    inet_ntop(AF_INET, &f[k].addr.sin_addr, host, (socklen_t)cap);
    *port = ntohs(f[k].addr.sin_port);
    return 0;
}

static void usage(const char *prog)
{
    fprintf(stderr,
            "用法：%s [选项]\n"
            "  -h 主机    服务器主机名或 IP；不填则用 UDP 广播自动发现\n"
            "  -p 端口    默认 %d\n"
            "  -n 昵称\n"
            "  -P 密码    第一次登录就是设密码；不填则在终端里问\n"
            "  -l 百分比  人为丢弃收到的 UDP，演示牌局不受影响\n"
            "  -i IP      跑马灯从哪块网卡收（填本机 IP；单机演示填 127.0.0.1）\n"
            "  -D         只列出找到的服务器\n",
            prog, MUST_PORT);
}

int main(int argc, char **argv)
{
    char host[256] = "", err[256];
    const char *ifaddr = "";
    uint16_t port = MUST_PORT;
    int c, drop = 0, list_only = 0;
    opterr = 0;                        /* 参数不对统一打印用法（--help 也走这里） */
    while ((c = getopt(argc, argv, "h:p:n:P:l:i:D")) != -1) {
        switch (c) {
        case 'h': str_copy(host, sizeof host, optarg);     break;
        case 'p': port = (uint16_t)atoi(optarg);           break;
        case 'n': str_copy(g_name, sizeof g_name, optarg); break;
        case 'P': str_copy(g_password, sizeof g_password, optarg); break;
        case 'l': drop = atoi(optarg);                     break;
        case 'i': ifaddr = optarg;                         break;
        case 'D': list_only = 1;                           break;
        default:  usage(argv[0]); return 2;
        }
    }
    g_tty = isatty(STDOUT_FILENO);
    setvbuf(stdout, NULL, _IOLBF, 0);
    srand((unsigned)time(NULL) ^ (unsigned)getpid());
    net_ignore_sigpipe();

    if (!host[0] && pick_server(host, sizeof host, &port, list_only) < 0)
        return 1;
    if (list_only)
        return 0;
    if (!g_name[0])
        ask("昵称：", g_name, sizeof g_name);
    if (!g_password[0] && isatty(STDIN_FILENO))
        ask_secret("密码（没设过直接回车）：", g_password, sizeof g_password);
    if (session_open(&S, host, port, err, sizeof err) < 0) {
        fprintf(stderr, "%s\n", err);
        return 1;
    }
    S.drop_pct = drop;

    struct sockaddr_in grp;
    char ip[INET_ADDRSTRLEN];
    mcast_addr(&grp, 0);
    inet_ntop(AF_INET, &grp.sin_addr, ip, sizeof ip);
    g_ticker = mcast_receiver(ip, ntohs(grp.sin_port), ifaddr);   /* 收不到跑马灯不影响打牌 */

    int rc = run();
    if (rc == 0) {
        session_quit(&S, print_text);
        g_need_prompt = 0;
    }
    session_close(&S);
    if (g_ticker >= 0)
        close(g_ticker);
    return rc;
}
