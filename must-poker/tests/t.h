/* t.h —— 极简断言 */
#ifndef MUST_T_H
#define MUST_T_H

#include <stdio.h>

static int t_run, t_bad;

#define CHECK(cond) do {                                                    \
        t_run++;                                                            \
        if (!(cond)) {                                                      \
            t_bad++;                                                        \
            if (t_bad <= 20)                                                \
                printf("  失败 %s:%d  %s\n", __FILE__, __LINE__, #cond);    \
        }                                                                   \
    } while (0)

#define CHECK_EQ(a, b) do {                                                 \
        long long t_a = (long long)(a), t_b = (long long)(b);               \
        t_run++;                                                            \
        if (t_a != t_b) {                                                   \
            t_bad++;                                                        \
            if (t_bad <= 20)                                                \
                printf("  失败 %s:%d  %s = %lld，期望 %s = %lld\n",         \
                       __FILE__, __LINE__, #a, t_a, #b, t_b);               \
        }                                                                   \
    } while (0)

#define RUN(fn) do {                                                        \
        int t_before = t_bad;                                               \
        fn();                                                               \
        printf("  %s %s\n", t_bad == t_before ? "通过" : "失败", #fn);      \
    } while (0)

static int t_report(void)
{
    printf("  共 %d 个断言，失败 %d 个\n", t_run, t_bad);
    return t_bad ? 1 : 0;
}

#endif
