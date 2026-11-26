#ifndef MUST_CONFIG_H
#define MUST_CONFIG_H

#include <stdint.h>

struct server_cfg {
    uint16_t port;              /* TCP 与 UDP 同号 */
    int      turn_ms;           /* 每次行动的倒计时 */
    int      pause_ms;          /* 两手牌之间停多久 */
    int      start_ms;          /* fork 之后到第一手牌 */
    int      hands_per_level;   /* 每几手涨一次盲注 */
    uint32_t buyin;             /* 报名费（账户筹码，MOP） */
    uint32_t start_stack;       /* 比赛初始筹码 */
    uint32_t new_account_chips;
    uint64_t seed;              /* 0 = 系统随机源；非 0 仅供测试复现 */
    char     datadir[200];
    char     mcast_if[32];      /* 多播用哪块网卡（填本机 IP），空 = 由内核选 */
    char     bind_ip[32];       /* 只在这个地址上监听，空 = 所有网卡 */
};

#endif
