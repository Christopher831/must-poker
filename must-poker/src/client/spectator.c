/* spectator.c —— 观战客户端
 *
 * 只收 UDP 多播，不建 TCP 连接：加入 239.68.78.N 这个组就能看 [ch8]。
 * 来多少观众，服务器都只发一份；服务器也不知道有谁在看。
 * 每个快照都是完整画面，中途进来、丢包都不要紧，下一包就恢复。
 *
 * 在窗口里打字回车就是发弹幕：快照里带着牌桌的 UDP 端口，
 * 来源 IP 由 recvfrom 给出，sendto 回去即可 [ch3]。 */
#include "common/messages.h"
#include "common/net.h"
#include "common/util.h"
#include "game/cards.h"

#include <arpa/inet.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static int g_tty, g_drop;
static unsigned long g_recv, g_lost, g_stale, g_dropped;
static char g_chat[6][TEXT_CAP + NAME_CAP + 4];     /* 最近几条弹幕 */

static void add_chat(const char *from, const char *text)
{
    memmove(g_chat[0], g_chat[1], sizeof g_chat - sizeof g_chat[0]);
    snprintf(g_chat[5], sizeof g_chat[5], "%s：%s", from, text);
}

static const char *card(uint8_t c, char buf[32])
{
    return g_tty ? card_ansi(c, buf) : card_text(c, buf);
}

static void draw(const struct m_snapshot *s)
{
    static const char *const STREET[] = { "翻牌前", "翻牌", "转牌", "河牌", "摊牌 / 等待下一手" };
    char b[32];

    if (!g_tty) {      /* 输出到文件时每个快照一行，方便测试 */
        printf("第%u手 %s 底池%u 公共牌", s->hand_no, STREET[s->street <= 4 ? s->street : 4], s->pot);
        for (int i = 0; i < s->nboard; i++)
            printf(" %s", card(s->board[i], b));
        printf(" | %s\n", s->last);
        return;
    }

    printf("\033[H\033[2J");
    printf("\033[1;36m%s\033[0m  第 %u 手  盲注 %u/%u  %s\n", s->name, s->hand_no, s->sb, s->bb,
           STREET[s->street <= 4 ? s->street : 4]);
    printf("底池 \033[1;33m%u\033[0m    公共牌 ", s->pot);
    for (int i = 0; i < 5; i++)
        printf(" %s", i < s->nboard ? card(s->board[i], b) : "--");
    printf("\n\n");
    for (int i = 0; i < s->nseats; i++) {
        const struct m_snap_seat *p = &s->seat[i];
        int alive = p->flags & SEAT_ALIVE;
        int pad = 18 - text_width(p->name);    /* %-18s 按字节补空格，碰到汉字会对不齐 */
        printf(" %s%s %s%*s 筹码 %-6u", p->seat == s->to_act ? "\033[1;32m>" : " ",
               p->seat == s->button ? "庄" : "  ", p->name, pad > 0 ? pad : 0, "", p->stack);
        if (!alive)
            printf(" 已出局");
        else if (p->flags & SEAT_ALLIN)
            printf(" 全下 %u", p->street_bet);
        else if (!(p->flags & SEAT_IN_HAND))
            printf(" 已弃牌");
        else if (p->street_bet)
            printf(" 下注 %u", p->street_bet);
        if (card_valid(p->c[0])) {
            printf("   %s", card(p->c[0], b));
            printf(" %s", card(p->c[1], b));
        }
        if (p->flags & SEAT_HB_LOST)
            printf("  \033[31m心跳中断\033[0m");
        else if (!(p->flags & SEAT_CONNECTED))
            printf("  \033[31m已离线\033[0m");
        printf("\033[0m\n");
    }
    printf("\n最近：%s\n\n", s->last);
    for (int i = 0; i < 6; i++)
        if (g_chat[i][0])
            printf("  \033[35m%s\033[0m\n", g_chat[i]);
    printf("\n\033[2m收到 %lu 包，丢失 %lu，重复或过期 %lu", g_recv, g_lost, g_stale);
    if (g_drop)
        printf("，模拟丢弃 %lu", g_dropped);
    printf("。打字回车发弹幕，Ctrl+C 退出。\033[0m\n");
}

static void usage(const char *prog)
{
    fprintf(stderr,
            "用法：%s [选项] 桌号\n"
            "  桌号 0 看全服跑马灯\n"
            "  -i IP    从哪块网卡收（填本机 IP；单机演示填 127.0.0.1）\n"
            "  -n 昵称  弹幕昵称\n"
            "  -l 百分比  模拟丢包\n",
            prog);
}

