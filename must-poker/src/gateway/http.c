#include "gateway/http.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

static int copy_range(char *dst, size_t cap, const char *s, size_t n)
{
    if (n >= cap)
        return -1;
    memcpy(dst, s, n);
    dst[n] = '\0';
    return 0;
}

static int is_head(const char *s, size_t n, const char *name)
{
    return strlen(name) == n && strncasecmp(s, name, n) == 0;
}

int http_parse(const char *buf, size_t n, struct http_req *r)
{
    size_t end = 0;
    for (size_t i = 3; i < n && i < HTTP_HEAD_MAX; i++)
        if (buf[i] == '\n' && buf[i - 1] == '\r' && buf[i - 2] == '\n' && buf[i - 3] == '\r') {
            end = i + 1;
            break;
        }
    if (end == 0)
        return n >= HTTP_HEAD_MAX ? -431 : 0;
    if (memchr(buf, '\0', end))
        return -400;

    memset(r, 0, sizeof *r);

    /* 请求行：方法 SP 路径 SP 版本 */
    const char *line = buf, *eol = memchr(buf, '\r', end);
    const char *sp1 = memchr(line, ' ', (size_t)(eol - line));
    if (!sp1)
        return -400;
    const char *sp2 = memchr(sp1 + 1, ' ', (size_t)(eol - sp1 - 1));
    if (!sp2 || (size_t)(eol - sp2 - 1) != 8 || memcmp(sp2 + 1, "HTTP/1.", 7) != 0)
        return -400;
    int minor = sp2[8] - '0';
    if (minor != 0 && minor != 1)
        return -505;
    if (copy_range(r->method, sizeof r->method, line, (size_t)(sp1 - line)) < 0)
        return -405;
    size_t plen = (size_t)(sp2 - sp1 - 1);
    const char *q = memchr(sp1 + 1, '?', plen);
    if (q)
        plen = (size_t)(q - sp1 - 1);
    if (copy_range(r->path, sizeof r->path, sp1 + 1, plen) < 0)
        return -414;

    /* 一行一个头，空行结束 */
    int body = 0;
    for (line = eol + 2; line < buf + end - 2; line = eol + 2) {
        eol = memchr(line, '\r', (size_t)(buf + end - line));
        if (!eol || eol[1] != '\n')
            return -400;
        const char *colon = memchr(line, ':', (size_t)(eol - line));
        if (!colon || colon == line)
            return -400;
        size_t nlen = (size_t)(colon - line);
        const char *v = colon + 1, *ve = eol;
        while (v < ve && (*v == ' ' || *v == '\t'))
            v++;
        while (ve > v && (ve[-1] == ' ' || ve[-1] == '\t'))
            ve--;
        size_t vlen = (size_t)(ve - v);

        char *dst = NULL;
        size_t cap = 0;
        if (is_head(line, nlen, "Host"))                        { dst = r->host;       cap = sizeof r->host; }
        else if (is_head(line, nlen, "Origin"))                 { dst = r->origin;     cap = sizeof r->origin; }
        else if (is_head(line, nlen, "Upgrade"))                { dst = r->upgrade;    cap = sizeof r->upgrade; }
        else if (is_head(line, nlen, "Connection"))             { dst = r->connection; cap = sizeof r->connection; }
        else if (is_head(line, nlen, "Sec-WebSocket-Key"))      { dst = r->ws_key;     cap = sizeof r->ws_key; }
        else if (is_head(line, nlen, "Sec-WebSocket-Version"))  { dst = r->ws_version; cap = sizeof r->ws_version; }
        else if (is_head(line, nlen, "If-None-Match"))          { dst = r->etag;       cap = sizeof r->etag; }
        else if (is_head(line, nlen, "X-Real-IP"))              { dst = r->real_ip;    cap = sizeof r->real_ip; }
        else if (is_head(line, nlen, "Content-Length"))         { body |= !(vlen == 1 && v[0] == '0'); }
        else if (is_head(line, nlen, "Transfer-Encoding"))      { body = 1; }
        if (dst && copy_range(dst, cap, v, vlen) < 0)
            dst[0] = '\0';                 /* 长得离谱的值当作没有 */
    }
    if (body)
        return -413;                       /* 我们不接收请求体，留着它会和下一个请求混在一起 */
    r->keep_alive = minor == 1 ? !http_has_token(r->connection, "close")
                               : http_has_token(r->connection, "keep-alive");
    return (int)end;
}

int http_path_ok(const char *path)
{
    if (path[0] != '/')
        return 0;
    for (const char *p = path; *p; p++) {
        int ok = (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') ||
                 *p == '/' || *p == '.' || *p == '_' || *p == '-';
        if (!ok)
            return 0;                      /* 连 % 也不放行，不存在“解码后才变成 ..” */
        if (*p == '/' && (p[1] == '.' || p[1] == '/'))
            return 0;                      /* ..、隐藏文件、空路径段 */
    }
    return 1;
}

const char *http_mime(const char *path)
{
    static const struct { const char *ext, *type; } T[] = {
        { ".html", "text/html; charset=utf-8" },
        { ".css", "text/css; charset=utf-8" },
        { ".js", "text/javascript; charset=utf-8" },
        { ".svg", "image/svg+xml" },
        { ".png", "image/png" },
        { ".webp", "image/webp" },
        { ".ico", "image/x-icon" },
        { ".woff2", "font/woff2" },
        { ".json", "application/json; charset=utf-8" },
        { ".webmanifest", "application/manifest+json; charset=utf-8" },
        { ".txt", "text/plain; charset=utf-8" },
    };
    const char *dot = strrchr(path, '.');
    for (size_t i = 0; dot && i < sizeof T / sizeof T[0]; i++)
        if (strcmp(dot, T[i].ext) == 0)
            return T[i].type;
    return "application/octet-stream";
}

const char *http_reason(int status)
{
    switch (status) {
    case 101: return "Switching Protocols";
    case 200: return "OK";
    case 304: return "Not Modified";
    case 400: return "Bad Request";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 413: return "Content Too Large";
    case 414: return "URI Too Long";
    case 426: return "Upgrade Required";
    case 431: return "Request Header Fields Too Large";
    case 503: return "Service Unavailable";
    case 505: return "HTTP Version Not Supported";
    default:  return "Error";
    }
}

int http_has_token(const char *list, const char *token)
{
    size_t n = strlen(token);
    for (const char *p = list; *p;) {
        while (*p == ' ' || *p == ',' || *p == '\t')
            p++;
        size_t k = strcspn(p, ", \t");
        if (k == n && strncasecmp(p, token, n) == 0)
            return 1;
        p += k;
    }
    return 0;
}

int http_same_origin(const struct http_req *r)
{
    if (!r->origin[0])
        return 1;
    const char *h = strstr(r->origin, "://");
    return h && strcasecmp(h + 3, r->host) == 0;
}
