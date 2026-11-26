#include "common/hash.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

static uint32_t rol(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }
static uint32_t ror(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static uint32_t load32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void store32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

/* 两种摘要的补位规则一样：0x80、若干个 0、8 字节大端的比特长度 */
static size_t pad_tail(const uint8_t *tail, size_t rest, uint64_t total, uint8_t out[128])
{
    size_t len = rest + 9 <= 64 ? 64 : 128;
    memset(out, 0, 128);
    if (rest > 0)
        memcpy(out, tail, rest);
    out[rest] = 0x80;
    uint64_t bits = total * 8;
    store32(out + len - 8, (uint32_t)(bits >> 32));
    store32(out + len - 4, (uint32_t)bits);
    return len;
}

/* ---- SHA-1 ---- */

static void sha1_block(uint32_t h[5], const uint8_t *p)
{
    uint32_t w[80];
    for (int i = 0; i < 16; i++)
        w[i] = load32(p + 4 * i);
    for (int i = 16; i < 80; i++)
        w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);

    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20)      { f = (b & c) | (~b & d);          k = 0x5A827999; }
        else if (i < 40) { f = b ^ c ^ d;                   k = 0x6ED9EBA1; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
        else             { f = b ^ c ^ d;                   k = 0xCA62C1D6; }
        uint32_t t = rol(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = rol(b, 30);
        b = a;
        a = t;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
}

void sha1(const void *data, size_t n, uint8_t out[SHA1_LEN])
{
    uint32_t h[5] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };
    const uint8_t *p = data;
    size_t i = 0;
    for (; n - i >= 64; i += 64)
        sha1_block(h, p + i);
    uint8_t tail[128];
    size_t len = pad_tail(p + i, n - i, n, tail);
    for (size_t k = 0; k < len; k += 64)
        sha1_block(h, tail + k);
    for (int k = 0; k < 5; k++)
        store32(out + 4 * k, h[k]);
}

/* ---- SHA-256 ---- */

static const uint32_t K256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

static const uint32_t H256[8] = {
    0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19
};

static void sha256_block(uint32_t h[8], const uint8_t *p)
{
    uint32_t w[64], s[8];
    for (int i = 0; i < 16; i++)
        w[i] = load32(p + 4 * i);
    for (int i = 16; i < 64; i++) {
        uint32_t a = w[i - 15], b = w[i - 2];
        w[i] = w[i - 16] + (ror(a, 7) ^ ror(a, 18) ^ (a >> 3)) + w[i - 7] +
               (ror(b, 17) ^ ror(b, 19) ^ (b >> 10));
    }
    memcpy(s, h, sizeof s);
    for (int i = 0; i < 64; i++) {
        uint32_t e = s[4], a = s[0];
        uint32_t t1 = s[7] + (ror(e, 6) ^ ror(e, 11) ^ ror(e, 25)) + ((e & s[5]) ^ (~e & s[6])) +
                      K256[i] + w[i];
        uint32_t t2 = (ror(a, 2) ^ ror(a, 13) ^ ror(a, 22)) +
                      ((a & s[1]) ^ (a & s[2]) ^ (s[1] & s[2]));
        s[7] = s[6]; s[6] = s[5]; s[5] = s[4];
        s[4] = s[3] + t1;
        s[3] = s[2]; s[2] = s[1]; s[1] = s[0];
        s[0] = t1 + t2;
    }
    for (int i = 0; i < 8; i++)
        h[i] += s[i];
}

/* 从某个中间状态继续：HMAC 的前 64 字节固定，PBKDF2 要用它几万次，只算一次就好 */
static void sha256_from(const uint32_t start[8], uint64_t before, const void *data, size_t n,
                        uint8_t out[SHA256_LEN])
{
    uint32_t h[8];
    memcpy(h, start, sizeof h);
    const uint8_t *p = data;
    size_t i = 0;
    for (; n - i >= 64; i += 64)
        sha256_block(h, p + i);
    uint8_t tail[128];
    size_t len = pad_tail(p + i, n - i, before + n, tail);
    for (size_t k = 0; k < len; k += 64)
        sha256_block(h, tail + k);
    for (int k = 0; k < 8; k++)
        store32(out + 4 * k, h[k]);
}

void sha256(const void *data, size_t n, uint8_t out[SHA256_LEN])
{
    sha256_from(H256, 0, data, n, out);
}

