/* 白盒测试：网关用到的摘要、HTTP 解析、WebSocket 成帧 */
#include "common/hash.h"
#include "common/messages.h"
#include "common/util.h"
#include "gateway/http.h"
#include "gateway/ws.h"
#include "t.h"

#include <stdlib.h>
#include <string.h>

static int hex_is(const uint8_t *d, size_t n, const char *want)
{
    char h[129];
    hex_encode(d, n, h);
    return strcmp(h, want) == 0;
}

/* 测试向量来自 FIPS 180、RFC 4231、RFC 7914 */
static void digests(void)
{
    uint8_t d[32];
    char *a = malloc(1000000);
    memset(a, 'a', 1000000);

    sha1("", 0, d);
    CHECK(hex_is(d, 20, "da39a3ee5e6b4b0d3255bfef95601890afd80709"));
    sha1("abc", 3, d);
    CHECK(hex_is(d, 20, "a9993e364706816aba3e25717850c26c9cd0d89d"));
    sha1("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, d);
    CHECK(hex_is(d, 20, "84983e441c3bd26ebaae4aa1f95129e5e54670f1"));
    sha1(a, 1000000, d);
    CHECK(hex_is(d, 20, "34aa973cd4c4daa4f61eeb2bdbad27316534016f"));

    sha256("", 0, d);
    CHECK(hex_is(d, 32, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    sha256("abc", 3, d);
    CHECK(hex_is(d, 32, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    sha256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, d);
    CHECK(hex_is(d, 32, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
    sha256(a, 1000000, d);
    CHECK(hex_is(d, 32, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));

    hmac_sha256("Jefe", 4, "what do ya want for nothing?", 28, d);
    CHECK(hex_is(d, 32, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"));
    uint8_t key[131];
    memset(key, 0xaa, sizeof key);            /* 比一个分组长的密钥 */
    hmac_sha256(key, sizeof key, "Test Using Larger Than Block-Size Key - Hash Key First", 54, d);
    CHECK(hex_is(d, 32, "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54"));

    pbkdf2_sha256("passwd", 6, "salt", 4, 1, d);
    CHECK(hex_is(d, 32, "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc"));
    pbkdf2_sha256("Password", 8, "NaCl", 4, 80000, d);
    CHECK(hex_is(d, 32, "4ddcd8f60b98be21830cee5ef22701f9641a4418d04c0414aeff08876b34ab56"));
    free(a);
}

/* 长度从 0 到 200 每一种都和“一次一个字节”的朴素实现思路对照：补位的边界最容易错 */
static void digest_padding(void)
{
    /* 已知：sha256 对 55、56、63、64、65 字节的 'a'，分别落在补位的两侧 */
    static const struct { int n; const char *h; } V[] = {
        { 55, "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318" },
        { 56, "b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a" },
        { 63, "7d3e74a05d7db15bce4ad9ec0658ea98e3f06eeecf16b4c6fff2da457ddc2f34" },
        { 64, "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb" },
        { 65, "635361c48bb9eab14198e76ea8ab7f1a41685d6ad62aa9146d301d4f17eb0ae0" },
    };
    char a[65];
    uint8_t d[32];
    memset(a, 'a', sizeof a);
    for (size_t i = 0; i < sizeof V / sizeof V[0]; i++) {
        sha256(a, (size_t)V[i].n, d);
        CHECK(hex_is(d, 32, V[i].h));
    }
}

static void base64_and_hex(void)
{
    static const char *const IN[] = { "", "f", "fo", "foo", "foob", "fooba", "foobar" };
    static const char *const OUT[] = { "", "Zg==", "Zm8=", "Zm9v", "Zm9vYg==", "Zm9vYmE=", "Zm9vYmFy" };
    char b[32];
    for (int i = 1; i < 7; i++) {
        CHECK_EQ(base64_encode(IN[i], strlen(IN[i]), b, sizeof b), strlen(OUT[i]));
        CHECK(strcmp(b, OUT[i]) == 0);
    }
    CHECK_EQ(base64_encode("foobar", 6, b, 8), 0);      /* 放不下 */

    uint8_t d[4];
    CHECK_EQ(hex_decode("00ff10Ab", d, 4), 0);
    CHECK(d[0] == 0 && d[1] == 0xFF && d[2] == 0x10 && d[3] == 0xAB);
    CHECK_EQ(hex_decode("00ff10A", d, 4), -1);
    CHECK_EQ(hex_decode("00ff10Agg", d, 4), -1);
    CHECK_EQ(hex_decode("00ff10Ag", d, 4), -1);
    CHECK(equal_ct("abcd", "abcd", 4) && !equal_ct("abcd", "abce", 4) && !equal_ct("Xbcd", "abcd", 4));
}

static void utf8(void)
{
    CHECK(utf8_ok("") && utf8_ok("abc") && utf8_ok("德州扑克♠") && utf8_ok("\xF0\x9F\x98\x80"));
    CHECK(!utf8_ok("\xE5\xBE"));                  /* 半个汉字 */
    CHECK(!utf8_ok("\x80") && !utf8_ok("\xFF") && !utf8_ok("a\xC3"));
    CHECK(!utf8_ok("\xC0\x80"));                  /* 超长编码的 NUL */
    CHECK(!utf8_ok("\xE0\x80\xAF"));              /* 超长编码的 / */
    CHECK(!utf8_ok("\xED\xA0\x80"));              /* 代理区 */
    CHECK(!utf8_ok("\xF4\x90\x80\x80"));          /* 超过 U+10FFFF */
}

/* ---- WebSocket ---- */

static size_t client_frame(uint8_t *out, int fin, int op, const void *data, size_t n)
{
    uint8_t h[10], mask[4] = { 0x37, 0xfa, 0x21, 0x3d };
    size_t k = ws_head(h, op, n);
    if (!fin)
        h[0] &= 0x7F;
    h[1] |= 0x80;
    memcpy(out, h, k);
    memcpy(out + k, mask, 4);
    for (size_t i = 0; i < n; i++)
        out[k + 4 + i] = ((const uint8_t *)data)[i] ^ mask[i & 3];
    return k + 4 + n;
}

static void ws_handshake(void)
{
    char a[WS_ACCEPT_CAP];
    CHECK_EQ(ws_accept_key("dGhlIHNhbXBsZSBub25jZQ==", a), 0);      /* RFC 6455 1.3 的例子 */
    CHECK(strcmp(a, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") == 0);
    CHECK_EQ(ws_accept_key("", a), -1);
    CHECK_EQ(ws_accept_key("too-short", a), -1);
}

static void ws_frames(void)
{
    static uint8_t in[70000], data[70000], b[70100];
    static const size_t LEN[] = { 0, 1, 125, 126, 127, 4108, 65535, 65536 };
    struct ws_frame f;
    for (size_t i = 0; i < sizeof data; i++)
        data[i] = (uint8_t)(i * 7);
    for (size_t k = 0; k < sizeof LEN / sizeof LEN[0]; k++) {
        size_t n = client_frame(in, 1, WS_BIN, data, LEN[k]);
        memcpy(b, in, n);
        CHECK_EQ(ws_next(b, n, 66000, &f), (int)n);
        CHECK(f.fin && f.op == WS_BIN && f.len == LEN[k] && memcmp(f.data, data, f.len) == 0);
        /* 少任何一个字节都必须说“还没收全”，而且不能动缓冲（不然会解两遍掩码） */
        memcpy(b, in, n);
        for (size_t cut = 0; cut < n; cut += cut < 20 || cut + 20 > n ? 1 : 997) {
            CHECK_EQ(ws_next(b, cut, 66000, &f), 0);
            CHECK(memcmp(b, in, n) == 0);
        }
    }
    /* 粘在一起的两帧一次只取一帧 */
    size_t n = client_frame(in, 1, WS_BIN, "abc", 3);
    size_t m = client_frame(in + n, 1, WS_PING, "x", 1);
    CHECK_EQ(ws_next(in, n + m, 100, &f), (int)n);
    CHECK_EQ(ws_next(in + n, m, 100, &f), (int)m);
    CHECK(f.op == WS_PING && f.len == 1 && f.data[0] == 'x');
}

static void ws_rejects(void)
{
    uint8_t b[300], z[200] = { 0 };
    struct ws_frame f;
    size_t n = client_frame(b, 1, WS_BIN, "abc", 3);
    b[1] &= 0x7F;                                          /* 没带掩码 */
    CHECK_EQ(ws_next(b, n, 100, &f), -WS_PROTOCOL);
    n = client_frame(b, 1, WS_BIN, "abc", 3);
    b[0] |= 0x40;                                          /* RSV 位 */
    CHECK_EQ(ws_next(b, n, 100, &f), -WS_PROTOCOL);
    n = client_frame(b, 0, WS_PING, "x", 1);               /* 控制帧分片 */
    CHECK_EQ(ws_next(b, n, 100, &f), -WS_PROTOCOL);
    n = client_frame(b, 1, WS_PING, z, 126);               /* 控制帧超长 */
    CHECK_EQ(ws_next(b, n, 1000, &f), -WS_PROTOCOL);
    n = client_frame(b, 1, WS_BIN, z, 101);                /* 超过上限：只看长度就该拒绝，不等收全 */
    CHECK_EQ(ws_next(b, 4, 100, &f), -WS_TOO_BIG);
    uint8_t huge[14] = { 0x82, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    CHECK_EQ(ws_next(huge, sizeof huge, 4096, &f), -WS_TOO_BIG);   /* 64 位长度全 1，别溢出 */
}

/* ---- HTTP ---- */

static const char REQ[] =
    "GET /ws?x=1 HTTP/1.1\r\nHost: poker.example:8080\r\nconnection: keep-alive, Upgrade\r\n"
    "UPGRADE: websocket\r\nSec-WebSocket-Key:   dGhlIHNhbXBsZSBub25jZQ==  \r\n"
    "Sec-WebSocket-Version: 13\r\nOrigin: http://poker.example:8080\r\nX-Other: 1\r\n\r\nEXTRA";

static void http_parses(void)
{
    struct http_req r;
    size_t head = sizeof REQ - 1 - 5;
    for (size_t n = 0; n < head; n++)                      /* 请求头任意截断都是“还没收全” */
        CHECK_EQ(http_parse(REQ, n, &r), 0);
    CHECK_EQ(http_parse(REQ, sizeof REQ - 1, &r), (int)head);
    CHECK(strcmp(r.method, "GET") == 0 && strcmp(r.path, "/ws") == 0);
    CHECK(strcmp(r.host, "poker.example:8080") == 0);
    CHECK(strcmp(r.ws_key, "dGhlIHNhbXBsZSBub25jZQ==") == 0 && strcmp(r.ws_version, "13") == 0);
    CHECK(http_has_token(r.connection, "upgrade") && http_has_token(r.upgrade, "WebSocket"));
    CHECK(!http_has_token(r.connection, "up") && !http_has_token("", "upgrade"));
    CHECK(http_same_origin(&r) && r.keep_alive);
    strcpy(r.origin, "https://evil.example");
    CHECK(!http_same_origin(&r));
    strcpy(r.origin, "null");
    CHECK(!http_same_origin(&r));
    r.origin[0] = '\0';
    CHECK(http_same_origin(&r));
}

static int parse(const char *s)
{
    struct http_req r;
    return http_parse(s, strlen(s), &r);
}

static void http_rejects(void)
{
    CHECK_EQ(parse("GARBAGE\r\n\r\n"), -400);
    CHECK_EQ(parse("GET /\r\n\r\n"), -400);
    CHECK_EQ(parse("GET / HTTP/2.0\r\n\r\n"), -400);
    CHECK_EQ(parse("GET / HTTP/1.7\r\n\r\n"), -505);
    CHECK_EQ(parse("LONGMETHOD / HTTP/1.1\r\n\r\n"), -405);
    CHECK_EQ(parse("GET / HTTP/1.1\r\nno colon here\r\n\r\n"), -400);
    CHECK_EQ(parse("GET / HTTP/1.1\r\n: empty\r\n\r\n"), -400);
    CHECK_EQ(parse("POST / HTTP/1.1\r\nContent-Length: 5\r\n\r\nhello"), -413);
    CHECK_EQ(parse("POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n"), -413);
    CHECK(parse("GET / HTTP/1.1\r\nContent-Length: 0\r\n\r\n") > 0);
    CHECK(parse("GET / HTTP/1.0\r\n\r\n") > 0);
    CHECK_EQ(http_parse("GET /\0 HTTP/1.1\r\n\r\n", 20, &(struct http_req){ 0 }), -400);

    static char big[HTTP_HEAD_MAX + 100];
    memset(big, 'a', sizeof big);
    CHECK_EQ(http_parse(big, HTTP_HEAD_MAX - 1, &(struct http_req){ 0 }), 0);
    CHECK_EQ(http_parse(big, HTTP_HEAD_MAX, &(struct http_req){ 0 }), -431);
    char path[400] = "GET /";
    memset(path + 5, 'p', 300);
    strcpy(path + 305, " HTTP/1.1\r\n\r\n");
    CHECK_EQ(parse(path), -414);
}

static void http_paths(void)
{
    static const char *const OK[] = { "/", "/index.html", "/js/proto.js", "/a-b_c/d.1.css", "/404.html" };
    static const char *const BAD[] = {
        "", "index.html", "/../etc/passwd", "/js/../../x", "/./x", "/.git/config", "/js/.env", "//x",
        "/a//b", "/%2e%2e/x", "/a b", "/a\\b", "/a?b", "/\xE4\xB8\xAD", "/a:b", "/~root", "/..", "/js/.."
    };
    for (size_t i = 0; i < sizeof OK / sizeof OK[0]; i++)
        CHECK(http_path_ok(OK[i]));
    for (size_t i = 0; i < sizeof BAD / sizeof BAD[0]; i++)
        CHECK(!http_path_ok(BAD[i]));
    CHECK(strcmp(http_mime("/a.js"), "text/javascript; charset=utf-8") == 0);
    CHECK(strcmp(http_mime("/noext"), "application/octet-stream") == 0);
}

/* ---- 登录消息 ---- */

static void login_secret(void)
{
    uint8_t buf[256];
    struct wbuf w;
    struct rbuf r;
    struct m_login a = { .kind = KIND_HUMAN }, b;
    strcpy(a.name, "小明");

    wb_init(&w, buf, sizeof buf);               /* 不带密码：和旧客户端发的一模一样 */
    enc_login(&w, &a);
    CHECK_EQ(w.len, 1 + 6 + 1);
    rb_init(&r, buf, w.len);
    CHECK_EQ(dec_login(&r, &b), 0);
    CHECK(b.secret_kind == SECRET_NONE && b.secret[0] == '\0');

    a.secret_kind = SECRET_PASSWORD;
    strcpy(a.secret, "意诚格物");
    wb_init(&w, buf, sizeof buf);
    enc_login(&w, &a);
    rb_init(&r, buf, w.len);
    CHECK_EQ(dec_login(&r, &b), 0);
    CHECK(b.secret_kind == SECRET_PASSWORD && strcmp(b.secret, "意诚格物") == 0);
    for (size_t n = 0; n < w.len; n++) {        /* 截断在任何位置，要么正好是旧格式，要么是坏包 */
        rb_init(&r, buf, n);
        CHECK_EQ(dec_login(&r, &b), n == 8 ? 0 : -1);
    }
}

int main(void)
{
    RUN(digests);
    RUN(digest_padding);
    RUN(base64_and_hex);
    RUN(utf8);
    RUN(ws_handshake);
    RUN(ws_frames);
    RUN(ws_rejects);
    RUN(http_parses);
    RUN(http_rejects);
    RUN(http_paths);
    RUN(login_secret);
    return t_report();
}
