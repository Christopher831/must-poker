#include "game/pot.h"

static uint32_t min_u32(uint32_t a, uint32_t b) { return a < b ? a : b; }

/* 按“没弃牌的人各自放了多少”分层切：
 *   A 全下 100、B 全下 300、C 跟到 500、D 放了 200 后弃牌
 *   第 1 层 0–100  ：100×4 = 400，A B C 争
 *   第 2 层 100–300：200+200+100 = 500，B C 争（D 的钱留在池里，但没资格赢）
 *   第 3 层 300–500：200，只有 C → 退还 */
int pots_build(const uint32_t *contrib, const int *live, int nseats, struct side_pot *out)
{
    int npots = 0;
    uint32_t floor = 0;

    for (;;) {
        /* 下一层的高度：没弃牌的人里，大于 floor 的最小投入 */
        uint32_t level = 0;
        for (int i = 0; i < nseats; i++)
            if (live[i] && contrib[i] > floor && (level == 0 || contrib[i] < level))
                level = contrib[i];
        if (level == 0)
            break;

        struct side_pot *p = &out[npots++];
        p->amount = 0;
        p->n = 0;
        for (int i = 0; i < nseats; i++) {
            if (contrib[i] > floor)
                p->amount += min_u32(contrib[i], level) - floor;
            if (live[i] && contrib[i] >= level)
                p->eligible[p->n++] = i;
        }
        floor = level;
    }

    /* 弃牌者放的钱超过所有没弃牌的人：并入最后一个池，保证筹码守恒 */
    if (npots > 0)
        for (int i = 0; i < nseats; i++)
            if (contrib[i] > floor)
                out[npots - 1].amount += contrib[i] - floor;
    return npots;
}
