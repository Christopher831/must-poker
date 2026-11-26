/* gwproto.h —— 只在浏览器和网关之间用的消息
 *
 * 帧头和 TCP、UDP 上的完全一样（12 字节，"MUST" 开头），一条 WebSocket 消息正好装一帧。
 * 游戏消息原样转发；类型 0x40～0x5F 归网关自己用，绝不会发给大厅。
 * 最高位为 1 的 UDP 消息由网关收本机多播后转给浏览器，反方向不允许。 */
#ifndef MUST_GWPROTO_H
#define MUST_GWPROTO_H

#include "common/proto.h"

#define MUST_WEB_PORT 6932      /* 九宫格键盘上的 M-W-E-B */

enum gw_type {
    /* 浏览器 → 网关 */
    GW_RESUME   = 0x40,   /* str 会话号，u8 是否抢占：刷新页面后接回原来的会话 */
    GW_LOGOUT   = 0x41,
    GW_EXIT     = 0x42,   /* 离开比赛：向牌桌 QUIT，再用密钥重新登录回大厅 */
    GW_WATCH    = 0x43,   /* u8 桌号，0 = 不看了。登录之后才能看 */
    GW_DANMAKU  = 0x44,   /* str 内容：发给正在看的那一桌。登录之后才能发 */
    GW_ADD_BOT  = 0x45,   /* u8 性格 0 稳健 1 激进；只有房主、只在开打前 */
    GW_DEL_BOT  = 0x46,   /* str 名字 */
    GW_PING     = 0x47,   /* u32 时间戳 */

    /* 网关 → 浏览器 */
    GW_SESSION  = 0x50,   /* str 会话号：登录成功后给，存起来刷新时用 */
    GW_RESUMED  = 0x51,   /* u8 是否还在等大厅，u32 轮到当前行动者（或这一手打完）已有多少毫秒；之后开始重放 */
    GW_REPLAYED = 0x52,   /* 重放完了，后面都是新消息 */
    GW_GONE     = 0x53,   /* u8 原因，str 说明：会话没了 */
    GW_PULSE    = 0x54,   /* 每 2 秒：在线人数、桌数、正在直播的桌（没登录的收到的是空列表） */
    GW_PONG     = 0x55,   /* u32 时间戳原样，u32 UDP 往返微秒，u8 丢包率（255 = 没数据），
                             u8 样本数，u8 不可达，u32 ×4：上游 TCP 收发帧数、UDP 收发包数 */
    GW_ERROR    = 0x56    /* u8 原因，str 说明：这一个请求没办成，会话不受影响 */
};
#define GW_FIRST 0x40
#define GW_LAST  0x5F

enum gw_gone {
    GONE_UNKNOWN = 1,     /* 没有这个会话（过期、网关重启过） */
    GONE_BUSY,            /* 会话正在别的页面用着，而且没要求抢占 */
    GONE_TAKEN,           /* 被另一个页面接走了 */
    GONE_UPSTREAM,        /* 和大厅的连接断了 */
    GONE_RESTART,         /* 网关要重启 */
    GONE_LOGOUT
};

enum gw_error { GWE_STATE = 1, GWE_RATE, GWE_FULL, GWE_BOT };

#endif
