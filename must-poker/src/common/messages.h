/* messages.h —— 每种消息负载的结构与编解码
 *
 * enc_xxx 写、dec_xxx 读，字段顺序必须一致；服务器和客户端共用这一份代码。
 * dec_xxx 返回 0 表示成功，-1 表示包太短、有多余字节或数值越界。 */
#ifndef MUST_MESSAGES_H
#define MUST_MESSAGES_H

#include "common/proto.h"

/* ---- 会话 ---- */

struct m_hello { char banner[NAME_CAP]; char server[NAME_CAP * 2]; };

enum { KIND_HUMAN = 0, KIND_BOT = 1 };
/* secret 可以不填（老客户端、没设密码的账户）：
 *   PASSWORD  第一次登录就是设密码，以后要对上
 *   KEY       上次 LOGIN_OK 给的 key（十六进制），换一条连接重新登录时用，不必让人再输一遍密码 */
enum { SECRET_NONE = 0, SECRET_PASSWORD = 1, SECRET_KEY = 2 };
#define SECRET_CAP 72
#define LOGIN_KEY_LEN 16
struct m_login { char name[NAME_CAP]; uint8_t kind, secret_kind; char secret[SECRET_CAP]; };

struct m_login_ok {
    uint32_t player_id;
    uint32_t token;             /* UDP 心跳里带上它，服务器据此认人 */
    uint32_t chips;
    uint16_t udp_port;
    uint8_t  key[LOGIN_KEY_LEN];
};

enum err_code {
    ERR_PROTO = 1,      /* 格式不对 */
    ERR_STATE,          /* 当前状态不允许 */
    ERR_NAME,           /* 名字非法 */
    ERR_NAME_TAKEN,
    ERR_FULL,
    ERR_NO_TABLE,
    ERR_NOT_OWNER,
    ERR_CHIPS,
    ERR_ACTION,         /* 非法下注 */
    ERR_INTERNAL,
    ERR_SHUTDOWN,
    ERR_PASSWORD,       /* 密码或密钥不对 */
    ERR_STARTED         /* 这一桌已经开打，不能中途加入 */
};
struct m_error { uint8_t code; uint32_t ref_seq; char text[TEXT_CAP]; };  /* LOGIN_ERR 共用 */

/* ---- 大厅 ---- */

enum { TABLE_WAITING = 1, TABLE_PLAYING = 2 };

struct m_table_entry {
    uint8_t  id, state, seated, max_seats;
    uint32_t hand_no;           /* 来自牌桌的 UDP 上报 */
    uint32_t room;              /* 房间号 */
    char     name[NAME_CAP];
    char     owner[NAME_CAP];
};
struct m_table_list { uint8_t n; struct m_table_entry t[TABLES_MAX]; };

struct m_create { char name[NAME_CAP]; uint8_t max_seats; };
struct m_join   { uint8_t table_id; };
struct m_join_room { uint32_t room; };
struct m_presence  { uint8_t here; };

#define SEAT_CONNECTED 0x01
#define SEAT_ALIVE     0x02     /* 还没被淘汰 */
#define SEAT_IN_HAND   0x04     /* 本手还没弃牌 */
#define SEAT_ALLIN     0x08
#define SEAT_HB_LOST   0x10     /* UDP 心跳断了，仅供显示，不影响牌局 */
#define SEAT_BOT       0x20

struct m_seat_info {
    uint8_t  seat, flags, place;
    uint32_t player_id;
    uint32_t stack;
    char     name[NAME_CAP];
};
struct m_table_state {
    uint8_t  table_id, state, max_seats, owner_seat, nseats;
    uint16_t udp_port;          /* 牌桌自己的 UDP 口；0 = 还没开打 */
    uint16_t live_port;         /* 多播直播端口 */
    uint32_t room;              /* 房间号：从开桌到散桌不变，别的桌不会重复 */
    char     name[NAME_CAP];
    struct m_seat_info seat[SEATS_MAX];
};

/* EMPTY：桌上有机器人，而真人都走了，没必要再打下去 */
enum { CLOSED_NORMAL = 0, CLOSED_CRASHED = 1, CLOSED_ABORTED = 2, CLOSED_EMPTY = 3 };
struct m_closed_entry { uint8_t place; uint32_t prize; char name[NAME_CAP]; };
struct m_table_closed {
    uint8_t table_id, reason, n;
    struct m_closed_entry e[SEATS_MAX];
    char text[TEXT_CAP];
};

enum { HISTORY_ME = 0, HISTORY_RANK = 1, HISTORY_HANDS = 2 };
struct m_get_history { uint8_t kind; };
/* HISTORY_DATA 负载：u8 kind, u8 last, 其余为文本（可分多帧） */

struct m_chat { char from[NAME_CAP]; char text[TEXT_CAP]; };   /* C→S 时 from 被服务器忽略 */

/* ---- 牌局 ---- */