int main(int argc, char **argv)
{
    const char *ifaddr = "", *nick = "观众";
    int c;
    opterr = 0;                        /* 参数不对统一打印用法（--help 也走这里） */
    while ((c = getopt(argc, argv, "i:n:l:")) != -1) {
        switch (c) {
        case 'i': ifaddr = optarg;         break;
        case 'n': nick = optarg;           break;
        case 'l': g_drop = atoi(optarg);   break;
        default:  usage(argv[0]); return 2;
        }
    }
    if (optind >= argc) {
        usage(argv[0]);
        return 2;
    }
    unsigned table = (unsigned)atoi(argv[optind]);
    if (table > TABLES_MAX) {
        usage(argv[0]);
        return 2;
    }
    g_tty = isatty(STDOUT_FILENO);
    setvbuf(stdout, NULL, g_tty ? _IOFBF : _IOLBF, 1 << 14);
    srand((unsigned)time(NULL) ^ (unsigned)getpid());

    struct sockaddr_in grp;
    mcast_addr(&grp, table);
    char ip[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &grp.sin_addr, ip, sizeof ip);
    int fd = mcast_receiver(ip, ntohs(grp.sin_port), ifaddr);
    if (fd < 0) {
        fprintf(stderr, "加入多播组 %s:%u 失败：%s\n", ip, (unsigned)ntohs(grp.sin_port),
                strerror(errno));
        return 1;
    }
    printf("已加入多播组 %s:%u，等待画面……\n", ip, (unsigned)ntohs(grp.sin_port));
    fflush(stdout);

    struct m_snapshot snap;
    memset(&snap, 0, sizeof snap);
    uint32_t epoch = 0, last_seq = 0;
    struct sockaddr_in table_udp;
    int have_addr = 0, have_snap = 0, stdin_open = 1;
    struct sockaddr_in src;            /* 锁定的直播来源 */
    uint16_t src_port = 0;
    uint64_t src_at = 0;
    memset(&src, 0, sizeof src);
    static struct dedup dup;

    for (;;) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(fd, &rfds);
        if (stdin_open)
            FD_SET(STDIN_FILENO, &rfds);
        if (select((fd > STDIN_FILENO ? fd : STDIN_FILENO) + 1, &rfds, NULL, NULL, NULL) < 0) {
            if (errno == EINTR)
                continue;
            break;
        }

        if (stdin_open && FD_ISSET(STDIN_FILENO, &rfds)) {
            char line[TEXT_CAP];
            ssize_t n = read(STDIN_FILENO, line, sizeof line - 1);
            if (n <= 0) {
                stdin_open = 0;
            } else {
                line[n] = '\0';
                line[strcspn(line, "\r\n")] = '\0';
                if (line[0] && have_addr) {
                    struct m_danmaku d;
                    str_copy(d.from, sizeof d.from, nick);
                    str_copy(d.text, sizeof d.text, line);
                    uint8_t body[512], pkt[600];
                    struct wbuf w;
                    wb_init(&w, body, sizeof body);
                    enc_danmaku(&w, &d);
                    size_t len = proto_pack(pkt, sizeof pkt, MSG_DANMAKU, 1, w.buf, w.len);
                    ssize_t rc = sendto(fd, pkt, len, 0, (struct sockaddr *)&table_udp,
                                        sizeof table_udp);
                    (void)rc;
                }
            }
        }

        if (!FD_ISSET(fd, &rfds))
            continue;
        uint8_t pkt[PROTO_UDP_MAX + 1];
        struct sockaddr_in from;
        socklen_t flen = sizeof from;
        ssize_t n = recvfrom(fd, pkt, sizeof pkt, 0, (struct sockaddr *)&from, &flen);
        struct msg_hdr h;
        struct rbuf r;
        if (n < 0 || proto_unpack_udp(pkt, (size_t)n, &h, &r) < 0)
            continue;
        if (g_drop > 0 && rand() % 100 < g_drop) {
            g_dropped++;
            continue;
        }

        if (h.type == MSG_TICKER && table == 0) {
            struct m_ticker m;
            if (dec_ticker(&r, &m) == 0 && !dedup_seen(&dup, &from, h.seq)) {
                time_t t = time(NULL);
                struct tm tm;
                localtime_r(&t, &tm);
                printf("%02d:%02d:%02d  %s\n", tm.tm_hour, tm.tm_min, tm.tm_sec, m.text);
                fflush(stdout);
            }
        } else if (h.type == MSG_DANMAKU) {
            struct m_danmaku m;
            if (dec_danmaku(&r, &m) == 0 && addr_same_ip(&src, &from) && src.sin_port == from.sin_port &&
                !dedup_seen(&dup, &from, h.seq)) {
                /* 弹幕和快照共用一串序号，收到弹幕也要推进，否则会误算成丢了一包 */
                if (have_snap && (int32_t)(h.seq - last_seq) > 0) {
                    g_lost += h.seq - last_seq - 1;
                    last_seq = h.seq;
                }
                add_chat(m.from, m.text);
                if (g_tty && have_snap) {
                    draw(&snap);
                    fflush(stdout);
                } else {
                    printf("弹幕 %s：%s\n", m.from, m.text);
                }
            }
        } else if (h.type == MSG_SNAPSHOT) {
            struct m_snapshot s;
            if (dec_snapshot(&r, &s) < 0 || s.table_id != table)
                continue;               /* 有的系统会把别的组的包也送过来，看桌号再收 */
            /* 同一个网里可能有两台服务器在播同一个桌号：锁定第一个，它停播 5 秒再换 */
            if (src_at && now_ms() - src_at < 5000 &&
                (!addr_same_ip(&src, &from) || src_port != s.server_port))
                continue;
            src = from;
            src_port = s.server_port;
            src_at = now_ms();
            if (s.epoch != epoch) {     /* 新的一场，序号从头计 */
                epoch = s.epoch;
                last_seq = h.seq - 1;
            }
            if ((int32_t)(h.seq - last_seq) <= 0) {
                g_stale++;              /* 重复送达，或比已显示的还旧：UDP 两样都不保证，丢掉 */
                continue;
            }
            g_lost += h.seq - last_seq - 1;
            last_seq = h.seq;
            g_recv++;
            snap = s;
            have_snap = 1;
            table_udp = from;
            table_udp.sin_port = htons(s.udp_port);
            have_addr = 1;
            draw(&snap);
            fflush(stdout);
        }
    }
    return 0;
}
