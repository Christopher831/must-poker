/* util.h —— 时间、字符串、日志这几样到处都要用的小东西 */
#ifndef MUST_UTIL_H
#define MUST_UTIL_H

#include <stddef.h>
#include <stdint.h>

/* 单调时钟毫秒数。不用 gettimeofday：它会被 NTP 往回拨，倒计时就乱了。 */
uint64_t now_ms(void);
uint64_t now_us(void);

/* 复制字符串，超长时在 UTF-8 字符边界处截断，保证以 \0 结尾。 */
void str_copy(char *dst, size_t cap, const char *src);

/* 把控制字符换成空格。别人的昵称、聊天会显示在我们的终端上，
 * 不过滤的话对方可以塞 ESC 序列清我们的屏。 */
void text_sanitize(char *s);

/* 是合法的 UTF-8 才返回 1 */
int utf8_ok(const char *s);

/* 终端显示宽度：汉字占两格 */
int text_width(const char *s);

/* 往 buf 的 *pos 处追加格式化文本，写满就截断，永远不会越界。 */
void text_append(char *buf, size_t cap, size_t *pos, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));

/* ---- 日志 ----
 * 每行只用一次 write()，大厅和多个牌桌进程同时往一个终端写也不会互相穿插。 */
void log_tag(const char *tag);
void log_quiet(int quiet);
void log_line(const char *level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

#define LOGI(...) log_line("INFO", __VA_ARGS__)
#define LOGW(...) log_line("WARN", __VA_ARGS__)
#define LOGE(...) log_line("ERR ", __VA_ARGS__)

#endif
