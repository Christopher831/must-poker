#!/bin/bash
# 把当前代码部署到一台 Linux 服务器：上传源码 → 在服务器上编译、跑白盒测试 → 装到 /opt/must-poker → 重启两个服务。
#   deploy/deploy.sh 用户@主机 [私钥路径]
# 服务器上要有 gcc、make 和免密 sudo。nginx 和证书只配一次，见 nginx.conf.example。
# 注意：重启会断开正在打的牌局（报名费退还），挑没人的时候做。
set -e
HOST=$1 KEY=$2
[ -n "$HOST" ] || { sed -n '2,6p' "$0"; exit 2; }
SSH=(ssh -o BatchMode=yes -o ConnectTimeout=15 -o ServerAliveInterval=10)
[ -n "$KEY" ] && SSH+=(-i "$KEY")
cd "$(dirname "$0")/.."

echo "== 上传"
COPYFILE_DISABLE=1 tar --no-xattrs --exclude=__pycache__ -czf - Makefile src tests web/public deploy |
    "${SSH[@]}" "$HOST" 'rm -rf ~/must-poker-build && mkdir -p ~/must-poker-build && cd ~/must-poker-build && tar xzf -'

echo "== 编译、测试、安装"
"${SSH[@]}" "$HOST" 'bash -s' <<'REMOTE'
set -e
cd ~/must-poker-build
CFLAGS="-O2 -g" make -s
CFLAGS="-O2 -g" make -s test | grep -E "共|失败"

sudo mkdir -p /opt/must-poker
sudo rm -rf /opt/must-poker/new && sudo mkdir -p /opt/must-poker/new/bin
sudo install -m 755 bin/server bin/gateway bin/bot /opt/must-poker/new/bin/
sudo cp -r web/public /opt/must-poker/new/web
sudo find /opt/must-poker/new -name '._*' -delete
sudo chown -R root:root /opt/must-poker/new && sudo chmod -R a+rX /opt/must-poker/new
sudo cp deploy/must-poker-server.service deploy/must-poker-gateway.service /etc/systemd/system/
sudo systemctl daemon-reload

# 先停再换，免得“正在执行的文件”换不掉
sudo systemctl stop must-poker-gateway must-poker-server 2>/dev/null || true
sudo rm -rf /opt/must-poker/bin /opt/must-poker/web
sudo mv /opt/must-poker/new/bin /opt/must-poker/new/web /opt/must-poker/ && sudo rmdir /opt/must-poker/new
sudo systemctl enable --now must-poker-server must-poker-gateway 2>/dev/null
sleep 2.5
systemctl is-active must-poker-server must-poker-gateway
curl -sS -m 5 http://127.0.0.1:6932/healthz
REMOTE
echo "== 好了"
