/* pot.h —— 主池 / 边池的划分 */
#ifndef MUST_POT_H
#define MUST_POT_H

#include <stdint.h>

#define POT_MAX 8

struct side_pot {
    uint32_t amount;
    int      eligible[POT_MAX];    /* 有资格争这个池的座位 */
    int      n;
};

/* contrib[i]：i 号座位本手一共放进去多少；live[i]：i 号没弃牌。
 * 返回池的个数。只有一个人有资格的池就是“没人跟的多余下注”，应退还给他。 */
int pots_build(const uint32_t *contrib, const int *live, int nseats, struct side_pot *out);

#endif
