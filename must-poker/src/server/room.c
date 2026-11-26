#include "server/room.h"

uint32_t room_pick(struct room_pool *p, struct rng *rng, int (*in_use)(uint32_t room))
{
    for (;;) {                                 /* 90 万个号里最多占着两百多个，几乎一次就中 */
        uint32_t room = ROOM_MIN + rng_below(rng, ROOM_MAX - ROOM_MIN + 1);
        int taken = in_use(room);
        for (int i = 0; i < ROOM_RECENT && !taken; i++)
            taken = p->recent[i] == room;
        if (!taken) {
            p->recent[p->n++ % ROOM_RECENT] = room;
            return room;
        }
    }
}
