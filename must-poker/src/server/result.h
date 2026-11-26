/* result.h —— 牌桌进程 → 大厅的比赛结果文件
 *
 * fork 之后父子内存互不可见，比赛结果靠文件交接。
 * 账目不能丢，所以不走 UDP 上报；先写临时文件再 rename，大厅要么看到完整结果，要么看不到。
 *
 * 除名次外还带上每条连接的“收缓冲残余”：子进程从 socket 读走、
 * 但还没来得及处理的字节。不交回去的话，大厅接手后会从半帧开始解析。 */
#ifndef MUST_RESULT_H
#define MUST_RESULT_H

#include "common/framer.h"

struct result_player {
    uint32_t id;
    int      place;
    size_t   rx_len;
    uint8_t  rx[FRAMER_CAP];
};

struct table_result {
    int hands;
    int n;
    struct result_player p[SEATS_MAX];
};

int result_save(const char *path, const struct table_result *r);
int result_load(const char *path, struct table_result *r);

#endif
