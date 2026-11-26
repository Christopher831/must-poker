#ifndef MUST_LOBBY_H
#define MUST_LOBBY_H

#include "server/config.h"

/* 大厅进程主循环，收到 SIGINT / SIGTERM 才返回。 */
int lobby_run(const struct server_cfg *cfg);

#endif
