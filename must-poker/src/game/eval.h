/* eval.h —— 牌型判定 */
#ifndef MUST_EVAL_H
#define MUST_EVAL_H

#include "game/cards.h"

enum {
    HAND_HIGH = 0, HAND_PAIR, HAND_TWO_PAIR, HAND_TRIPS, HAND_STRAIGHT,
    HAND_FLUSH, HAND_FULL, HAND_QUADS, HAND_STRAIGHT_FLUSH
};

/* 返回可以直接比大小的牌力值：[类别 4 位][关键点数 5×4 位]，越大越强，相等即平分。 */
uint32_t eval5(const card_t c[5]);
uint32_t eval_best(const card_t *c, int n);    /* n = 5..7，取最好的五张 */

static inline int eval_category(uint32_t v) { return (int)(v >> 20); }
const char *eval_name(uint32_t v);

#endif
