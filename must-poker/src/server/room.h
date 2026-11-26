/* room.h —— 房间号：六位数，独一无二。纯逻辑，能直接做白盒测试。
 *
 * 不拿桌号当房间号：桌号只有 16 个，散了就给下一桌用，旧的邀请会把人带到别人桌上。
 * 所以房间号是随机的，不仅和现有的桌子不重复，也不和最近用过的重复。 */
#ifndef MUST_ROOM_H
#define MUST_ROOM_H

#include "common/proto.h"
#include "game/cards.h"

#define ROOM_RECENT 256

struct room_pool { uint32_t recent[ROOM_RECENT]; unsigned n; };

/* in_use(room) 返回非 0 表示有桌子正用着这个号 */
uint32_t room_pick(struct room_pool *p, struct rng *rng, int (*in_use)(uint32_t room));

#endif
