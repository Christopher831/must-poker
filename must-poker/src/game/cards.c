#include "game/cards.h"
#include "common/hash.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char RANKS[] = "23456789TJQKA";
static const char SUITS[] = "cdhs";
static const char *const SUIT_SYM[4] = { "♣", "♦", "♥", "♠" };

const char *card_text(card_t c, char buf[16])
{
    if (!card_valid(c))
        snprintf(buf, 16, "??");
    else
        snprintf(buf, 16, "%c%s", RANKS[card_rank(c)], SUIT_SYM[card_suit(c)]);
    return buf;
}

const char *card_ansi(card_t c, char buf[32])
{
    char t[16];
    card_text(c, t);
    int red = card_valid(c) && (card_suit(c) == 1 || card_suit(c) == 2);
    snprintf(buf, 32, red ? "\033[1;31m%s\033[0m" : "\033[1m%s\033[0m", t);
    return buf;
}

card_t card_parse(const char *s)
{
    if (!s[0] || !s[1])
        return CARD_NONE;
    const char *r = strchr(RANKS, s[0]);
    const char *t = strchr(SUITS, s[1]);
    if (!r || !t)
        return CARD_NONE;
    return (card_t)((t - SUITS) * 13 + (r - RANKS));
}

/* ---- 随机数 ---- */

void rng_init_os(struct rng *r)
{
    r->from_os = 1;
    r->state = 0;
}

void rng_init_seed(struct rng *r, uint64_t seed)
{
    r->from_os = 0;
    r->state = seed;
}

static void need_random(void *buf, size_t n)
{
    if (os_random(buf, n) < 0) {
        /* 没有随机源就不能发牌：宁可让这张桌崩掉退款，也不能发出可预测的牌 */
        fprintf(stderr, "无法读取 /dev/urandom\n");
        abort();
    }
}

uint32_t rng_u32(struct rng *r)
{
    if (r->from_os) {
        uint32_t v;
        need_random(&v, sizeof v);
        return v;
    }
    /* splitmix64 */
    uint64_t z = (r->state += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return (uint32_t)((z ^ (z >> 31)) >> 32);
}

uint32_t rng_below(struct rng *r, uint32_t n)
{
    /* 直接 % n 会让小的数略多一点，丢掉尾巴上凑不满一轮的部分 */
    uint32_t limit = UINT32_MAX - UINT32_MAX % n;
    uint32_t v;
    do {
        v = rng_u32(r);
    } while (v >= limit);
    return v % n;
}

void deck_shuffle(struct deck *d, struct rng *r)
{
    for (int i = 0; i < 52; i++)
        d->c[i] = (card_t)i;
    for (int i = 51; i > 0; i--) {
        int j = (int)rng_below(r, (uint32_t)i + 1);
        card_t t = d->c[i];
        d->c[i] = d->c[j];
        d->c[j] = t;
    }
    d->pos = 0;
}

card_t deck_draw(struct deck *d)
{
    return d->c[d->pos++];
}
