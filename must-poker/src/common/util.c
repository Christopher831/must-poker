#include "common/util.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

uint64_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

uint64_t now_ms(void) { return now_us() / 1000u; }

int utf8_ok(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        uint32_t cp;
        int more;
        if (*p < 0x80)                { cp = *p;        more = 0; }
        else if ((*p & 0xE0) == 0xC0) { cp = *p & 0x1F; more = 1; }
        else if ((*p & 0xF0) == 0xE0) { cp = *p & 0x0F; more = 2; }
        else if ((*p & 0xF8) == 0xF0) { cp = *p & 0x07; more = 3; }
        else return 0;
        for (int i = 1; i <= more; i++) {
            if ((p[i] & 0xC0) != 0x80)
                return 0;              /* 字符串结尾的 \0 也会走到这里 */
            cp = cp << 6 | (p[i] & 0x3F);
        }
        static const uint32_t MIN[] = { 0, 0x80, 0x800, 0x10000 };
        if (cp < MIN[more] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
            return 0;                  /* 超长编码、代理区都不合法 */
        p += more + 1;
    }
    return 1;
}

int text_width(const char *s)
{
    int w = 0;
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if ((c & 0xC0) != 0x80)        /* 只数每个字符的首字节 */
            w += c >= 0xE0 ? 2 : 1;    /* 三字节及以上（汉字等）算两格 */
    }
    return w;
}

void str_copy(char *dst, size_t cap, const char *src)
{
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1;
        while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80)
            n--;                       /* 退到一个完整字符的开头 */
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

void text_sanitize(char *s)
{
    for (unsigned char *p = (unsigned char *)s; *p; p++) {
        if (*p < 0x20 || *p == 0x7F) {
            *p = ' ';
        } else if (*p == 0xC2 && p[1] >= 0x80 && p[1] <= 0x9F) {
            p[0] = p[1] = ' ';         /* U+0080..U+009F：有的终端把 U+009B 当 CSI */
            p++;
        }
    }
}

void text_append(char *buf, size_t cap, size_t *pos, const char *fmt, ...)
{
    if (*pos + 1 >= cap)
        return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf + *pos, cap - *pos, fmt, ap);
    va_end(ap);
    if (n < 0)
        return;
    *pos += (size_t)n;
    if (*pos >= cap)
        *pos = cap - 1;
}

static char g_tag[32] = "-";
static int  g_quiet;

void log_tag(const char *tag) { str_copy(g_tag, sizeof g_tag, tag); }
void log_quiet(int quiet)     { g_quiet = quiet; }

void log_line(const char *level, const char *fmt, ...)
{
    if (g_quiet && level[0] == 'I')
        return;

    char line[1024];
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);

    size_t pos = 0;
    text_append(line, sizeof line - 1, &pos, "%02d:%02d:%02d %s [%s/%ld] ",
                tm.tm_hour, tm.tm_min, tm.tm_sec, level, g_tag, (long)getpid());
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line + pos, sizeof line - 1 - pos, fmt, ap);
    va_end(ap);
    if (n > 0) {
        pos += (size_t)n;
        if (pos > sizeof line - 2)
            pos = sizeof line - 2;
    }
    line[pos++] = '\n';

    int saved = errno;                 /* 日志不能改掉调用者的 errno */
    ssize_t w = write(STDERR_FILENO, line, pos);
    (void)w;
    errno = saved;
}
