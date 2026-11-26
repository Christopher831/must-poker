#include "common/proto.h"
#include "common/util.h"
#include "server/lobby.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static void usage(const char *prog)
{
    fprintf(stderr,
            "用法：%s [选项]\n"
            "  -p 端口     TCP 与 UDP 端口，默认 %d\n"
            "  -t 秒       每次行动的倒计时，默认 20\n"
            "  -w 毫秒     两手牌之间留多久看结果、选亮不亮牌，默认 3000（开打前也停这么久，最多 5 秒）\n"
            "  -k 手数     每几手涨一次盲注，默认 8\n"
            "  -d 目录     数据目录，默认 data\n"
            "  -i IP       多播使用的网卡（填本机 IP；单机演示填 127.0.0.1）\n"
            "  -b IP       只在这个地址上监听，默认所有网卡（上线时填 127.0.0.1，只让网关连）\n"
            "  -S 种子     固定洗牌种子，仅供测试\n",
            prog, MUST_PORT);
}

int main(int argc, char **argv)
{
    struct server_cfg cfg = {
        .port = MUST_PORT, .turn_ms = 20000, .pause_ms = 3000, .start_ms = 1500,
        .hands_per_level = 8, .buyin = 1000, .start_stack = 1500, .new_account_chips = 10000,
        .seed = 0, .datadir = "data", .mcast_if = "", .bind_ip = ""
    };
    int c;
    opterr = 0;                        /* 参数不对统一打印用法（--help 也走这里） */
    while ((c = getopt(argc, argv, "p:t:w:k:d:i:b:S:h")) != -1) {
        switch (c) {
        case 'p': cfg.port = (uint16_t)atoi(optarg);          break;
        case 't': cfg.turn_ms = atoi(optarg) * 1000;          break;
        case 'w':
            cfg.pause_ms = atoi(optarg);
            cfg.start_ms = cfg.pause_ms < 5000 ? cfg.pause_ms : 5000;
            break;
        case 'k': cfg.hands_per_level = atoi(optarg);         break;
        case 'd': str_copy(cfg.datadir, sizeof cfg.datadir, optarg);   break;
        case 'i': str_copy(cfg.mcast_if, sizeof cfg.mcast_if, optarg); break;
        case 'b': str_copy(cfg.bind_ip, sizeof cfg.bind_ip, optarg);   break;
        case 'S': cfg.seed = strtoull(optarg, NULL, 10);      break;
        default:  usage(argv[0]); return 2;
        }
    }
    if (cfg.port == 0 || cfg.turn_ms <= 0 || cfg.pause_ms < 0 || cfg.hands_per_level <= 0) {
        usage(argv[0]);
        return 2;
    }
    return lobby_run(&cfg);
}
