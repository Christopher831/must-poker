/* ws.h —— WebSocket（RFC 6455）的握手与成帧
 *
 * WebSocket 就是“先用一个 HTTP 请求打招呼，然后在同一条 TCP 上按自己的格式分帧”。
 * 它要解决的问题和我们的 12 字节帧头一模一样：TCP 没有消息边界 [ch2.1]。
 *
 *    0               1               2 ...
 *    +-+-----+-------+-+-------------+----------------------+------------+----------+
 *    |F|  RSV|opcode |M| len (7 位)  | 16 / 64 位的长度     | 掩码 4 字节 | 负载 ... |
 *    +-+-----+-------+-+-------------+----------------------+------------+----------+
 *      len = 126 时后面跟 16 位长度，127 时跟 64 位；浏览器发来的一定带掩码。 */
#ifndef MUST_WS_H
#define MUST_WS_H

#include <stddef.h>
#include <stdint.h>

enum ws_op { WS_CONT = 0x0, WS_TEXT = 0x1, WS_BIN = 0x2, WS_CLOSE = 0x8, WS_PING = 0x9, WS_PONG = 0xA };

/* 关闭码 */
enum {
    WS_NORMAL = 1000, WS_GOING_AWAY = 1001, WS_PROTOCOL = 1002, WS_UNSUPPORTED = 1003,
    WS_POLICY = 1008, WS_TOO_BIG = 1009
};

#define WS_ACCEPT_CAP 29
/* Sec-WebSocket-Accept = base64(SHA-1(客户端的 key + 固定 GUID))。key 不合法返回 -1 */
int ws_accept_key(const char *client_key, char out[WS_ACCEPT_CAP]);

struct ws_frame {
    int      fin, op;
    uint8_t *data;       /* 指向 buf 内部，已就地解掩码 */
    size_t   len;
};

/* 从 buf 开头取一帧（浏览器 → 服务器方向）。
 * >0 = 这一帧一共占多少字节；0 = 还没收全；<0 = 出错，绝对值是该用的关闭码 */
int ws_next(uint8_t *buf, size_t n, size_t max_payload, struct ws_frame *f);

/* 服务器 → 浏览器方向不带掩码。返回帧头长度 2 / 4 / 10 */
size_t ws_head(uint8_t out[10], int op, size_t len);

#endif
