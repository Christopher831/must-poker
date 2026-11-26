# MUST Poker 在线德州扑克

澳门科技大学《网络程序设计》小组项目。服务器、网关、终端客户端都用 C 裸写 POSIX socket，没有第三方库；网页是纯 HTML / CSS / JavaScript。
线上试玩：https://mustpoker.online 。
设计思路见 [架构方案.md](../架构方案.md)，开发中真实遇到的问题见 [踩坑记录.md](踩坑记录.md)，网页的设计约定见 [web/DESIGN.md](web/DESIGN.md)。

## 快速开始

网页版（浏览器打开 http://localhost:6932 ）：

```bash
./web.sh
```

同一个局域网的手机、电脑也要能打开：

```bash
./web.sh lan
```

终端版（起一台服务器和两个机器人，登录后输入 `join 1` 就开打）：

```bash
./demo.sh 小明
```

分开启动（每行一个终端）：

```bash
./bin/server -i 127.0.0.1
./bin/gateway -i 127.0.0.1             # 网页网关，端口 6932
./bin/bot -n TCP老实人 -s tcp -c 3     # 开一桌，坐满 3 人自动开始
./bin/bot -n UDP莽夫 -s udp            # 加入第一张等人的桌
./bin/client -n 小明                   # 终端玩家；不填 -h 就用 UDP 广播自动找服务器
./bin/spectator -i 127.0.0.1 1         # 终端观战第 1 桌；桌号 0 是全服跑马灯
```

- `-i` 是多播用的网卡，单机演示填 127.0.0.1；服务器、网关、观战端要一致。
- 网页玩家和终端玩家可以坐同一桌。终端里 `join` 后面填桌号或房间号都行；一手打完输入 `show` 亮牌，不理会就是不亮。
- 广播找不到服务器时，用 `./bin/client -h 主机名或IP` 直连。
- `./bin/client -l 30` 会人为丢掉 30% 的 UDP，用来演示牌局不受影响。
- 各程序加 `--help` 看全部参数。

## 目录

| 路径 | 内容 |
|---|---|
| `src/common/proto`、`messages` | 12 字节帧头、序列化、每种消息的字段 |
| `src/common/framer`、`conn` | 从 TCP 字节流切帧（半包、粘包）；收发缓冲 |
| `src/common/net` | 所有 socket 的创建与选项 |
| `src/common/hash` | SHA-1（WebSocket 握手）、PBKDF2-SHA256（密码）、Base64 |
| `src/common/msem` | 信号量封装（macOS 不支持 `sem_init`） |
| `src/game/` | 牌、牌型判定、边池、下注规则。纯逻辑，不碰网络 |
| `src/server/lobby` | 大厅进程：`select` 主循环、`fork`、回收子进程、登录 |
| `src/server/table`、`worker` | 牌桌进程：游戏线程；后台线程（互斥锁 + 信号量） |
| `src/server/account`、`result`、`room` | 账户、排行榜、密码；牌桌 → 大厅的结果文件；房间号 |
| `src/gateway/http`、`ws` | HTTP 请求头解析、WebSocket 握手与成帧 |
| `src/gateway/gateway` | 网关主循环：会话、重放、直播转发、机器人 |
| `src/client/` | 终端客户端、终端观战、机器人、它们共用的网络部分 |
| `web/public/` | 网页。`js/proto.js` 对应 C 的 `messages.c`，`js/router.js` 管跳转，`js/store.js` 管状态 |
| `deploy/` | 部署脚本、systemd 服务、nginx 样例 |
| `tests/` | 白盒、黑盒、浏览器集成测试 |

## 课件对照

代码注释里标了章节，例如 `grep -rn "\[ch6" src` 能列出所有用到第 6 章的地方。

| 课件 | 用在哪里 |
|---|---|
| ch1.2 TCP/IP | 多播 TTL = 1：`net.c` `mcast_sender`；UDP 包小于 MTU：`PROTO_UDP_MAX`；TCP、UDP 同用 6878：`lobby.c` `open_all` |
| ch2.1 基本 socket、数据边界 | `net.c` `tcp_listen` / `tcp_accept`；切帧 `framer.c` `framer_next`；HTTP 按空行切 `http.c` `http_parse`；WebSocket 按长度切 `ws.c` `ws_next`；连上先发 `Hello, MUST!` |
| ch2.2 字节序、地址、端口 | `proto.c` `put_u16` / `put_u32`；网页里 `proto.js` 的 `DataView`（默认大端）；`net.c` `addr_str`；端口 0 由内核分配：`table.c` `open_udp` |
| ch3 UDP | 心跳回送：`lobby.c` / `table.c` `on_udp`；connect 过的 UDP 与 `AF_UNSPEC`：`session.c` `session_udp_to` |
| ch4 DNS | `net.c` `tcp_connect`、`addr_resolve`（`getaddrinfo`）；`lobby.c` `open_all`（`gethostname`） |
| Socket Options | `SO_REUSEADDR`、`TCP_NODELAY`、`SO_KEEPALIVE`、`SO_BROADCAST`、`SO_ERROR`（不阻塞的 connect）、`IP_MULTICAST_TTL`、`IP_MULTICAST_LOOP`、`IP_ADD_MEMBERSHIP`，都在 `net.c` |
| ch6 多进程 | `lobby.c` `spawn_table`（`fork`）、`child_close_others`（该关哪些 fd）、`install_signals`（`sigaction`）、`reap_tables`（`waitpid` + `WNOHANG`）、`finish_table`（`WIFEXITED`）；网关 `add_bot`（`fork` + `exec`）、`reap_bots` |
| ch6 半关闭 | `table.c` `finish_closing`、`session.c` `session_quit`、网关 `web_flush`（先 `shutdown` 再关） |
| ch6 SIGALRM | `net.c` `connect_alarm`（连接超时） |
| ch7 select | `lobby.c` `lobby_run`、`table.c` `wait_io`（超时 = 行动倒计时）、`client.c` `run`（键盘 + TCP + UDP）、`gateway.c` `gateway_run`（浏览器 + 上游 TCP + UDP + 多播） |
| ch8 广播、多播 | 广播发现 `session.c` `discover`；多播直播 `worker.c` `send_udp` → `spectator.c` / `gateway.c` `on_live` |
| ch9 多线程 | `worker.c`：`pthread_create` / `pthread_join`、互斥锁保护队列、信号量计数 |

