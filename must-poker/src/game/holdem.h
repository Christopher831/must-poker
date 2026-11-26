/* holdem.h —— 无限注德州扑克引擎（Sit & Go：固定人数，打到只剩一人）
 *
 * 纯逻辑状态机：不碰 socket、不碰时钟、不打印。
 * 输入是 hm_start_hand / hm_act / hm_auto，输出是事件队列 ev[]，
 * 由牌桌进程取走翻译成网络消息。没有任何 I/O，所以能直接做白盒测试。 */
#ifndef MUST_HOLDEM_H
#define MUST_HOLDEM_H

#include "game/cards.h"
#include "game/pot.h"

#define HM_SEATS  6
#define HM_EVENTS 96

enum hm_street { HM_PREFLOP = 0, HM_FLOP, HM_TURN, HM_RIVER, HM_SHOWDOWN };

/* 动作编号同时就是协议 ACTION / PLAYER_ACTION 里的 action 字段 */
enum hm_action {
    HM_FOLD = 1, HM_CHECK, HM_CALL, HM_BET, HM_RAISE, HM_ALLIN,
    HM_POST_SB, HM_POST_BB          /* 只出现在事件里 */
};
const char *hm_action_name(int action);

enum hm_error {
    HM_OK = 0,
    HM_E_NOT_YOUR_TURN = -1,
    HM_E_CANNOT_CHECK  = -2,
    HM_E_NOTHING_TO_CALL = -3,
    HM_E_CANNOT_RAISE  = -4,        /* 没资格加注（对手都全下了，或没有重新开放） */
    HM_E_TOO_SMALL     = -5,
    HM_E_TOO_BIG       = -6,
    HM_E_BAD_ACTION    = -7
};
const char *hm_strerror(int err);

struct hm_seat {
    int      alive;                 /* 还在比赛里 */
    int      leaving;               /* 已离场：轮到时自动过牌 / 弃牌，本手结束后淘汰 */
    int      in_hand;               /* 本手拿了牌且没弃 */
    int      allin;
    int      acted;                 /* 自上一次足额加注后已经表过态 */
    uint32_t stack;
    uint32_t street_bet;            /* 本轮已下 */
    uint32_t hand_bet;              /* 本手已下 */
    uint32_t start_stack;           /* 本手开始时的筹码，用来给同时出局的人排名次 */
    card_t   hole[2];
    int      place;                 /* 最终名次，0 = 还没分出来 */
    uint32_t hand_value;            /* 摊牌时的牌力 */
    int      must_show;             /* 摊牌赢了底池：按规则必须亮牌，别人才能核对 */
};

enum hm_event_type {
    HM_EV_HAND_START = 1,           /* a=庄家 b=小盲座位 c=大盲座位 */
    HM_EV_HOLE,                     /* seat */
    HM_EV_ACTION,                   /* seat, a=动作, amount=这次放进多少, is_auto */
    HM_EV_STREET,                   /* a=阶段，公共牌见 board */
    HM_EV_SHOWDOWN,                 /* 看 must_show 的座位 */
    HM_EV_POT,                      /* seat 赢得 amount，a=第几个池 */
    HM_EV_UNCALLED,                 /* 退还 seat 多余的 amount */
    HM_EV_BUST,                     /* seat 出局，a=名次 */
    HM_EV_HAND_END,
    HM_EV_GAME_END                  /* seat = 冠军 */
};
struct hm_event {
    int      type, seat, a, b, c, is_auto;
    uint32_t amount;
    uint32_t stack, street_bet, pot;   /* 事件发生那一刻的值 */
    int      nboard;                   /* HM_EV_STREET：这一刻有几张公共牌 */
};

struct holdem {
    int      nseats;
    struct hm_seat seat[HM_SEATS];
    int      hand_active;
    int      hand_no;
    int      hands_per_level, level;
    uint32_t sb, bb;
    int      button, sb_seat, bb_seat;
    int      street;
    card_t   board[5];
    int      nboard;
    uint32_t current_bet;           /* 本轮最高下注 */
    uint32_t min_raise;             /* 最小加注幅度 */
    int      to_act;                /* 该谁行动，-1 = 没有 */
    uint32_t forfeited;             /* 离场者带走的筹码，对账用 */
    struct deck deck;
    struct rng  rng;
    struct hm_event ev[HM_EVENTS];
    int      nev;
};

struct hm_legal {
    int      can_check, can_raise, is_bet;
    uint32_t to_call;
    uint32_t min_to, max_to;        /* 下注 / 加注“到”的范围 */
};

void hm_init(struct holdem *g, int nseats, uint32_t stack, int hands_per_level,
             const struct rng *rng);
int  hm_alive(const struct holdem *g);
int  hm_over(const struct holdem *g);              /* 比赛已分出冠军 */
int  hm_start_hand(struct holdem *g);              /* 0 = 开始了；-1 = 比赛已结束或本手还没完 */
void hm_get_legal(const struct holdem *g, int seat, struct hm_legal *out);
int  hm_act(struct holdem *g, int seat, int action, uint32_t amount);
void hm_auto(struct holdem *g);                    /* 替当前行动者过牌，不能过就弃牌 */
void hm_leave(struct holdem *g, int seat);         /* 离场：不立即改牌局，见 leaving */
void hm_drop_leavers(struct holdem *g);            /* 两手之间调用：淘汰离场者 */
void hm_abandon(struct holdem *g);                 /* 不打了：作废这一手，当场排出全部名次 */
int  hm_dealt(const struct holdem *g, int seat);   /* 这一手（或刚打完的那手）拿过牌 */
uint32_t hm_pot(const struct holdem *g);
uint32_t hm_total(const struct holdem *g);         /* 全部筹码之和，任何时刻都应等于 人数×初始 */
uint32_t hm_prize(int nplayers, int place, uint32_t buyin);

#endif
