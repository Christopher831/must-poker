#include "server/worker.h"
#include "common/net.h"
#include "common/util.h"

#include <errno.h>
#include <signal.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* ---- 消费者 ---- */

static void send_udp(struct worker *w, const struct sockaddr_in *to, uint32_t *seq,
                     uint8_t type, const struct job *j)
{
    uint8_t pkt[PROTO_UDP_MAX];
    size_t n = proto_pack(pkt, sizeof pkt, type, ++*seq, j->data, j->len);
    if (n > 0 && sendto(w->fd, pkt, n, 0, (const struct sockaddr *)to, sizeof *to) < 0 && !w->warned) {
        /* 网卡没路由、系统没授权等都会失败。直播发不出去不影响牌局，只提醒一次。 */
        w->warned = 1;
        LOGW("UDP %s 发送失败：%s（牌局不受影响）", msg_name(type), strerror(errno));
    }
}

static void run_job(struct worker *w, const struct job *j)
{
    switch (j->kind) {
    case JOB_SNAPSHOT: send_udp(w, &w->live, &w->live_seq, MSG_SNAPSHOT, j);        break;
    case JOB_DANMAKU:  send_udp(w, &w->live, &w->live_seq, MSG_DANMAKU, j);         break;
    case JOB_STATUS:   send_udp(w, &w->lobby, &w->status_seq, MSG_TABLE_STATUS, j); break;
    case JOB_HISTORY:
        if (w->history) {
            fwrite(j->data, 1, j->len, w->history);
            fflush(w->history);        /* 每手落盘一次，进程被 kill -9 也只丢最后一手 */
        }
        break;
    default:
        break;
    }
}

static void *worker_main(void *arg)
{
    struct worker *w = arg;
    for (;;) {
        msem_wait(&w->items);          /* 队列空时睡在这里，不占 CPU */

        struct job j;
        pthread_mutex_lock(&w->mu);
        j = w->q[w->head];             /* 锁里只拷贝，I/O 全部放在锁外 */
        w->head = (w->head + 1) % JOBQ_CAP;
        w->count--;
        pthread_mutex_unlock(&w->mu);

        if (j.kind == JOB_STOP)
            return NULL;
        run_job(w, &j);
    }
}

/* ---- 生产者 ---- */

/* 队列满时腾一个位置：丢最旧的快照 / 弹幕 / 上报，它们很快会被新的覆盖；
 * 牌谱要尽量保住，只有全是牌谱时才丢最旧的一条。调用时已持有锁。 */
static void drop_oldest(struct worker *w)
{
    int victim = 0;
    for (int i = 0; i < w->count; i++)
        if (w->q[(w->head + i) % JOBQ_CAP].kind != JOB_HISTORY) {
            victim = i;
            break;
        }
    for (int i = victim; i > 0; i--)
        w->q[(w->head + i) % JOBQ_CAP] = w->q[(w->head + i - 1) % JOBQ_CAP];
    w->head = (w->head + 1) % JOBQ_CAP;
    w->count--;
    w->dropped++;
}

void worker_push(struct worker *w, enum job_kind kind, const void *data, size_t len)
{
    int replaced = 0;
    pthread_mutex_lock(&w->mu);
    if (w->count == JOBQ_CAP) {
        drop_oldest(w);
        replaced = 1;
    }
    struct job *j = &w->q[(w->head + w->count) % JOBQ_CAP];
    j->kind = (uint8_t)kind;
    if (len > sizeof j->data)
        len = sizeof j->data;
    j->len = (uint16_t)len;
    if (len > 0)
        memcpy(j->data, data, len);
    w->count++;
    pthread_mutex_unlock(&w->mu);

    if (!replaced)                     /* 丢一个补一个，任务总数没变，信号量就不能再加 */
        msem_post(&w->items);
}

uint32_t worker_dropped(struct worker *w)
{
    pthread_mutex_lock(&w->mu);
    uint32_t n = w->dropped;
    pthread_mutex_unlock(&w->mu);
    return n;
}

int worker_start(struct worker *w, unsigned table_id, uint16_t lobby_port,
                 const char *mcast_if, const char *history_path)
{
    memset(w, 0, sizeof *w);
    w->fd = mcast_sender(mcast_if);
    if (w->fd < 0)
        return -1;
    mcast_addr(&w->live, table_id);
    addr_make(&w->lobby, "127.0.0.1", lobby_port);
    w->history = fopen(history_path, "a");
    if (!w->history)
        LOGW("打不开牌谱文件 %s：%s", history_path, strerror(errno));
    if (pthread_mutex_init(&w->mu, NULL) != 0 || msem_init(&w->items, 0) < 0)
        return -1;

    /* 信号只交给游戏线程处理：先屏蔽再建线程（新线程继承屏蔽字），然后恢复 */
    sigset_t all, old;
    sigfillset(&all);
    pthread_sigmask(SIG_BLOCK, &all, &old);
    int rc = pthread_create(&w->thread, NULL, worker_main, w);
    pthread_sigmask(SIG_SETMASK, &old, NULL);
    return rc == 0 ? 0 : -1;
}

void worker_stop(struct worker *w)
{
    worker_push(w, JOB_STOP, NULL, 0);
    pthread_join(w->thread, NULL);
    pthread_mutex_destroy(&w->mu);
    msem_destroy(&w->items);
    if (w->history)
        fclose(w->history);
    close(w->fd);
}
