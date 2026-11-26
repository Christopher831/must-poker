#include "common/msem.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

#ifdef __APPLE__

int msem_init(struct msem *m, unsigned value)
{
    static unsigned serial;
    char name[32];
    /* 名字带 pid，避免多个牌桌进程撞名；打开后立刻 unlink，进程被 kill -9 也不会残留 */
    snprintf(name, sizeof name, "/must-%ld-%u", (long)getpid(), serial++);
    m->s = sem_open(name, O_CREAT | O_EXCL, 0600, value);
    if (m->s == SEM_FAILED)
        return -1;
    sem_unlink(name);
    return 0;
}

int msem_post(struct msem *m)    { return sem_post(m->s); }
int msem_destroy(struct msem *m) { return sem_close(m->s); }

int msem_wait(struct msem *m)
{
    int rc;
    while ((rc = sem_wait(m->s)) < 0 && errno == EINTR)
        ;
    return rc;
}

#else

int msem_init(struct msem *m, unsigned value) { return sem_init(&m->s, 0, value); }
int msem_post(struct msem *m)                 { return sem_post(&m->s); }
int msem_destroy(struct msem *m)              { return sem_destroy(&m->s); }

int msem_wait(struct msem *m)
{
    int rc;
    while ((rc = sem_wait(&m->s)) < 0 && errno == EINTR)
        ;
    return rc;
}

#endif
