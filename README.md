# MUST Poker 在线德州扑克

澳门科技大学《网络程序设计》小组项目。服务器、网关、终端客户端都用 C 裸写 POSIX socket，没有第三方库；网页是纯 HTML / CSS / JavaScript。
下注走 TCP，观战直播走 UDP 多播，浏览器通过网关用 WebSocket 接进来。

- 线上试玩：https://mustpoker.online
- 编译、运行、测试、部署：[must-poker/README.md](must-poker/README.md)
- 设计思路：[架构方案.md](架构方案.md)
- 开发中真实遇到的问题：[must-poker/踩坑记录.md](must-poker/踩坑记录.md)
