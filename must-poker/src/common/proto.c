#include "common/proto.h"
#include "common/util.h"

#include <arpa/inet.h>
#include <string.h>

const char *msg_name(uint8_t type)
{
    switch (type) {
    case MSG_HELLO:           return "HELLO";
    case MSG_LOGIN:           return "LOGIN";
    case MSG_LOGIN_OK:        return "LOGIN_OK";
    case MSG_LOGIN_ERR:       return "LOGIN_ERR";
    case MSG_QUIT:            return "QUIT";
    case MSG_ERROR:           return "ERROR";
    case MSG_LIST_TABLES:     return "LIST_TABLES";
    case MSG_TABLE_LIST:      return "TABLE_LIST";
    case MSG_CREATE_TABLE:    return "CREATE_TABLE";
    case MSG_JOIN_TABLE:      return "JOIN_TABLE";
    case MSG_LEAVE_TABLE:     return "LEAVE_TABLE";
    case MSG_START:           return "START";
    case MSG_TABLE_STATE:     return "TABLE_STATE";
    case MSG_TABLE_CLOSED:    return "TABLE_CLOSED";
    case MSG_GET_HISTORY:     return "GET_HISTORY";
    case MSG_HISTORY_DATA:    return "HISTORY_DATA";
    case MSG_CHAT:            return "CHAT";
    case MSG_JOIN_ROOM:       return "JOIN_ROOM";
    case MSG_PRESENCE:        return "PRESENCE";
    case MSG_HAND_START:      return "HAND_START";
    case MSG_HOLE_CARDS:      return "HOLE_CARDS";
    case MSG_YOUR_TURN:       return "YOUR_TURN";
    case MSG_ACTION:          return "ACTION";
    case MSG_PLAYER_ACTION:   return "PLAYER_ACTION";
    case MSG_COMMUNITY_CARDS: return "COMMUNITY_CARDS";
    case MSG_SHOWDOWN:        return "SHOWDOWN";
    case MSG_POT_AWARD:       return "POT_AWARD";
    case MSG_HAND_END:        return "HAND_END";
    case MSG_SHOW:            return "SHOW";
    case MSG_SHOW_CARDS:      return "SHOW_CARDS";
    case MSG_DISCOVER:        return "DISCOVER";
    case MSG_OFFER:           return "OFFER";
    case MSG_PING:            return "PING";
    case MSG_PONG:            return "PONG";
    case MSG_SNAPSHOT:        return "TABLE_SNAPSHOT";
    case MSG_TICKER:          return "TICKER";
    case MSG_DANMAKU:         return "DANMAKU";
    case MSG_TABLE_STATUS:    return "TABLE_STATUS";
    default:                  return "UNKNOWN";
    }
}

/* ---- 写 ---- */

void wb_init(struct wbuf *w, void *buf, size_t cap)
{
    w->buf = buf;
    w->cap = cap;
    w->len = 0;
    w->err = 0;
}

void put_bytes(struct wbuf *w, const void *p, size_t n)
{
    if (w->err || w->cap - w->len < n) {
        w->err = 1;
        return;
    }
    if (n > 0)
        memcpy(w->buf + w->len, p, n);
    w->len += n;
}

void put_u8(struct wbuf *w, uint8_t v)
{
    put_bytes(w, &v, 1);
}

void put_u16(struct wbuf *w, uint16_t v)
{
    uint16_t n = htons(v);             /* 主机序 → 网络序 [ch2.2] */
    put_bytes(w, &n, sizeof n);
}

void put_u32(struct wbuf *w, uint32_t v)
{
    uint32_t n = htonl(v);
    put_bytes(w, &n, sizeof n);
}

void put_str(struct wbuf *w, const char *s)
{
    char tmp[256];
    str_copy(tmp, sizeof tmp, s);      /* 最多 255 字节，正好一个 u8 能表示 */
    size_t n = strlen(tmp);
    put_u8(w, (uint8_t)n);
    put_bytes(w, tmp, n);
}

/* ---- 读 ---- */

void rb_init(struct rbuf *r, const void *buf, size_t len)
{
    r->buf = buf;
    r->len = len;
    r->pos = 0;
    r->err = 0;
}

size_t rb_left(const struct rbuf *r)
{
    return r->err ? 0 : r->len - r->pos;
}

void get_bytes(struct rbuf *r, void *out, size_t n)
{
    if (r->err || r->len - r->pos < n) {
        r->err = 1;
        memset(out, 0, n);
        return;
    }
    if (n > 0)
        memcpy(out, r->buf + r->pos, n);
    r->pos += n;
}

uint8_t get_u8(struct rbuf *r)
{
    uint8_t v;
    get_bytes(r, &v, 1);
    return v;
}

uint16_t get_u16(struct rbuf *r)
{
    uint16_t n;
    get_bytes(r, &n, sizeof n);
    return ntohs(n);
}

uint32_t get_u32(struct rbuf *r)
{
    uint32_t n;
    get_bytes(r, &n, sizeof n);
    return ntohl(n);
}

void get_str(struct rbuf *r, char *out, size_t cap)
{
    size_t n = get_u8(r);
    out[0] = '\0';
    if (r->err || n >= cap || r->len - r->pos < n) {
        r->err = 1;                    /* 太长直接算坏包，不悄悄截断 */
        return;
    }
    memcpy(out, r->buf + r->pos, n);
    out[n] = '\0';
    r->pos += n;
    text_sanitize(out);
}

/* ---- 帧 ---- */

size_t proto_pack(uint8_t *out, size_t cap, uint8_t type, uint32_t seq,
                  const void *payload, size_t len)
{
    if (len > PROTO_MAX_PAYLOAD)
        return 0;
    struct wbuf w;
    wb_init(&w, out, cap);
    put_u32(&w, PROTO_MAGIC);
    put_u8(&w, PROTO_VERSION);
    put_u8(&w, type);
    put_u16(&w, (uint16_t)len);
    put_u32(&w, seq);
    put_bytes(&w, payload, len);
    return w.err ? 0 : w.len;
}

int proto_unpack_hdr(const uint8_t *in, struct msg_hdr *h)
{
    struct rbuf r;
    rb_init(&r, in, PROTO_HDR_LEN);
    uint32_t magic = get_u32(&r);
    h->version = get_u8(&r);
    h->type    = get_u8(&r);
    h->length  = get_u16(&r);
    h->seq     = get_u32(&r);
    if (magic != PROTO_MAGIC)
        return PROTO_EMAGIC;
    if (h->version != PROTO_VERSION)
        return PROTO_EVERSION;
    if (h->length > PROTO_MAX_PAYLOAD)
        return PROTO_ELENGTH;
    return PROTO_OK;
}

int proto_unpack_udp(const uint8_t *in, size_t n, struct msg_hdr *h, struct rbuf *body)
{
    if (n < PROTO_HDR_LEN || n > PROTO_UDP_MAX)
        return -1;
    if (proto_unpack_hdr(in, h) != PROTO_OK)
        return -1;
    if (!MSG_IS_UDP(h->type) || (size_t)h->length != n - PROTO_HDR_LEN)
        return -1;
    rb_init(body, in + PROTO_HDR_LEN, h->length);
    return 0;
}
