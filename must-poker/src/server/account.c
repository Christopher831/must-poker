#include "server/account.h"
#include "common/util.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define ACCOUNTS_MAX 4096
#define PBKDF2_ITERS 20000          /* 一次约 10 毫秒。大厅是单线程，再高就会让别人感觉到卡 */
#define FAILS_MAX    5
#define LOCK_MS      30000

static struct account g_acct[ACCOUNTS_MAX];
static int  g_n;
static char g_path[256];

/* 每行：名字 筹码 参赛 夺冠 [机器人 迭代次数 盐 摘要]，没设密码时后两项是 - */
int accounts_open(const char *datadir)
{
    snprintf(g_path, sizeof g_path, "%s/accounts.txt", datadir);
    FILE *f = fopen(g_path, "r");
    if (!f)
        return errno == ENOENT ? 0 : -1;      /* 第一次运行还没有文件 */
    char line[256];
    while (g_n < ACCOUNTS_MAX && fgets(line, sizeof line, f)) {
        struct account a;
        char salt[2 * SALT_LEN + 1] = "", hash[2 * SHA256_LEN + 1] = "";
        memset(&a, 0, sizeof a);
        int k = sscanf(line, "%31s %u %u %u %u %u %32s %64s", a.name, &a.chips, &a.games, &a.wins,
                       &a.bot, &a.iters, salt, hash);
        if (k < 4)
            continue;
        if (a.iters > 0 && (k != 8 || hex_decode(salt, a.salt, SALT_LEN) < 0 ||
                            hex_decode(hash, a.hash, SHA256_LEN) < 0)) {
            fclose(f);                        /* 密码那几列坏了：不能当成“没设密码”放行 */
            errno = EINVAL;
            return -1;
        }
        g_acct[g_n++] = a;
    }
    fclose(f);
    return 0;
}

int accounts_save(void)
{
    char tmp[300];
    snprintf(tmp, sizeof tmp, "%s.tmp", g_path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return -1;
    for (int i = 0; i < g_n; i++) {
        const struct account *a = &g_acct[i];
        char salt[2 * SALT_LEN + 1] = "-", hash[2 * SHA256_LEN + 1] = "-";
        if (a->iters > 0) {
            hex_encode(a->salt, SALT_LEN, salt);
            hex_encode(a->hash, SHA256_LEN, hash);
        }
        /* 押金加回去再存：万一大厅中途崩溃，下次启动时没打完的比赛自动等于已退报名费 */
        fprintf(f, "%s %u %u %u %u %u %s %s\n", a->name, a->chips + a->escrow, a->games, a->wins,
                a->bot, a->iters, salt, hash);
    }
    int bad = ferror(f);
    if (fclose(f) != 0 || bad)                /* 磁盘满了：留着旧文件，别用写了一半的换掉它 */
        return -1;
    return rename(tmp, g_path);               /* 原子替换，不会留下写了一半的文件 */
}

struct account *account_find(const char *name)
{
    for (int i = 0; i < g_n; i++)
        if (strcmp(g_acct[i].name, name) == 0)
            return &g_acct[i];
    return NULL;
}

struct account *account_add(const char *name, uint32_t chips, int (*busy)(const struct account *))
{
    struct account *a = NULL;
    if (g_n < ACCOUNTS_MAX) {
        a = &g_acct[g_n++];
    } else {
        for (int i = 0; i < g_n && !a; i++)
            if (g_acct[i].games == 0 && g_acct[i].escrow == 0 && !busy(&g_acct[i]))
                a = &g_acct[i];
        if (!a)
            return NULL;
    }
    memset(a, 0, sizeof *a);
    str_copy(a->name, sizeof a->name, name);
    a->chips = chips;
    return a;
}

int accounts_top(struct account **out, int max)
{
    int n = 0;
    for (int i = 0; i < g_n; i++) {
        if (g_acct[i].bot)
            continue;
        uint32_t v = g_acct[i].chips + g_acct[i].escrow;
        int k = n;
        while (k > 0 && out[k - 1]->chips + out[k - 1]->escrow < v)
            k--;
        if (k >= max)
            continue;
        for (int j = (n < max ? n : max - 1); j > k; j--)
            out[j] = out[j - 1];
        out[k] = &g_acct[i];
        if (n < max)
            n++;
    }
    return n;
}

/* ---- 密码 ---- */

int account_set_password(struct account *a, const char *password)
{
    if (os_random(a->salt, sizeof a->salt) < 0)
        return -1;
    a->iters = PBKDF2_ITERS;
    pbkdf2_sha256(password, strlen(password), a->salt, sizeof a->salt, a->iters, a->hash);
    return 0;
}

int account_check(struct account *a, const struct m_login *m, uint64_t now, const char **why)
{
    if (m->secret_kind == SECRET_KEY) {
        uint8_t key[LOGIN_KEY_LEN];
        if (a->has_key && hex_decode(m->secret, key, sizeof key) == 0 &&
            equal_ct(key, a->key, sizeof key))
            return 0;
        *why = "登录已失效，请重新输入密码";
        return -1;
    }
    if (a->iters == 0)
        return 0;                             /* 这个账户没设密码 */
    if (now < a->locked_until) {
        *why = "密码输错太多次，请半分钟后再试";
        return -1;
    }
    uint8_t h[SHA256_LEN];
    if (m->secret_kind == SECRET_PASSWORD) {
        pbkdf2_sha256(m->secret, strlen(m->secret), a->salt, sizeof a->salt, a->iters, h);
        if (equal_ct(h, a->hash, sizeof h)) {
            a->fails = 0;
            return 0;
        }
        if (++a->fails >= FAILS_MAX) {
            a->fails = 0;
            a->locked_until = now + LOCK_MS;
        }
    }
    *why = m->secret_kind == SECRET_PASSWORD ? "密码不对" : "这个名字设了密码，请输入密码";
    return -1;
}

void account_new_key(struct account *a)
{
    a->has_key = os_random(a->key, sizeof a->key) == 0;
}
