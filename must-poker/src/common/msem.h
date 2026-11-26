/* msem.h —— 信号量的跨平台薄封装 [ch9]
 *
 * 课件用的是匿名信号量 sem_init()。macOS 上它直接返回 -1 / ENOSYS，
 * 只支持有名信号量 sem_open()。这里统一成一套接口，
 * 其余代码（后台线程的任务队列）不用关心在哪个系统上。 */
#ifndef MUST_MSEM_H
#define MUST_MSEM_H

#include <semaphore.h>

struct msem {
#ifdef __APPLE__
    sem_t *s;
#else
    sem_t  s;
#endif
};

int msem_init(struct msem *m, unsigned value);
int msem_wait(struct msem *m);      /* 自动重试 EINTR */
int msem_post(struct msem *m);
int msem_destroy(struct msem *m);

#endif
