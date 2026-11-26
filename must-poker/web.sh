#!/bin/bash
# 一键启动网页版：游戏服务器 + 网关，然后用浏览器打开 http://localhost:6932
#   ./web.sh            只让本机访问
#   ./web.sh lan        同一个局域网的手机、电脑也能访问
cd "$(dirname "$0")" || exit 1
make -s || exit 1
BIND=127.0.0.1
[ "$1" = lan ] && BIND=0.0.0.0

./bin/server -i 127.0.0.1 -b 127.0.0.1 -d data -t 25 -w 5000 &
SERVER=$!
sleep 0.4
./bin/gateway -i 127.0.0.1 -b "$BIND" &
GATEWAY=$!
trap 'kill -TERM $GATEWAY 2>/dev/null; kill -TERM $SERVER 2>/dev/null; wait 2>/dev/null' EXIT INT TERM
wait $GATEWAY
