/* table.h —— 牌桌进程（大厅 fork 出来的子进程） */
#ifndef MUST_TABLE_H
#define MUST_TABLE_H

#include "common/conn.h"
#include "server/config.h"

#include <netinet/in.h>

struct table_player {
    uint32_t id, token;
    char     name[NAME_CAP];
    int      is_bot;
    struct sockaddr_in peer;        /* TCP 对端，用来核对 UDP 心跳的来源 IP */
    struct conn *conn;              /* 指向大厅里的那条连接；fork 之后这是子进程自己的一份拷贝 */
};

struct table_args {
    const struct server_cfg *cfg;
    uint8_t id;
    uint8_t max_seats;
    uint32_t room;                  /* 房间号 */
    char    name[NAME_CAP];
    int     n;
    struct table_player p[SEATS_MAX];
    char    result_path[300];
    char    history_path[300];
};

/* 子进程的退出码，父进程用 WEXITSTATUS 取 [ch6] */
/* EMPTY：机器人桌上真人都走了，提前关闭，名次照样有效 */
enum { TABLE_EXIT_OK = 0, TABLE_EXIT_ABORTED = 2, TABLE_EXIT_ERROR = 3, TABLE_EXIT_EMPTY = 4 };

/* 打完一整场比赛才返回，返回值就是进程退出码。 */
int table_run(struct table_args *args);

#endif
