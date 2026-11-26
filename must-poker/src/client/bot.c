/* bot.c —— 机器人
 *
 * 它就是一个普通客户端，走同一套协议，服务器不给任何特权，
 * 所以拿它做集成测试等于真人在打。两种性格：
 *   tcp  “TCP 老实人”：有牌才跟，从不诈唬
 *   udp  “UDP 莽夫”  ：发了就不管，随手加注 */
#include "client/session.h"
#include "common/net.h"
#include "common/util.h"
#include "game/cards.h"
#include "game/eval.h"
#include "game/holdem.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <time.h>
#include <unistd.h>

static struct session S;
static struct frame   F;
static uint8_t        g_buf[512];

static const char *g_name = "bot", *g_password = "";
static int g_udp_style;
static int g_create;             /* >0：开一桌，坐满这么多人就开始 */
static int g_join;               /* >0：只加入这一桌；桌上只剩机器人、或等太久没开打就走 */
static uint64_t g_wait_until;
#define WAIT_MS 600000
static int g_rounds = 1, g_delay_ms = 600, g_verbose;

static uint8_t  g_seat = 0xFF;
static card_t   g_hole[2] = { CARD_NONE, CARD_NONE };
static struct m_board g_board;
static struct m_turn  g_turn;
static uint64_t g_act_at;        /* 到这个时刻就出手；0 = 没轮到我 */
static uint64_t g_list_at;       /* 到这个时刻就再问一次桌子列表 */
static uint64_t g_show_at;       /* 到这个时刻就亮牌；0 = 不亮 */
static int      g_won;           /* 这一手赢了底池 */
static int      g_in_table, g_started, g_server_gone;
static uint32_t g_chips;

static struct wbuf new_wbuf(void)
{
    struct wbuf w;
    wb_init(&w, g_buf, sizeof g_buf);
    return w;
}

/* 牌力 0..100，只是个粗略估计 */
static int strength(void)
{
    if (!card_valid(g_hole[0]) || !card_valid(g_hole[1]))
        return 0;
    if (g_board.n < 3) {
        int a = card_rank(g_hole[0]), b = card_rank(g_hole[1]);
        int hi = a > b ? a : b, lo = a > b ? b : a;
        int s = hi * 3 + lo * 2;
        if (hi == lo) s += 30;
        if (card_suit(g_hole[0]) == card_suit(g_hole[1])) s += 6;
        if (hi - lo == 1) s += 5;
        return s > 100 ? 100 : s;
    }
    static const int BASE[9] = { 15, 45, 65, 78, 85, 90, 95, 99, 100 };
    card_t c[7] = { g_hole[0], g_hole[1] };
    memcpy(c + 2, g_board.c, g_board.n);
    int cat = eval_category(eval_best(c, 2 + g_board.n));
    int s = BASE[cat];
    if (g_board.n == 5 && eval_category(eval_best(g_board.c, 5)) == cat)
        s -= 25;                 /* 牌型全靠公共牌，大家都有 */
    return s;
}

static void decide(struct m_action *out)
{
    const struct m_turn *t = &g_turn;
    int can_check = t->flags & TURN_CAN_CHECK, can_raise = t->flags & TURN_CAN_RAISE;
    uint8_t raise = t->flags & TURN_IS_BET ? HM_BET : HM_RAISE;
    int r = rand() % 100, s = strength();

    out->amount = 0;
    if (g_udp_style) {
        if (can_raise && r < 4) {
            out->action = HM_ALLIN;
        } else if (can_raise && r < 30) {
            out->action = raise;
            out->amount = t->min_to + (uint32_t)(rand() % 3) * (t->min_to / 2);
        } else if (can_check) {
            out->action = HM_CHECK;
        } else {
            out->action = r < 88 ? HM_CALL : HM_FOLD;
        }
    } else {
        if (can_raise && s >= 75) {
            out->action = raise;
            out->amount = t->min_to + t->pot / 2;
        } else if (can_check) {
            out->action = HM_CHECK;
        } else {
            uint32_t stack = t->max_to;
            out->action = (s >= 60 || (s >= 40 && t->to_call <= stack / 5)) ? HM_CALL : HM_FOLD;
        }
    }
    if (out->amount > t->max_to)
        out->amount = t->max_to;
}

static void ask_tables(void)
{
    session_send(&S, MSG_LIST_TABLES, NULL);
    g_list_at = now_ms() + 300;
}

static void enter_lobby(void)
{
    g_in_table = g_started = 0;
    g_seat = 0xFF;
    g_act_at = g_show_at = 0;
    if (g_create > 0) {
        struct m_create m = { .max_seats = (uint8_t)g_create };
        struct wbuf w = new_wbuf();
        enc_create(&w, &m);
        session_send(&S, MSG_CREATE_TABLE, &w);
    } else if (g_join > 0) {
        struct m_join j = { .table_id = (uint8_t)g_join };
        struct wbuf w = new_wbuf();
        enc_join(&w, &j);
        session_send(&S, MSG_JOIN_TABLE, &w);
        g_wait_until = now_ms() + WAIT_MS;
    } else {
        ask_tables();
    }
}

