/* proto.h —— 应用层协议：12 字节帧头 + 手工序列化
 *
 *    0          4     5     6        8            12
 *    +----------+-----+-----+--------+------------+-------------+
 *    |  "MUST"  | ver | typ | length |    seq     | payload ... |
 *    +----------+-----+-----+--------+------------+-------------+
 *      uint32     u8    u8    uint16     uint32
 *
 * - 所有多字节字段都是网络字节序 [ch2.2]。
 * - TCP 是字节流，没有消息边界，靠 length 切帧 [ch2.1]，切帧在 framer.c。
 * - UDP 保留边界，同一个帧头，一个数据报正好一条消息 [ch3]。
 * - 不直接 send(struct)：编译器会在字段之间插填充字节，两端布局不保证一致。 */
#ifndef MUST_PROTO_H
#define MUST_PROTO_H

#include <stddef.h>
#include <stdint.h>

#define PROTO_MAGIC        0x4D555354u   /* ASCII "MUST"，抓包一眼可见 */
#define PROTO_VERSION      2            /* 1：没有房间号和亮牌。两版消息格式不同，收到别的版本直接当坏包 */
#define PROTO_HDR_LEN      12
#define PROTO_MAX_PAYLOAD  4096          /* TCP 单帧负载上限 */
#define PROTO_UDP_MAX      1200          /* UDP 整包上限（含帧头），小于 MTU，避免 IP 分片 [ch1.2] */

#define MUST_PORT          6878          /* 九宫格键盘上的 M-U-S-T；TCP 与 UDP 同号 */
#define MUST_LIVE_PORT     5483          /* 九宫格键盘上的 L-I-V-E；第 N 桌直播端口 = 5483 + N */
#define MUST_MCAST_FMT     "239.68.78.%u"  /* 第 N 桌多播组；0 号组是全服跑马灯 */
#define MUST_BANNER        "Hello, MUST!"  /* 课件第一个练习 hellomust_server.c 的那句话 */

#define NAME_CAP   32                    /* 名字缓冲区，含结尾 \0 */
#define TEXT_CAP   256                   /* 聊天等短文本缓冲区，含结尾 \0 */
#define SEATS_MAX  6
#define TABLES_MAX 16
#define ROOM_MIN   100000                /* 房间号：六位数字，首位不是 0 */
#define ROOM_MAX   999999

/* 消息类型。最高位为 1 的只允许出现在 UDP 上，为 0 的只允许出现在 TCP 上，
 * 两边收包时都会检查。“UDP 永远不能改变牌局”这条底线由此在类型层面得到保证。 */
enum msg_type {
    /* 会话 */
    MSG_HELLO           = 0x01,  /* S→C 连接后第一条："Hello, MUST!" */
    MSG_LOGIN           = 0x02,  /* C→S */
    MSG_LOGIN_OK        = 0x03,  /* S→C */
    MSG_LOGIN_ERR       = 0x04,  /* S→C */
    MSG_QUIT            = 0x05,  /* C→S 发完就 shutdown(SHUT_WR)，再读到 EOF */
    MSG_ERROR           = 0x06,  /* S→C */

    /* 大厅 */
    MSG_LIST_TABLES     = 0x10,  /* C→S */
    MSG_TABLE_LIST      = 0x11,  /* S→C */
    MSG_CREATE_TABLE    = 0x12,  /* C→S */
    MSG_JOIN_TABLE      = 0x13,  /* C→S */
    MSG_LEAVE_TABLE     = 0x14,  /* C→S */
    MSG_START           = 0x15,  /* C→S 房主开打 → 大厅 fork 出牌桌进程 */
    MSG_TABLE_STATE     = 0x16,  /* S→C */
    MSG_TABLE_CLOSED    = 0x17,  /* S→C */
    MSG_GET_HISTORY     = 0x18,  /* C→S */
    MSG_HISTORY_DATA    = 0x19,  /* S→C */
    MSG_CHAT            = 0x1A,  /* 双向 */
    MSG_JOIN_ROOM       = 0x1B,  /* C→S 凭房间号加入 */
    MSG_PRESENCE        = 0x1C,  /* C→S 网关替玩家说：浏览器走了 / 回来了 */

