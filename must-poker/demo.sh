#!/bin/bash
# 一键演示：起一台服务器和两个机器人，然后你来打。退出客户端后自动收拾干净。
#   ./demo.sh [昵称]
# 另开一个终端看直播：./bin/spectator -i 127.0.0.1 1
cd "$(dirname "$0")" || exit 1
make -s || exit 1

./bin/server -i 127.0.0.1 -d data 2> data-server.log &
SERVER=$!
trap 'kill $BOT1 $BOT2 2>/dev/null; kill -INT $SERVER 2>/dev/null; wait 2>/dev/null' EXIT
sleep 0.5
if ! kill -0 $SERVER 2>/dev/null; then
    cat data-server.log
    exit 1
fi

./bin/bot -n TCP老实人 -s tcp -c 3 -d 1200 -r 99 > /dev/null 2>&1 &
BOT1=$!
sleep 0.3
./bin/bot -n UDP莽夫 -s udp -d 1200 -r 99 > /dev/null 2>&1 &
BOT2=$!
sleep 0.3

echo "两个机器人已在第 1 桌等你，登录后输入 join 1 就开打。"
echo "服务器日志在 data-server.log"
echo
./bin/client -h 127.0.0.1 -i 127.0.0.1 -n "${1:-玩家}"
