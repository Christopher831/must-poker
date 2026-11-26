#include "common/util.h"
#include "gateway/gateway.h"
#include "gateway/gwproto.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void usage(const char *prog)
{
    fprintf(stderr,
            "用法：%s [选项]\n"
            "  -l 端口   等浏览器的端口，默认 %d\n"
            "  -b IP     只在这个地址上监听，默认所有网卡（前面有 nginx 时填 127.0.0.1）\n"
            "  -h 主机   大厅在哪，默认 127.0.0.1      -p 端口   默认 %d\n"
            "  -w 目录   网页文件，默认 web/public\n"
            "  -i IP     从哪块网卡收直播，要和服务器的 -i 一致\n"
            "  -B 路径   机器人程序，默认和网关在同一个目录\n"
            "  -x        前面有反向代理，限流按 X-Real-IP 算\n"
            "  -H 秒     浏览器断开后会话留多久，默认 60\n"
            "  -A 秒     比赛中断开多久后，轮到时立刻代为过牌 / 弃牌，默认 15\n"
            "  -L 秒     比赛中断开多久算人走了（机器人桌上真人都走了就关），默认 30\n",
            prog, MUST_WEB_PORT, MUST_PORT);
}

int main(int argc, char **argv)
{
    struct gw_cfg cfg = {
        .listen_port = MUST_WEB_PORT, .bind_ip = "", .host = "127.0.0.1", .port = MUST_PORT,
        .webroot = "web/public", .mcast_if = "", .trust_proxy = 0, .hold_s = 60, .auto_s = 15, .leave_s = 30
    };
    const char *slash = strrchr(argv[0], '/');
    snprintf(cfg.bot_path, sizeof cfg.bot_path, "%.*s/bot",
             slash ? (int)(slash - argv[0]) : 1, slash ? argv[0] : ".");
    int c;
    opterr = 0;
    while ((c = getopt(argc, argv, "l:b:h:p:w:i:B:xH:A:L:")) != -1) {
        switch (c) {
        case 'l': cfg.listen_port = (uint16_t)atoi(optarg);            break;
        case 'b': str_copy(cfg.bind_ip, sizeof cfg.bind_ip, optarg);   break;
        case 'h': str_copy(cfg.host, sizeof cfg.host, optarg);         break;
        case 'p': cfg.port = (uint16_t)atoi(optarg);                   break;
        case 'w': str_copy(cfg.webroot, sizeof cfg.webroot, optarg);   break;
        case 'i': str_copy(cfg.mcast_if, sizeof cfg.mcast_if, optarg); break;
        case 'B': str_copy(cfg.bot_path, sizeof cfg.bot_path, optarg); break;
        case 'x': cfg.trust_proxy = 1;                                 break;
        case 'H': cfg.hold_s = atoi(optarg);                           break;
        case 'A': cfg.auto_s = atoi(optarg);                           break;
        case 'L': cfg.leave_s = atoi(optarg);                          break;
        default:  usage(argv[0]); return 2;
        }
    }
    if (cfg.listen_port == 0 || cfg.port == 0 || cfg.hold_s <= 0 || cfg.auto_s < 0 || cfg.leave_s < 0) {
        usage(argv[0]);
        return 2;
    }
    return gateway_run(&cfg);
}