static void print_text(const char *text, size_t n)
{
    if (g_verbose)
        fwrite(text, 1, n, stdout);
}

/* 返回 0 = 全部打完，可以退出了 */
static int on_frame(const struct frame *f)
{
    struct rbuf r;
    rb_init(&r, f->payload, f->hdr.length);

    switch (f->hdr.type) {
    case MSG_HELLO: {
        struct m_hello m;
        if (dec_hello(&r, &m) == 0 && strcmp(m.banner, MUST_BANNER) == 0)
            session_login(&S, g_name, KIND_BOT, g_password);
        break;
    }
    case MSG_LOGIN_OK: {
        struct m_login_ok m;
        if (dec_login_ok(&r, &m) == 0) {
            g_chips = m.chips;
            session_logged_in(&S, &m);
            enter_lobby();
        }
        break;
    }
    case MSG_LOGIN_ERR: {
        struct m_error m;
        if (dec_error(&r, &m) == 0)
            fprintf(stderr, "%s 登录失败：%s\n", g_name, m.text);
        return 0;
    }
    case MSG_TABLE_LIST: {
        struct m_table_list m;
        if (dec_table_list(&r, &m) < 0 || g_in_table)
            break;
        for (int i = 0; i < m.n; i++)
            if (m.t[i].state == TABLE_WAITING && m.t[i].seated < m.t[i].max_seats) {
                struct m_join j = { .table_id = m.t[i].id };
                struct wbuf w = new_wbuf();
                enc_join(&w, &j);
                session_send(&S, MSG_JOIN_TABLE, &w);
                break;
            }
        break;
    }
    case MSG_TABLE_STATE: {
        struct m_table_state m;
        if (dec_table_state(&r, &m) < 0)
            break;
        g_in_table = 1;
        int humans = 0;
        for (int i = 0; i < m.nseats; i++) {
            if (m.seat[i].player_id == S.player_id)
                g_seat = m.seat[i].seat;
            humans += !(m.seat[i].flags & SEAT_BOT);
        }
        if (m.state == TABLE_WAITING && g_join > 0 && humans == 0)
            return 0;            /* 人都走了，别占着桌子 */
        if (m.state == TABLE_PLAYING) {
            g_wait_until = 0;
            session_udp_to(&S, m.udp_port);
        }
        if (m.state == TABLE_WAITING && g_create > 0 && m.nseats >= g_create && !g_started) {
            g_started = 1;
            session_send(&S, MSG_START, NULL);
        }
        break;
    }
    case MSG_HAND_START:
        g_hole[0] = g_hole[1] = CARD_NONE;
        memset(&g_board, 0, sizeof g_board);
        g_act_at = g_show_at = 0;
        g_won = 0;
        break;
    case MSG_HOLE_CARDS: {
        struct m_hole m;
        if (dec_hole(&r, &m) == 0)
            memcpy(g_hole, m.c, 2);
        break;
    }
    case MSG_COMMUNITY_CARDS:
        dec_board(&r, &g_board);
        break;
    case MSG_YOUR_TURN:
        g_act_at = 0;
        if (dec_turn(&r, &g_turn) == 0 && g_turn.seat == g_seat)
            g_act_at = now_ms() + (uint64_t)(g_delay_ms * (60 + rand() % 81) / 100) + 1;   /* 快慢不一，更像人 */
        break;
    case MSG_POT_AWARD: {
        struct m_pot m;
        if (dec_pot(&r, &m) == 0 && m.kind == POT_WIN && m.seat == g_seat)
            g_won = 1;
        break;
    }
    case MSG_HAND_END: {             /* 老实人从来不亮；莽夫赢了爱炫耀，尤其是把人吓跑的时候 */
        struct m_hand_end m;
        if (dec_hand_end(&r, &m) == 0 && g_udp_style && g_seat < SEATS_MAX &&
            (m.can_show >> g_seat & 1) && rand() % 100 < (g_won ? 35 : 6))
            g_show_at = now_ms() + 900 + (uint64_t)(rand() % 900);
        break;
    }
    case MSG_ERROR: {
        struct m_error m;
        if (dec_error(&r, &m) < 0)
            break;
        if (g_verbose || m.code == ERR_ACTION || m.code == ERR_PROTO)
            fprintf(stderr, "%s 收到错误 %u：%s\n", g_name, (unsigned)m.code, m.text);
        if (m.code == ERR_SHUTDOWN) {
            g_server_gone = 1;
            return 0;
        }
        if (g_join > 0 && !g_in_table)
            return 0;            /* 那张桌坐满了或已经开打 */
        break;
    }
    case MSG_TABLE_CLOSED: {
        struct m_table_closed m;
        if (dec_table_closed(&r, &m) < 0)
            break;
        session_udp_to(&S, S.lobby_udp);
        if (g_verbose) {
            printf("%s：第 %u 桌结束（%s）", g_name, (unsigned)m.table_id, m.text);
            for (int i = 0; i < m.n; i++)
                printf("  %u.%s +%u", (unsigned)m.e[i].place, m.e[i].name, m.e[i].prize);
            printf("\n");
        }
        if (--g_rounds <= 0 || g_join > 0)
            return 0;
        enter_lobby();
        break;
    }
    default:
        break;
    }
    return 1;
}

