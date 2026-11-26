#include "common/framer.h"

#include <string.h>

void framer_reset(struct framer *f)
{
    f->len = 0;
    f->resync = 0;
}

size_t framer_push(struct framer *f, const void *data, size_t n)
{
    size_t room = FRAMER_CAP - f->len;
    if (n > room)
        n = room;
    memcpy(f->buf + f->len, data, n);
    f->len += n;
    return n;
}

static void drop_front(struct framer *f, size_t n)
{
    memmove(f->buf, f->buf + n, f->len - n);
    f->len -= n;
}

int framer_next(struct framer *f, struct frame *out)
{
    for (;;) {
        if (f->len < PROTO_HDR_LEN)
            return 0;

        int rc = proto_unpack_hdr(f->buf, &out->hdr);
        if (rc != PROTO_OK) {
            /* 正常情况下对不上魔数就是协议错误，断开即可。
             * 例外：牌桌进程被 kill -9 时，它可能刚好读走了某一帧的前半截，
             * 大厅接手后看到的是后半截。这时 resync = 1，往后找下一个 "MUST"。 */
            if (!f->resync)
                return rc;
            size_t i = 1;
            while (i < f->len && f->buf[i] != 'M')
                i++;
            drop_front(f, i);
            continue;
        }

        size_t total = PROTO_HDR_LEN + (size_t)out->hdr.length;
        if (f->len < total)
            return 0;                  /* 半包，等下一次 recv */

        memcpy(out->payload, f->buf + PROTO_HDR_LEN, out->hdr.length);
        drop_front(f, total);          /* 粘包：后面的帧留在 buf 里 */
        f->resync = 0;
        return 1;
    }
}
