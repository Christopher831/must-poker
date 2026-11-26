#ifndef MUST_GATEWAY_H
#define MUST_GATEWAY_H

#include <stdint.h>

struct gw_cfg {
    uint16_t listen_port;
    char     bind_ip[32];        /* 在哪个地址上等浏览器，空 = 所有网卡 */
    char     host[128];          /* 大厅在哪 */
    uint16_t port;
    char     webroot[256];
    char     mcast_if[32];       /* 从哪块网卡收直播，要和服务器的 -i 一致 */
    char     bot_path[256];
    int      trust_proxy;        /* 前面有反向代理：限流按 X-Real-IP 算 */
    int      hold_s;             /* 浏览器断开后，会话留多少秒（比赛中另算，留到打完） */
    int      auto_s;             /* 比赛中断开超过多少秒，轮到时立刻代为过牌 / 弃牌 */
    int      leave_s;            /* 比赛中断开超过多少秒，告诉牌桌“人走了”：机器人桌上真人都走了就关 */
};

int gateway_run(const struct gw_cfg *cfg);

#endif
