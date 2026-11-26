#include "game/eval.h"

static uint32_t pack(int cat, const int *k, int n)
{
    uint32_t v = (uint32_t)cat;
    for (int i = 0; i < 5; i++)
        v = (v << 4) | (uint32_t)(i < n ? k[i] : 0);
    return v;
}

uint32_t eval5(const card_t c[5])
{
    int cnt[13] = { 0 };
    unsigned mask = 0;
    int flush = 1;
    for (int i = 0; i < 5; i++) {
        cnt[card_rank(c[i])]++;
        mask |= 1u << card_rank(c[i]);
        if (card_suit(c[i]) != card_suit(c[0]))
            flush = 0;
    }

    /* 先按张数、再按点数从大到小排：葫芦 KKK22 排成 {K, 2}，一对 99AQ3 排成 {9, A, Q, 3} */
    int key[5], n = 0;
    for (int k = 4; k >= 1; k--)
        for (int r = 12; r >= 0; r--)
            if (cnt[r] == k)
                key[n++] = r;

    int straight = -1;                             /* 顺子的最大点数 */
    if (n == 5) {
        if (key[0] - key[4] == 4)
            straight = key[0];
        else if (mask == 0x100Fu)                  /* A2345：A 当 1 用，最大的是 5 */
            straight = 3;
    }

    if (straight >= 0)
        return pack(flush ? HAND_STRAIGHT_FLUSH : HAND_STRAIGHT, &straight, 1);
    if (cnt[key[0]] == 4)
        return pack(HAND_QUADS, key, n);
    if (cnt[key[0]] == 3 && cnt[key[1]] == 2)
        return pack(HAND_FULL, key, n);
    if (flush)
        return pack(HAND_FLUSH, key, n);
    if (cnt[key[0]] == 3)
        return pack(HAND_TRIPS, key, n);
    if (cnt[key[0]] == 2 && cnt[key[1]] == 2)
        return pack(HAND_TWO_PAIR, key, n);
    if (cnt[key[0]] == 2)
        return pack(HAND_PAIR, key, n);
    return pack(HAND_HIGH, key, n);
}

uint32_t eval_best(const card_t *c, int n)
{
    uint32_t best = 0;
    card_t h[5];
    for (int a = 0; a < n - 4; a++)
        for (int b = a + 1; b < n - 3; b++)
            for (int d = b + 1; d < n - 2; d++)
                for (int e = d + 1; e < n - 1; e++)
                    for (int f = e + 1; f < n; f++) {
                        h[0] = c[a]; h[1] = c[b]; h[2] = c[d]; h[3] = c[e]; h[4] = c[f];
                        uint32_t v = eval5(h);
                        if (v > best)
                            best = v;
                    }
    return best;
}

const char *eval_name(uint32_t v)
{
    switch (eval_category(v)) {
    case HAND_STRAIGHT_FLUSH: return ((v >> 16) & 0xF) == 12 ? "皇家同花顺" : "同花顺";
    case HAND_QUADS:          return "四条";
    case HAND_FULL:           return "葫芦";
    case HAND_FLUSH:          return "同花";
    case HAND_STRAIGHT:       return "顺子";
    case HAND_TRIPS:          return "三条";
    case HAND_TWO_PAIR:       return "两对";
    case HAND_PAIR:           return "一对";
    default:                  return "高牌";
    }
}
