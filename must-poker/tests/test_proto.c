/* 白盒测试：字节序、序列化、切帧（半包 / 粘包 / 垃圾数据）、房间号 */
#include "common/framer.h"
#include "common/messages.h"
#include "common/net.h"
#include "common/util.h"
#include "server/room.h"
#include "t.h"

#include <string.h>

static void header_bytes_on_wire(void)
{
    /* 逐字节核对线上的样子，等于手工做一遍 hexdump */
    uint8_t out[64];
    size_t n = proto_pack(out, sizeof out, MSG_CHAT, 0x01020304, "hi", 2);
    static const uint8_t want[] = {
        0x4D, 0x55, 0x53, 0x54,        /* M U S T */
        0x02,                          /* version */
        MSG_CHAT,
        0x00, 0x02,                    /* length，大端 */
        0x01, 0x02, 0x03, 0x04,        /* seq，大端 */
        'h', 'i'
    };
    CHECK_EQ(n, sizeof want);
    CHECK(memcmp(out, want, sizeof want) == 0);
    CHECK(memcmp(out, "MUST", 4) == 0);
}

static void header_rejects(void)
{
    uint8_t b[64];
    struct msg_hdr h;
    proto_pack(b, sizeof b, MSG_CHAT, 1, "", 0);
    CHECK_EQ(proto_unpack_hdr(b, &h), PROTO_OK);
    b[0] = 'X';
    CHECK_EQ(proto_unpack_hdr(b, &h), PROTO_EMAGIC);
    b[0] = 'M'; b[4] = 9;
    CHECK_EQ(proto_unpack_hdr(b, &h), PROTO_EVERSION);
    b[4] = PROTO_VERSION; b[6] = 0xFF; b[7] = 0xFF;
    CHECK_EQ(proto_unpack_hdr(b, &h), PROTO_ELENGTH);
    CHECK_EQ(proto_pack(b, 8, MSG_CHAT, 1, "", 0), 0);       /* 放不下 */
}

static struct framer F;
static struct frame  FR;

static void frames_byte_by_byte(void)
{
    /* 三帧连在一起，每次只喂 1 个字节（最极端的半包） */
    uint8_t s[256];
    size_t n = 0;
    n += proto_pack(s + n, sizeof s - n, MSG_CHAT, 1, "abc", 3);
    n += proto_pack(s + n, sizeof s - n, MSG_LIST_TABLES, 2, NULL, 0);
    n += proto_pack(s + n, sizeof s - n, MSG_CHAT, 3, "defgh", 5);
    framer_reset(&F);
    int got = 0;
    for (size_t i = 0; i < n; i++) {
        CHECK_EQ(framer_push(&F, s + i, 1), 1);
        int rc;
        while ((rc = framer_next(&F, &FR)) == 1) {
            got++;
            CHECK_EQ(FR.hdr.seq, got);
            if (got == 1) CHECK(FR.hdr.length == 3 && memcmp(FR.payload, "abc", 3) == 0);
            if (got == 2) CHECK_EQ(FR.hdr.length, 0);
            if (got == 3) CHECK(FR.hdr.length == 5 && memcmp(FR.payload, "defgh", 5) == 0);
        }
        CHECK_EQ(rc, 0);
    }
    CHECK_EQ(got, 3);
    CHECK_EQ(F.len, 0);
}

static void frames_stuck_together(void)
{
    /* 一次 recv 拿到很多帧（粘包），外加半帧 */
    uint8_t s[4096];
    size_t n = 0;
    for (uint32_t i = 1; i <= 100; i++)
        n += proto_pack(s + n, sizeof s - n, MSG_CHAT, i, "0123456789", 10);
    framer_reset(&F);
    CHECK_EQ(framer_push(&F, s, n - 7), n - 7);       /* 最后一帧差 7 字节 */
    int got = 0;
    while (framer_next(&F, &FR) == 1)
        got++;
    CHECK_EQ(got, 99);
    framer_push(&F, s + n - 7, 7);
    CHECK_EQ(framer_next(&F, &FR), 1);
    CHECK_EQ(FR.hdr.seq, 100);
}

