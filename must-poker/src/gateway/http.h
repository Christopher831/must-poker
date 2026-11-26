/* http.h —— 只够用的 HTTP/1.1：解析请求头、检查路径
 *
 * HTTP 也跑在 TCP 字节流上，它的消息边界是“一个空行”（\r\n\r\n）[ch2.1]。 */
#ifndef MUST_HTTP_H
#define MUST_HTTP_H

#include <stddef.h>

#define HTTP_HEAD_MAX 8192

struct http_req {
    char method[8], path[256];          /* path 已去掉 ? 之后的部分 */
    int  keep_alive;
    char host[128], origin[160], upgrade[32], connection[64];
    char ws_key[64], ws_version[8], etag[64], real_ip[48];
};

/* >0 = 请求头总长（含空行）；0 = 还没收全；<0 = 绝对值是该回的状态码 */
int http_parse(const char *buf, size_t n, struct http_req *r);

/* 只放行 /字母数字._-/ 组成、没有以点开头的路径段的路径，所以不可能跳出网页目录 */
int http_path_ok(const char *path);
const char *http_mime(const char *path);
const char *http_reason(int status);

/* 逗号分隔的列表里有没有这一项（不分大小写），例如 Connection: keep-alive, Upgrade */
int http_has_token(const char *list, const char *token);
/* Origin 的主机部分和 Host 一致；没有 Origin（不是浏览器）也算一致 */
int http_same_origin(const struct http_req *r);

#endif