struct m_hand_start {
    uint32_t hand_no, sb, bb;
    uint8_t  level, button, sb_seat, bb_seat;
};
struct m_hole { uint8_t c[2]; };

#define TURN_CAN_CHECK 0x01
#define TURN_CAN_RAISE 0x02
#define TURN_IS_BET    0x04     /* 还没人下注：主动下注用 bet，否则用 raise */
struct m_turn {
    uint8_t  seat, flags;
    uint16_t timeout_s;
    uint32_t to_call, min_to, max_to, pot;
};
struct m_action { uint8_t action; uint32_t amount; };   /* amount：下注 / 加注“到”多少 */

struct m_player_action {
    uint8_t  seat, action, is_auto;     /* is_auto：超时或掉线，由服务器代劳 */
    uint32_t amount;                    /* 这次放进去多少 */
    uint32_t street_bet, stack, pot;
};
struct m_board { uint8_t street, n, c[5]; };

/* 摊牌时只有赢下底池的人必须亮，其余的人亮不亮自己定，默认不亮 */
struct m_show_entry { uint8_t seat, c[2]; char hand[NAME_CAP]; };
struct m_showdown { uint8_t n; struct m_show_entry e[SEATS_MAX]; };

enum { POT_WIN = 0, POT_UNCALLED = 1 };
struct m_pot { uint8_t kind, index, seat; uint32_t amount; };

/* 每一手打完都有一段空档，拿过牌的人可以选亮不亮。都选完了会提前开下一手。
 * can_show 按位：第 i 位 = i 号座位还能亮（拿过牌，而且没按规则亮过） */
struct m_hand_end { uint32_t hand_no, pause_ms; uint8_t can_show, over; };   /* over：比赛已分出胜负 */
struct m_show { uint8_t show; };
struct m_show_cards { uint8_t seat, c[2]; char hand[NAME_CAP]; };

/* ---- UDP ---- */

struct m_discover { uint32_t nonce; };
struct m_offer {
    uint32_t nonce;
    uint16_t tcp_port;
    uint8_t  players, tables;
    char     server[NAME_CAP * 2];
};
struct m_ping { uint32_t player_id, token, t_ms; };     /* PONG 原样回送 */

struct m_snap_seat {
    uint8_t  seat, flags, c[2];         /* 没摊牌时 c 是 0xFF，绝不带未公开的底牌 */
    uint32_t stack, street_bet;
    char     name[NAME_CAP];
};
struct m_snapshot {
    uint32_t epoch;                     /* 这一场比赛的标识，换场后 seq 重新计 */
    uint8_t  table_id;
    uint16_t udp_port;                  /* 弹幕往这里发 */
    uint32_t hand_no, pot, sb, bb;
    uint8_t  street, button, to_act;    /* to_act = 0xFF 表示没人在行动 */
    uint8_t  shown;                     /* 这一手摊过牌（不是别人都弃了） */
    uint8_t  nboard, board[5];
    uint8_t  nseats;
    struct m_snap_seat seat[SEATS_MAX];
    uint32_t room;
    char     name[NAME_CAP];
    char     last[TEXT_CAP];            /* 最近一次动作的文字 */
    uint16_t server_port;               /* 是哪台服务器发的：同一台机器上可能开着两台，多播组却是同一个 */
};
struct m_ticker  { char text[TEXT_CAP]; uint16_t server_port; };
struct m_danmaku { char from[NAME_CAP]; char text[TEXT_CAP]; };
struct m_status  { uint8_t table_id, alive; uint32_t pid, hand_no, bb, dropped; };

/* ---- 编解码 ---- */
#define DECLARE_CODEC(name) \
    void enc_##name(struct wbuf *w, const struct m_##name *m); \
    int  dec_##name(struct rbuf *r, struct m_##name *m)

DECLARE_CODEC(hello);
DECLARE_CODEC(login);
DECLARE_CODEC(login_ok);
DECLARE_CODEC(error);
DECLARE_CODEC(table_list);
DECLARE_CODEC(create);
DECLARE_CODEC(join);
DECLARE_CODEC(join_room);
DECLARE_CODEC(presence);
DECLARE_CODEC(table_state);
DECLARE_CODEC(table_closed);
DECLARE_CODEC(get_history);
DECLARE_CODEC(chat);
DECLARE_CODEC(hand_start);
DECLARE_CODEC(hole);
DECLARE_CODEC(turn);
DECLARE_CODEC(action);
DECLARE_CODEC(player_action);
DECLARE_CODEC(board);
DECLARE_CODEC(showdown);
DECLARE_CODEC(pot);
DECLARE_CODEC(hand_end);
DECLARE_CODEC(show);
DECLARE_CODEC(show_cards);
DECLARE_CODEC(discover);
DECLARE_CODEC(offer);
DECLARE_CODEC(ping);
DECLARE_CODEC(snapshot);
DECLARE_CODEC(ticker);
DECLARE_CODEC(danmaku);
DECLARE_CODEC(status);

#endif