    /* 牌局 */
    MSG_HAND_START      = 0x30,  /* S→C */
    MSG_HOLE_CARDS      = 0x31,  /* S→C 只发给本人 */
    MSG_YOUR_TURN       = 0x32,  /* S→C 发给全桌，seat 是该行动的人 */
    MSG_ACTION          = 0x33,  /* C→S */
    MSG_PLAYER_ACTION   = 0x34,  /* S→C */
    MSG_COMMUNITY_CARDS = 0x35,  /* S→C */
    MSG_SHOWDOWN        = 0x36,  /* S→C */
    MSG_POT_AWARD       = 0x37,  /* S→C */
    MSG_HAND_END        = 0x38,  /* S→C 一手打完：多久后开下一手、谁还能亮牌 */
    MSG_SHOW            = 0x39,  /* C→S 亮牌 / 不亮 */
    MSG_SHOW_CARDS      = 0x3A,  /* S→C 有人自己亮了牌 */

    /* UDP 专用 */
    MSG_DISCOVER        = 0x80,  /* 广播找服务器 */
    MSG_OFFER           = 0x81,  /* 单播回应 */
    MSG_PING            = 0x82,  /* 心跳 */
    MSG_PONG            = 0x83,  /* 原样回送 [ch3 echo] */
    MSG_SNAPSHOT        = 0x84,  /* 多播：整桌快照 */
    MSG_TICKER          = 0x85,  /* 多播：全服跑马灯 */
    MSG_DANMAKU         = 0x86,  /* 弹幕 / 表情 */
    MSG_TABLE_STATUS    = 0x87   /* 牌桌 → 大厅，本机回环 */
};
#define MSG_IS_UDP(type) (((type) & 0x80) != 0)

const char *msg_name(uint8_t type);

struct msg_hdr {
    uint8_t  version;
    uint8_t  type;
    uint16_t length;
    uint32_t seq;
};

struct frame {
    struct msg_hdr hdr;
    uint8_t payload[PROTO_MAX_PAYLOAD];
};

/* ---- 写缓冲 / 读缓冲 ----
 * 越界时只置 err 并忽略后续操作，调用者最后检查一次 err 即可。 */
struct wbuf { uint8_t *buf; size_t cap, len; int err; };
struct rbuf { const uint8_t *buf; size_t len, pos; int err; };

void wb_init(struct wbuf *w, void *buf, size_t cap);
void put_u8(struct wbuf *w, uint8_t v);
void put_u16(struct wbuf *w, uint16_t v);
void put_u32(struct wbuf *w, uint32_t v);
void put_bytes(struct wbuf *w, const void *p, size_t n);
void put_str(struct wbuf *w, const char *s);             /* u8 长度 + 内容 */

void     rb_init(struct rbuf *r, const void *buf, size_t len);
uint8_t  get_u8(struct rbuf *r);
uint16_t get_u16(struct rbuf *r);
uint32_t get_u32(struct rbuf *r);
void     get_bytes(struct rbuf *r, void *out, size_t n);
void     get_str(struct rbuf *r, char *out, size_t cap); /* 已过滤控制字符 */
size_t   rb_left(const struct rbuf *r);

/* ---- 帧头 ---- */
enum { PROTO_OK = 0, PROTO_EMAGIC = -1, PROTO_EVERSION = -2, PROTO_ELENGTH = -3 };

/* 写出一整帧，返回总字节数；放不下返回 0。 */
size_t proto_pack(uint8_t *out, size_t cap, uint8_t type, uint32_t seq,
                  const void *payload, size_t len);
/* in 至少 12 字节。 */
int proto_unpack_hdr(const uint8_t *in, struct msg_hdr *h);
/* 解析一个 UDP 数据报：长度必须与帧头严格一致，类型必须是 UDP 类型。成功返回 0。 */
int proto_unpack_udp(const uint8_t *in, size_t n, struct msg_hdr *h, struct rbuf *body);

#endif
