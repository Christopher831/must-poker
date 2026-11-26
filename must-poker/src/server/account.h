/* account.h —— 账户与排行榜。只有大厅进程读写，所以不需要任何锁。 */
#ifndef MUST_ACCOUNT_H
#define MUST_ACCOUNT_H

#include "common/messages.h"
#include "common/hash.h"

#define SALT_LEN 16

struct account {
    char     name[NAME_CAP];
    uint32_t chips;             /* 可用筹码 */
    uint32_t escrow;            /* 已报名、比赛还没结束的押金 */
    uint32_t games, wins;
    uint32_t bot;               /* 机器人账户：不上排行榜，真人不能用 */

    /* 密码只存 PBKDF2(盐, 密码)，文件泄露了也拿不到原文。iters = 0 表示没设密码。 */
    uint32_t iters;
    uint8_t  salt[SALT_LEN], hash[SHA256_LEN];

    /* 以下只在内存里 */
    uint8_t  key[LOGIN_KEY_LEN];   /* 这次登录发出去的重登密钥 */
    int      has_key;
    int      fails;                /* 连续输错密码的次数 */
    uint64_t locked_until;
};

int  accounts_open(const char *datadir);
int  accounts_save(void);
struct account *account_find(const char *name);
/* 满了就换掉一个从没参赛、也没人在用（busy 返回 0）的账户；一个都换不出来返回 NULL */
struct account *account_add(const char *name, uint32_t chips, int (*busy)(const struct account *));
int  accounts_top(struct account **out, int max);                       /* 真人，按筹码从多到少 */

int  account_set_password(struct account *a, const char *password);     /* 0 = 成功 */
/* 按 LOGIN 里的凭据核对。0 = 通过；-1 = 不通过，*why 是给人看的原因 */
int  account_check(struct account *a, const struct m_login *m, uint64_t now, const char **why);
void account_new_key(struct account *a);

#endif