static void biggest_frame_fits(void)
{
    static uint8_t body[PROTO_MAX_PAYLOAD], s[PROTO_HDR_LEN + PROTO_MAX_PAYLOAD];
    memset(body, 0x5A, sizeof body);
    size_t n = proto_pack(s, sizeof s, MSG_HISTORY_DATA, 1, body, sizeof body);
    CHECK_EQ(n, sizeof s);
    framer_reset(&F);
    CHECK_EQ(framer_push(&F, s, n), n);
    CHECK_EQ(framer_next(&F, &FR), 1);
    CHECK(memcmp(FR.payload, body, sizeof body) == 0);
}

static void garbage_is_rejected(void)
{
    framer_reset(&F);
    framer_push(&F, "GET / HTTP/1.1\r\n", 16);
    CHECK(framer_next(&F, &FR) < 0);
}

static void resync_after_crash(void)
{
    /* 牌桌被 kill -9 时读走了前半帧：大厅从半截开始读，应能跳到下一帧 */
    uint8_t s[256];
    size_t a = proto_pack(s, sizeof s, MSG_CHAT, 1, "xxxxMUyyyy", 10);
    size_t b = proto_pack(s + a, sizeof s - a, MSG_LIST_TABLES, 2, NULL, 0);
    for (size_t cut = 1; cut <= a; cut++) {
        framer_reset(&F);
        F.resync = 1;
        framer_push(&F, s + cut, a + b - cut);
        CHECK_EQ(framer_next(&F, &FR), 1);
        CHECK_EQ(FR.hdr.type, MSG_LIST_TABLES);
        CHECK_EQ(FR.hdr.seq, 2);
        CHECK_EQ(F.resync, 0);         /* 对齐之后恢复严格模式 */
    }
}

static void fuzz_framer(void)
{
    /* 随机垃圾 + 随机切分，只要求不越界、不死循环 */
    unsigned x = 12345;
    for (int round = 0; round < 2000; round++) {
        framer_reset(&F);
        F.resync = round & 1;
        for (int k = 0; k < 50; k++) {
            uint8_t b[97];
            for (size_t i = 0; i < sizeof b; i++) {
                x = x * 1103515245u + 12345u;
                b[i] = (x >> 16) % 5 == 0 ? (uint8_t)"MUST"[(x >> 20) & 3] : (uint8_t)(x >> 16);
            }
            framer_push(&F, b, 1 + (x >> 8) % sizeof b);
            int guard = 0, rc;
            while ((rc = framer_next(&F, &FR)) == 1 && ++guard < 1000)
                ;
            if (rc < 0)
                break;
        }
    }
    CHECK(1);
}

static void strings_are_safe(void)
{
    uint8_t buf[300];
    struct wbuf w;
    struct rbuf r;
    char out[NAME_CAP];

    wb_init(&w, buf, sizeof buf);
    put_str(&w, "小明\033[2J\x07hi");   /* 试图夹带清屏序列 */
    rb_init(&r, buf, w.len);
    get_str(&r, out, sizeof out);
    CHECK(strcmp(out, "小明 [2J hi") == 0);

    wb_init(&w, buf, sizeof buf);       /* 超长：整包算坏，不悄悄截断 */
    put_str(&w, "0123456789012345678901234567890123456789");
    rb_init(&r, buf, w.len);
    get_str(&r, out, sizeof out);
    CHECK(r.err);

    uint8_t lie[] = { 200, 'a' };       /* 声称 200 字节，实际只有 1 字节 */
    rb_init(&r, lie, sizeof lie);
    get_str(&r, out, sizeof out);
    CHECK(r.err && out[0] == '\0');

    char small[6];
    str_copy(small, sizeof small, "澳科大");   /* 每字 3 字节，只放得下 1 个 */
    CHECK(strcmp(small, "澳") == 0);
}

