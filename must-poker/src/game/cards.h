/* cards.h —— 牌、随机数、洗牌 */
#ifndef MUST_CARDS_H
#define MUST_CARDS_H

#include <stddef.h>
#include <stdint.h>

typedef uint8_t card_t;         /* 0..51：点数 = c % 13（0 是 2，12 是 A），花色 = c / 13 */
#define CARD_NONE 0xFF

static inline int card_rank(card_t c) { return c % 13; }
static inline int card_suit(card_t c) { return c / 13; }   /* 0♣ 1♦ 2♥ 3♠ */
static inline int card_valid(card_t c) { return c < 52; }

const char *card_text(card_t c, char buf[16]);   /* "A♠"，未知牌是 "??" */
const char *card_ansi(card_t c, char buf[32]);   /* 同上，红心方块染红 */
card_t card_parse(const char *s);                /* "As" "Td" → 牌，非法返回 CARD_NONE（测试用） */

/* ---- 随机数 ----
 * 正式对局每次洗牌都直接向 /dev/urandom 要字节，进程里不留任何状态。
 * 不能用 srand() + rand()：随机数状态会被 fork 一起复制，
 * 两张同时开的牌桌会洗出一模一样的牌。 */
struct rng {
    int      from_os;
    uint64_t state;
};
void     rng_init_os(struct rng *r);
void     rng_init_seed(struct rng *r, uint64_t seed);   /* 测试用，结果可复现 */
uint32_t rng_u32(struct rng *r);
uint32_t rng_below(struct rng *r, uint32_t n);          /* 均匀的 [0, n) */

struct deck { card_t c[52]; int pos; };
void   deck_shuffle(struct deck *d, struct rng *r);     /* Fisher–Yates */
card_t deck_draw(struct deck *d);

#endif
