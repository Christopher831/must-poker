/* hash.h —— 摘要、Base64、随机字节
 *
 * 只用在两处：WebSocket 握手要 SHA-1 + Base64（RFC 6455 规定的，和安全无关）；
 * 账户密码用 PBKDF2-HMAC-SHA256 加盐保存，文件泄露了也拿不到原文。 */
#ifndef MUST_HASH_H
#define MUST_HASH_H

#include <stddef.h>
#include <stdint.h>

#define SHA1_LEN   20
#define SHA256_LEN 32

void sha1(const void *data, size_t n, uint8_t out[SHA1_LEN]);
void sha256(const void *data, size_t n, uint8_t out[SHA256_LEN]);
void hmac_sha256(const void *key, size_t klen, const void *data, size_t n, uint8_t out[SHA256_LEN]);

/* 输出固定 32 字节（正好一个分组）。迭代次数越多，拿到文件的人暴力猜密码越慢。 */
void pbkdf2_sha256(const void *pass, size_t plen, const void *salt, size_t slen,
                   unsigned iters, uint8_t out[SHA256_LEN]);

/* 返回写入的字符数（不含结尾 \0）；放不下返回 0 */
size_t base64_encode(const void *data, size_t n, char *out, size_t cap);

void hex_encode(const void *data, size_t n, char *out);          /* out 至少 2n+1 */
int  hex_decode(const char *s, void *out, size_t n);             /* 恰好 2n 个十六进制字符才返回 0 */

/* 比较耗时与内容无关：逐字节提前返回的比较会泄露“前几个字节猜对了” */
int  equal_ct(const void *a, const void *b, size_t n);

int  os_random(void *buf, size_t n);                             /* 0 = 成功 */

#endif