static void roundtrip(void)
{
    uint8_t buf[PROTO_MAX_PAYLOAD];
    struct wbuf w;
    struct rbuf r;

    struct m_turn t = { .seat = 3, .flags = TURN_CAN_RAISE, .timeout_s = 20,
                        .to_call = 100, .min_to = 200, .max_to = 0xFFFFFFFE, .pot = 7 }, t2;
    wb_init(&w, buf, sizeof buf);
    enc_turn(&w, &t);
    rb_init(&r, buf, w.len);
    CHECK_EQ(dec_turn(&r, &t2), 0);
    CHECK(t2.seat == 3 && t2.timeout_s == 20 && t2.max_to == 0xFFFFFFFE && t2.pot == 7);
    rb_init(&r, buf, w.len - 1);        /* 少一个字节 */
    CHECK_EQ(dec_turn(&r, &t2), -1);
    rb_init(&r, buf, w.len + 1);        /* 多一个字节 */
    CHECK_EQ(dec_turn(&r, &t2), -1);

    static struct m_snapshot s, s2;     /* 六人满员 + 最长文字，也必须塞进一个 UDP 包 */
    memset(&s, 0, sizeof s);
    s.nseats = SEATS_MAX;
    s.nboard = 5;
    for (int i = 0; i < SEATS_MAX; i++) {
        s.seat[i].seat = (uint8_t)i;
        memset(s.seat[i].name, 'n', NAME_CAP - 1);
        s.seat[i].c[0] = s.seat[i].c[1] = 0xFF;
    }
    memset(s.name, 't', NAME_CAP - 1);
    memset(s.last, 'x', TEXT_CAP - 1);
    s.room = 100001;
    s.shown = 1;
    wb_init(&w, buf, sizeof buf);
    enc_snapshot(&w, &s);
    CHECK(!w.err && PROTO_HDR_LEN + w.len <= PROTO_UDP_MAX);
    rb_init(&r, buf, w.len);
    CHECK_EQ(dec_snapshot(&r, &s2), 0);
    CHECK(s2.nseats == SEATS_MAX && strcmp(s2.last, s.last) == 0);
    CHECK(s2.room == 100001 && s2.shown == 1);

    struct m_hand_end h = { .hand_no = 7, .pause_ms = 123456, .can_show = 0x2A, .over = 1 }, h2;
    wb_init(&w, buf, sizeof buf);
    enc_hand_end(&w, &h);
    rb_init(&r, buf, w.len);
    CHECK_EQ(dec_hand_end(&r, &h2), 0);
    CHECK(h2.hand_no == 7 && h2.pause_ms == 123456 && h2.can_show == 0x2A && h2.over == 1);
    rb_init(&r, buf, w.len - 1);
    CHECK_EQ(dec_hand_end(&r, &h2), -1);

    struct m_show_cards sc = { .seat = 5, .c = { 51, 0 }, .hand = "两对" }, sc2;
    wb_init(&w, buf, sizeof buf);
    enc_show_cards(&w, &sc);
    rb_init(&r, buf, w.len);
    CHECK_EQ(dec_show_cards(&r, &sc2), 0);
    CHECK(sc2.seat == 5 && sc2.c[0] == 51 && sc2.c[1] == 0 && strcmp(sc2.hand, "两对") == 0);

    struct m_join_room j = { .room = 482913 }, j2;
    wb_init(&w, buf, sizeof buf);
    enc_join_room(&w, &j);
    static const uint8_t room_wire[] = { 0x00, 0x07, 0x5E, 0x61 };      /* 482913 = 0x00075E61，大端 */
    CHECK(w.len == 4 && memcmp(buf, room_wire, 4) == 0);
    rb_init(&r, buf, w.len);
    CHECK_EQ(dec_join_room(&r, &j2), 0);
    CHECK_EQ(j2.room, 482913);
    rb_init(&r, buf, 3);
    CHECK_EQ(dec_join_room(&r, &j2), -1);

    static struct m_table_state ts, ts2;
    memset(&ts, 0, sizeof ts);
    ts.nseats = SEATS_MAX;
    ts.room = 999999;
    for (int i = 0; i < SEATS_MAX; i++) {
        ts.seat[i].seat = (uint8_t)i;
        memset(ts.seat[i].name, 'n', NAME_CAP - 1);
    }
    wb_init(&w, buf, sizeof buf);
    enc_table_state(&w, &ts);
    rb_init(&r, buf, w.len);
    CHECK_EQ(dec_table_state(&r, &ts2), 0);
    CHECK_EQ(ts2.room, 999999);
    CHECK(strcmp(ts2.seat[5].name, ts.seat[5].name) == 0);

    static struct m_table_list l, l2;
    memset(&l, 0, sizeof l);
    l.n = TABLES_MAX;
    for (int i = 0; i < TABLES_MAX; i++) {
        l.t[i].id = (uint8_t)(i + 1);
        l.t[i].room = ROOM_MIN + (uint32_t)i;
        memset(l.t[i].name, 'a', NAME_CAP - 1);
        memset(l.t[i].owner, 'b', NAME_CAP - 1);
    }
    wb_init(&w, buf, sizeof buf);
    enc_table_list(&w, &l);
    CHECK(!w.err);
    rb_init(&r, buf, w.len);
    CHECK_EQ(dec_table_list(&r, &l2), 0);
    CHECK_EQ(l2.t[TABLES_MAX - 1].id, TABLES_MAX);
    CHECK_EQ(l2.t[TABLES_MAX - 1].room, ROOM_MIN + TABLES_MAX - 1);
    buf[0] = 255;                       /* 声称有 255 张桌 */
    rb_init(&r, buf, w.len);
    CHECK_EQ(dec_table_list(&r, &l2), -1);
}

