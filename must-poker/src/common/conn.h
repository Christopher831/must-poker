/* conn.h —— 一条 TCP 连接：fd + 收缓冲（切帧）+ 发缓冲
 *
 * 所有 fd 都是非阻塞的。发不出去的数据先留在发缓冲里，等 select 的写集合通知，
 * 这样一个收得慢的客户端不会让整个大厅 / 整张牌桌卡在 send() 里。 */
#ifndef MUST_CONN_H
#define MUST_CONN_H

#include "common/framer.h"

#define CONN_TX_CAP 32768

struct conn {
    int           fd;        /* -1 = 已关闭 */
    int           broken;    /* 出错或发缓冲溢出，应当关闭 */
    uint32_t      tx_seq;
    struct framer rx;
    uint8_t       tx[CONN_TX_CAP];
    size_t        tx_len;
};

void conn_init(struct conn *c, int fd);
void conn_close(struct conn *c);

/* 组帧放入发缓冲并立即尝试发送。0 = 成功（可能还有剩余待发），-1 = 连接已坏。 */
int conn_send(struct conn *c, uint8_t type, const void *payload, size_t len);
/* 继续发缓冲里剩下的。 */
int conn_flush(struct conn *c);
static inline int conn_want_write(const struct conn *c) { return c->fd >= 0 && c->tx_len > 0; }

/* 从 socket 读一次。>0 = 读到字节；0 = 对端关闭（EOF）；-1 = 出错；-2 = 暂时没数据。 */
int conn_fill(struct conn *c);
/* 取下一帧，返回值同 framer_next；TCP 上出现 UDP 类型的帧也算协议错误。 */
int conn_next(struct conn *c, struct frame *f);

#endif
