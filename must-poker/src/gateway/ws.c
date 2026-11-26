#include "gateway/ws.h"
#include "common/hash.h"

#include <stdio.h>
#include <string.h>

int ws_accept_key(const char *client_key, char out[WS_ACCEPT_CAP])
{
    char buf[80];
    uint8_t d[SHA1_LEN];
    if (strlen(client_key) != 24)              /* 16 字节随机数的 Base64 固定是 24 个字符 */
        return -1;
    int n = snprintf(buf, sizeof buf, "%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", client_key);
    sha1(buf, (size_t)n, d);
    return base64_encode(d, sizeof d, out, WS_ACCEPT_CAP) ? 0 : -1;
}

int ws_next(uint8_t *buf, size_t n, size_t max_payload, struct ws_frame *f)
{
    if (n < 2)
        return 0;
    f->fin = buf[0] >> 7;
    f->op = buf[0] & 0x0F;
    if (buf[0] & 0x70)                         /* 没协商扩展，RSV 必须为 0 */
        return -WS_PROTOCOL;
    if (!(buf[1] & 0x80))                      /* 客户端发来的必须带掩码 */
        return -WS_PROTOCOL;

    size_t pos = 2;
    uint64_t len = buf[1] & 0x7F;
    if (len >= 126) {
        size_t k = len == 126 ? 2 : 8;
        if (f->op & 0x8)                       /* 控制帧最长 125 */
            return -WS_PROTOCOL;
        if (n < pos + k)
            return 0;
        len = 0;
        for (size_t i = 0; i < k; i++)
            len = len << 8 | buf[pos + i];     /* 网络字节序 [ch2.2] */
        pos += k;
    }
    if ((f->op & 0x8) && !f->fin)              /* 控制帧不许分片 */
        return -WS_PROTOCOL;
    if (len > max_payload)
        return -WS_TOO_BIG;
    if (n < pos + 4 || n - pos - 4 < len)
        return 0;                              /* 半包：一个字节都不动，等收全再解掩码 */

    const uint8_t *mask = buf + pos;
    f->data = buf + pos + 4;
    f->len = (size_t)len;
    uint8_t m[4] = { mask[0], mask[1], mask[2], mask[3] };
    for (size_t i = 0; i < f->len; i++)
        f->data[i] ^= m[i & 3];
    return (int)(pos + 4 + f->len);
}

size_t ws_head(uint8_t out[10], int op, size_t len)
{
    out[0] = (uint8_t)(0x80 | op);
    if (len < 126) {
        out[1] = (uint8_t)len;
        return 2;
    }
    if (len <= 0xFFFF) {
        out[1] = 126;
        out[2] = (uint8_t)(len >> 8);
        out[3] = (uint8_t)len;
        return 4;
    }
    out[1] = 127;
    for (int i = 0; i < 8; i++)
        out[2 + i] = (uint8_t)((uint64_t)len >> (56 - 8 * i));
    return 10;
}
