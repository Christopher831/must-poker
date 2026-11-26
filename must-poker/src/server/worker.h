/* worker.h —— 牌桌进程里的后台线程 [ch9]
 *
 *   游戏线程（生产者） --> 任务队列 --> 后台线程（消费者）
 *                        互斥锁保护
 *                        信号量计数
 *
 * 写牌谱要等磁盘，给观众发多播可能卡在网卡上，都不该拖慢发牌。
 * 任务内容按值拷进队列，后台线程永远碰不到牌局状态，所以管筹码的代码一把锁都不用。 */
#ifndef MUST_WORKER_H
#define MUST_WORKER_H

#include "common/msem.h"
#include "common/proto.h"

#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>

enum job_kind {
    JOB_SNAPSHOT,       /* 多播给观众 */
    JOB_DANMAKU,        /* 多播弹幕 */
    JOB_STATUS,         /* UDP 回环上报大厅 */
    JOB_HISTORY,        /* 追加写牌谱文件 */
    JOB_STOP
};

struct job {
    uint8_t  kind;
    uint16_t len;
    uint8_t  data[PROTO_UDP_MAX - PROTO_HDR_LEN];
};

#define JOBQ_CAP 256

struct worker {
    pthread_t       thread;
    pthread_mutex_t mu;
    struct msem     items;              /* 队列里有几个任务 */
    struct job      q[JOBQ_CAP];        /* 环形队列，由 mu 保护 */
    int             head, count;
    uint32_t        dropped;            /* 因队列满被丢弃的任务数，由 mu 保护 */

    /* 以下只有后台线程使用 */
    int                fd;              /* 发多播和上报用的 UDP socket */
    struct sockaddr_in live, lobby;
    uint32_t           live_seq;        /* 直播和上报各编各的号，观战端才能用缺号算丢包 */
    uint32_t           status_seq;
    FILE              *history;
    int                warned;
};

int      worker_start(struct worker *w, unsigned table_id, uint16_t lobby_port,
                      const char *mcast_if, const char *history_path);
void     worker_push(struct worker *w, enum job_kind kind, const void *data, size_t len);
uint32_t worker_dropped(struct worker *w);
void     worker_stop(struct worker *w);     /* 等队列里剩下的活干完再返回 */

#endif