struct hmac_state { uint32_t in[8], out[8]; };

static void hmac_init(struct hmac_state *s, const void *key, size_t klen)
{
    uint8_t k[64] = { 0 }, pad[64];
    if (klen > sizeof k)
        sha256(key, klen, k);
    else if (klen > 0)
        memcpy(k, key, klen);
    memcpy(s->in, H256, sizeof H256);
    memcpy(s->out, H256, sizeof H256);
    for (int i = 0; i < 64; i++)
        pad[i] = k[i] ^ 0x36;
    sha256_block(s->in, pad);
    for (int i = 0; i < 64; i++)
        pad[i] = k[i] ^ 0x5c;
    sha256_block(s->out, pad);
}

static void hmac_run(const struct hmac_state *s, const void *data, size_t n, uint8_t out[SHA256_LEN])
{
    uint8_t inner[SHA256_LEN];
    sha256_from(s->in, 64, data, n, inner);
    sha256_from(s->out, 64, inner, sizeof inner, out);
}

void hmac_sha256(const void *key, size_t klen, const void *data, size_t n, uint8_t out[SHA256_LEN])
{
    struct hmac_state s;
    hmac_init(&s, key, klen);
    hmac_run(&s, data, n, out);
}

void pbkdf2_sha256(const void *pass, size_t plen, const void *salt, size_t slen,
                   unsigned iters, uint8_t out[SHA256_LEN])
{
    struct hmac_state s;
    uint8_t first[128], u[SHA256_LEN];
    if (slen > sizeof first - 4)
        slen = sizeof first - 4;
    memcpy(first, salt, slen);
    store32(first + slen, 1);              /* 第 1 个（也是唯一一个）分组 */
    hmac_init(&s, pass, plen);
    hmac_run(&s, first, slen + 4, u);
    memcpy(out, u, SHA256_LEN);
    for (unsigned i = 1; i < iters; i++) {
        hmac_run(&s, u, sizeof u, u);
        for (int k = 0; k < SHA256_LEN; k++)
            out[k] ^= u[k];
    }
}

/* ---- 编码 ---- */

size_t base64_encode(const void *data, size_t n, char *out, size_t cap)
{
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const uint8_t *p = data;
    size_t need = (n + 2) / 3 * 4, o = 0;
    if (need + 1 > cap)
        return 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)p[i] << 16;
        if (i + 1 < n) v |= (uint32_t)p[i + 1] << 8;
        if (i + 2 < n) v |= p[i + 2];
        out[o++] = T[v >> 18 & 63];
        out[o++] = T[v >> 12 & 63];
        out[o++] = i + 1 < n ? T[v >> 6 & 63] : '=';
        out[o++] = i + 2 < n ? T[v & 63] : '=';
    }
    out[o] = '\0';
    return o;
}

void hex_encode(const void *data, size_t n, char *out)
{
    static const char H[] = "0123456789abcdef";
    const uint8_t *p = data;
    for (size_t i = 0; i < n; i++) {
        out[2 * i] = H[p[i] >> 4];
        out[2 * i + 1] = H[p[i] & 15];
    }
    out[2 * n] = '\0';
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int hex_decode(const char *s, void *out, size_t n)
{
    uint8_t *o = out;
    if (strlen(s) != 2 * n)
        return -1;
    for (size_t i = 0; i < n; i++) {
        int a = hex_val(s[2 * i]), b = hex_val(s[2 * i + 1]);
        if (a < 0 || b < 0)
            return -1;
        o[i] = (uint8_t)(a << 4 | b);
    }
    return 0;
}

int equal_ct(const void *a, const void *b, size_t n)
{
    const uint8_t *x = a, *y = b;
    uint8_t d = 0;
    for (size_t i = 0; i < n; i++)
        d |= x[i] ^ y[i];
    return d == 0;
}

int os_random(void *buf, size_t n)
{
    int fd = open("/dev/urandom", O_RDONLY);
    size_t got = 0;
    while (fd >= 0 && got < n) {
        ssize_t k = read(fd, (uint8_t *)buf + got, n - got);
        if (k > 0)
            got += (size_t)k;
        else if (k < 0 && errno == EINTR)
            continue;
        else
            break;
    }
    if (fd >= 0)
        close(fd);
    return got == n ? 0 : -1;
}