## 端口与地址

| 用途 | 值 |
|---|---|
| 大厅 TCP、大厅 UDP | 6878（九宫格键盘上的 M-U-S-T） |
| 第 N 桌 UDP（心跳、弹幕） | 6878 + N，被占用时由内核分配 |
| 第 N 桌多播直播 | `239.68.78.N`，端口 5483 + N（L-I-V-E） |
| 全服跑马灯 | `239.68.78.0`，端口 5483 |
| 网页（网关） | 6932（M-W-E-B） |

消息类型最高位为 1 的只能走 UDP，为 0 的只能走 TCP，两边收包都会检查，所以 UDP 上不可能出现下注消息。
0x40～0x5F 是浏览器和网关之间用的，网关绝不会转给大厅。
快照和跑马灯里写着服务器端口：同一台机器上开两台服务器，多播组是同一个，接收端靠它区分。

## 测试

| 类型 | 怎么跑 | 内容 |
|---|---|---|
| 白盒 | `make test` | 穷举 2598960 手牌核对牌型个数、边池、下注规则、随机打 3000 场查筹码守恒、逐字节切帧、字节序、摘要测试向量、HTTP 与 WebSocket 解析 |
| 黑盒（游戏服务器） | `python3 tests/blackbox.py` | 47 个用例：乱发数据、拆包粘包、非法下注、超时、掉线、半关闭、`kill -9`、重启、密码、房间号、亮牌、机器人桌关闭、fd 泄漏等 |
| 黑盒（网关） | `python3 tests/webtest.py` | 50 个用例：路径穿越、慢速攻击、坏 WebSocket 帧、刷新重放、换设备、离开比赛、浏览器走了机器人桌关闭、登录后才能看直播、限流、随机轰炸等 |
| 集成（真浏览器） | `node tests/e2e.mjs` | 42 个用例：登录、所有跳转、房间号和邀请、亮牌、前进后退刷新、断网、两个标签页、换设备、服务器重启、10 种屏幕尺寸、抓包面板、键盘操作等。要装 Chrome 和 Node；`WEBKIT=1` 换成 Safari 的内核（只能在 macOS 上跑） |
| 内存、线程检查 | `make SAN=address`、`make SAN=thread`，再 `python3 tests/webtest.py bin-address` | AddressSanitizer、UBSan、ThreadSanitizer |
| 反向验证 | 见踩坑记录 | 故意删掉关键代码，确认对应用例会失败 |

结果见踩坑记录末尾的“测试结果”。

## 部署

```bash
deploy/deploy.sh 用户@主机 私钥路径
```

脚本会上传源码、在服务器上编译并跑白盒测试、装到 `/opt/must-poker`、重启两个 systemd 服务。账户数据在 `/var/lib/must-poker`，重新部署不会动它。
nginx 和证书只配一次，见 [deploy/nginx.conf.example](deploy/nginx.conf.example)。线上还多两段：www 跳到正式地址；旧地址只把打开网页跳过去，其余照常服务（原因见踩坑记录第 48 条）。

```bash
sudo journalctl -u must-poker-server -u must-poker-gateway -f
```

上面这条在服务器上看日志。重启会断开正在打的牌局（报名费退还）。

## 还没做（可以分工）

| 任务 | 主要涉及 |
|---|---|
| 成就：三次握手、四次挥手、僵尸进程、超时重传 | `table.c`、`web/public/js/store.js` |
| 翻牌 3-2-7 校庆彩蛋（先核对校庆日） | `table.js`、`client.c` |
| Wireshark 解析脚本，抓包直接显示“下注 200” | 新文件（网页里的抓包面板已有同样的效果） |
| Wireshark 抓包截图：三次握手、四次挥手、半关闭、多播 | 报告 |
| 在 Cygwin 上编译运行；终端版两台电脑联机 | 全部 |
| 机器人策略 | `bot.c` `decide` |
| 中、英、葡界面切换 | `client.c`、`web/public/js` |

## 已知限制

- 开打后不能中途加入。终端客户端掉线算离场；网页玩家刷新、断网可以接回来（和机器人打的桌，断开超过 30 秒就关了）。
- 网关重启会断开所有网页玩家（会话只在内存里）。
- 广播、多播只在局域网有效；网页版的直播靠网关在服务器本机收多播再转发。
- 聊天、弹幕、昵称没有内容审核，只有频率限制。
- 上限 128 条连接（含机器人）、16 桌、每桌 6 人；网页会话最多 100 个。
- 两条规则做了简化：庄家位每手顺移一位；几次不足额全下累加起来即使够一次足额加注，也不重新开放加注。

## 字体

`web/public/fonts/` 里是两个字体的子集：[ZCOOL QingKe HuangYou](https://fonts.google.com/specimen/ZCOOL+QingKe+HuangYou)（站酷庆科黄油体）和 [Sofia Sans Semi Condensed](https://fonts.google.com/specimen/Sofia+Sans+Semi+Condensed)，都以 [SIL Open Font License 1.1](https://openfontlicense.org) 发布，取自 Google Fonts。
