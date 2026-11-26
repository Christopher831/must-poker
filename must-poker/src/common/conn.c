#include "common/conn.h"

#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

void conn_init(struct conn *c, int fd)
{
    c->fd = fd;
    c->broken = 0;
    c->tx_seq = 0;
    c->tx_len = 0;
    framer_reset(&c->rx);
}

void conn_close(struct conn *c)
{
    if (c->fd >= 0)
        close(c->fd);
    c->fd = -1;
    c->tx_len = 0;
    framer_reset(&c->rx);
}

int conn_flush(struct conn *c)
{
    while (c->tx_len > 0) {
        ssize_t n = send(c->fd, c->tx, c->tx_len, 0);
        if (n > 0) {
            memmove(c->tx, c->tx + n, c->tx_len - (size_t)n);
            c->tx_len -= (size_t)n;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return 0;                  /* 内核发送缓冲满了，等 select 说可写 */
        } else {
            c->broken = 1;             /* EPIPE / ECONNRESET；SIGPIPE 已在启动时忽略 */
            return -1;
        }
    }
    return 0;
}

int conn_send(struct conn *c, uint8_t type, const void *payload, size_t len)
{
    if (c->fd < 0 || c->broken)
        return -1;
    size_t n = proto_pack(c->tx + c->tx_len, CONN_TX_CAP - c->tx_len, type,
                          c->tx_seq + 1, payload, len);
    if (n == 0) {
        c->broken = 1;                 /* 对方太久不收，发缓冲满了：放弃这条连接 */
        return -1;
    }
    c->tx_seq++;
    c->tx_len += n;
    return conn_flush(c);
}

int conn_fill(struct conn *c)
{
    size_t room = FRAMER_CAP - c->rx.len;
    if (room == 0)
        return -2;                     /* 调用者每次都会把完整帧取空，正常不会走到 */
    for (;;) {
        ssize_t n = recv(c->fd, c->rx.buf + c->rx.len, room, 0);
        if (n > 0) {
            c->rx.len += (size_t)n;
            return (int)n;
        }
        if (n == 0)
            return 0;
        if (errno == EINTR)
            continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK)
            return -2;
        return -1;
    }
}

int conn_next(struct conn *c, struct frame *f)
{
    int rc = framer_next(&c->rx, f);
    if (rc == 1 && MSG_IS_UDP(f->hdr.type))
        return PROTO_EMAGIC;
    return rc;
}