static int run(void)
{
    for (;;) {
        /* 先把缓冲里已有的帧处理完，再去 select：缓冲里的数据 select 看不见 */
        int rc;
        while ((rc = conn_next(&S.tcp, &F)) != 0) {
            if (rc < 0) {
                S.tcp.rx.resync = 1;       /* 牌桌被杀时可能只收到半帧 */
                continue;
            }
            if (!on_frame(&F))
                return 0;
        }
        if (S.tcp.broken)
            return 1;

        uint64_t now = now_ms();
        session_ping(&S, now);
        if (g_act_at && now >= g_act_at) {
            struct m_action m;
            decide(&m);
            g_act_at = 0;
            struct wbuf w = new_wbuf();
            enc_action(&w, &m);
            session_send(&S, MSG_ACTION, &w);
        }
        if (g_show_at && now >= g_show_at) {
            struct m_show m = { .show = 1 };
            g_show_at = 0;
            struct wbuf w = new_wbuf();
            enc_show(&w, &m);
            session_send(&S, MSG_SHOW, &w);
        }
        if (g_wait_until && now >= g_wait_until)
            return 0;
        if (g_list_at && now >= g_list_at) {
            g_list_at = 0;
            if (!g_in_table)
                ask_tables();
        }

        uint64_t next = now + 1000;
        if (g_act_at && g_act_at < next)   next = g_act_at;
        if (g_list_at && g_list_at < next) next = g_list_at;
        if (g_show_at && g_show_at < next) next = g_show_at;
        struct timeval tv = { .tv_sec = (time_t)((next - now) / 1000),
                              .tv_usec = (int)((next - now) % 1000 * 1000) };
        fd_set rfds, wfds;
        FD_ZERO(&rfds);
        FD_ZERO(&wfds);
        FD_SET(S.tcp.fd, &rfds);
        FD_SET(S.udp, &rfds);
        if (conn_want_write(&S.tcp))
            FD_SET(S.tcp.fd, &wfds);
        int maxfd = S.tcp.fd > S.udp ? S.tcp.fd : S.udp;
        int n = select(maxfd + 1, &rfds, &wfds, NULL, &tv);
        if (n < 0 && errno != EINTR)
            return 1;
        if (n <= 0)
            continue;
        if (FD_ISSET(S.tcp.fd, &wfds))
            conn_flush(&S.tcp);
        if (FD_ISSET(S.udp, &rfds))
            session_on_udp(&S);
        if (FD_ISSET(S.tcp.fd, &rfds)) {
            int k = conn_fill(&S.tcp);
            if (k == 0 || k == -1) {
                fprintf(stderr, "%s：服务器断开了连接\n", g_name);
                return 1;
            }
        }
    }
}

static void usage(const char *prog)
{
    fprintf(stderr,
            "用法：%s [选项]\n"
            "  -h 主机   默认 127.0.0.1        -p 端口   默认 %d\n"
            "  -n 名字                         -s tcp|udp  性格，默认 tcp\n"
            "  -c 人数   开一桌，坐满就开始；不填则加入第一张等人的桌\n"
            "  -j 桌号   只加入这一桌，打完就退出\n"
            "  -P 密码\n"
            "  -r 场数   打几场后退出，默认 1  -d 毫秒   出手前等多久，默认 600\n"
            "  -v        打印结果\n",
            prog, MUST_PORT);
}

int main(int argc, char **argv)
{
    const char *host = "127.0.0.1";
    uint16_t port = MUST_PORT;
    int c;
    opterr = 0;                        /* 参数不对统一打印用法（--help 也走这里） */
    while ((c = getopt(argc, argv, "h:p:n:s:c:j:P:r:d:v")) != -1) {
        switch (c) {
        case 'h': host = optarg;                          break;
        case 'p': port = (uint16_t)atoi(optarg);          break;
        case 'n': g_name = optarg;                        break;
        case 's': g_udp_style = strcmp(optarg, "udp") == 0; break;
        case 'c': g_create = atoi(optarg);                break;
        case 'j': g_join = atoi(optarg);                  break;
        case 'P': g_password = optarg;                    break;
        case 'r': g_rounds = atoi(optarg);                break;
        case 'd': g_delay_ms = atoi(optarg);              break;
        case 'v': g_verbose = 1;                          break;
        default:  usage(argv[0]); return 2;
        }
    }
    srand((unsigned)time(NULL) ^ ((unsigned)getpid() << 8));
    net_ignore_sigpipe();
    setvbuf(stdout, NULL, _IOLBF, 0);

    char err[256];
    if (session_open(&S, host, port, err, sizeof err) < 0) {
        fprintf(stderr, "%s：%s\n", g_name, err);
        return 1;
    }
    int rc = run();
    if (rc == 0 && !g_server_gone && session_quit(&S, print_text) < 0) {
        fprintf(stderr, "%s：退出时没有读到 EOF\n", g_name);
        rc = 1;
    }
    session_close(&S);
    return rc;
}
