/* framer.h —— 从 TCP 字节流里切出一帧一帧的消息 [ch2.1 data boundary]
 *
 * 一次 recv() 可能只拿到半帧（半包），也可能拿到好几帧（粘包）。
 * 做法：收到的字节先攒在 buf 里，攒够“12 字节头 + length”才吐出一帧，剩下的留着。 */
#ifndef MUST_FRAMER_H
#define MUST_FRAMER_H

#include "common/proto.h"

#define FRAMER_CAP 8192     /* 必须大于最大帧 12 + 4096，否则可能永远攒不齐 */

struct framer {
    uint8_t buf[FRAMER_CAP];
    size_t  len;
    int     resync;         /* 1 = 允许丢字节找下一个 "MUST"（见 framer.c） */
};

void   framer_reset(struct framer *f);
size_t framer_push(struct framer *f, const void *data, size_t n);  /* 返回实际收下的字节数 */

/* 1 = 取出一帧；0 = 还不够；<0 = 协议错误（PROTO_E*），应当断开 */
int framer_next(struct framer *f, struct frame *out);

#endif