static void udp_packet_checks(void)
{
    uint8_t b[PROTO_UDP_MAX + 8];
    struct msg_hdr h;
    struct rbuf body;
    size_t n = proto_pack(b, sizeof b, MSG_PING, 5, "0123456789ab", 12);
    CHECK_EQ(proto_unpack_udp(b, n, &h, &body), 0);
    CHECK_EQ(proto_unpack_udp(b, n - 1, &h, &body), -1);     /* 长度对不上 */
    CHECK_EQ(proto_unpack_udp(b, 5, &h, &body), -1);
    n = proto_pack(b, sizeof b, MSG_ACTION, 5, "x", 1);
    CHECK_EQ(proto_unpack_udp(b, n, &h, &body), -1);         /* 底线：下注消息不允许走 UDP */
}

static void udp_dedup(void)
{
    static struct dedup d;
    struct sockaddr_in a, b;
    addr_make(&a, "192.168.1.5", 1000);
    addr_make(&b, "192.168.1.6", 1000);
    CHECK_EQ(dedup_seen(&d, &a, 7), 0);
    CHECK_EQ(dedup_seen(&d, &a, 7), 1);      /* 同一来源、同一序号：重复 */
    CHECK_EQ(dedup_seen(&d, &b, 7), 0);      /* 另一台服务器碰巧同号：不是重复 */
    CHECK_EQ(dedup_seen(&d, &a, 8), 0);
    for (uint32_t i = 100; i < 120; i++)
        CHECK_EQ(dedup_seen(&d, &a, i), 0);
    CHECK_EQ(dedup_seen(&d, &a, 119), 1);
}

static uint32_t g_busy;
static int busy(uint32_t room) { return room == g_busy; }

static void room_numbers(void)
{
    static struct room_pool p;
    struct rng r, peek;
    rng_init_seed(&r, 6878);

    static uint32_t got[2000];          /* 都是六位数；任意相邻 256 个里没有重复 */
    g_busy = 0;
    for (int i = 0; i < 2000; i++) {
        got[i] = room_pick(&p, &r, busy);
        CHECK(got[i] >= 100000 && got[i] <= 999999);
        for (int j = i > ROOM_RECENT ? i - ROOM_RECENT : 0; j < i; j++)
            CHECK(got[i] != got[j]);
    }
    /* 随机数恰好撞上正在用的号、刚用过的号：必须换一个 */
    peek = r;
    g_busy = ROOM_MIN + rng_below(&peek, ROOM_MAX - ROOM_MIN + 1);
    CHECK(room_pick(&p, &r, busy) != g_busy);
    peek = r;
    uint32_t hit = ROOM_MIN + rng_below(&peek, ROOM_MAX - ROOM_MIN + 1);
    g_busy = 0;
    p.recent[17] = hit;
    CHECK(room_pick(&p, &r, busy) != hit);
}

int main(void)
{
    RUN(header_bytes_on_wire);
    RUN(header_rejects);
    RUN(frames_byte_by_byte);
    RUN(frames_stuck_together);
    RUN(biggest_frame_fits);
    RUN(garbage_is_rejected);
    RUN(resync_after_crash);
    RUN(fuzz_framer);
    RUN(strings_are_safe);
    RUN(roundtrip);
    RUN(udp_packet_checks);
    RUN(udp_dedup);
    RUN(room_numbers);
    return t_report();
}
