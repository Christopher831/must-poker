---
name: MUST Poker
description: 手信铁罐：印铁四色平涂、双线边框、地标罐盖；一帧报文就是一件贴了标签的包裹
colors:
  ink: "oklch(0.31 0.055 168)"
  ink-2: "oklch(0.44 0.05 168)"
  mint-0: "oklch(0.965 0.018 168)"
  mint-1: "oklch(0.93 0.034 168)"
  mint-2: "oklch(0.885 0.05 168)"
  mint-3: "oklch(0.82 0.066 168)"
  jade: "oklch(0.545 0.098 167)"
  jade-deep: "oklch(0.46 0.088 167)"
  yolk: "oklch(0.862 0.153 89)"
  yolk-2: "oklch(0.81 0.157 85)"
  yolk-0: "oklch(0.95 0.06 92)"
  red: "oklch(0.555 0.19 29)"
  red-2: "oklch(0.49 0.18 29)"
  paper: "oklch(0.993 0.004 165)"
typography:
  display:
    fontFamily: "HuangYou, PingFang SC, Microsoft YaHei, sans-serif"
    fontSize: "34px"
    fontWeight: 400
    lineHeight: 1.1
  body:
    fontFamily: "Sofia SSC, PingFang SC, HarmonyOS Sans SC, Microsoft YaHei UI, Microsoft YaHei, Noto Sans SC, sans-serif"
    fontSize: "15px"
    fontWeight: 400
    lineHeight: 1.5
  number:
    fontFamily: "Sofia SSC, sans-serif"
    fontSize: "18px"
    fontWeight: 800
rounded:
  s: "8px"
  m: "12px"
  l: "18px"
spacing:
  gutter: "16px"
  panel: "18px"
  grid: "22px"
components:
  button:
    backgroundColor: "{colors.paper}"
    textColor: "{colors.ink}"
    rounded: "{rounded.m}"
    padding: "8px 18px"
    height: "42px"
  button-main:
    backgroundColor: "{colors.yolk}"
    textColor: "{colors.ink}"
    rounded: "{rounded.m}"
  button-main-hover:
    backgroundColor: "{colors.yolk-2}"
  button-danger:
    backgroundColor: "{colors.red}"
    textColor: "{colors.paper}"
    rounded: "{rounded.m}"
  input:
    backgroundColor: "{colors.paper}"
    textColor: "{colors.ink}"
    rounded: "{rounded.m}"
    padding: "8px 12px"
    height: "44px"
  panel:
    backgroundColor: "{colors.paper}"
    textColor: "{colors.ink}"
    rounded: "{rounded.l}"
    padding: "5px"
  tray:
    backgroundColor: "{colors.jade}"
    textColor: "{colors.paper}"
---

# MUST Poker 设计系统

## Overview

网络课讲“封装”，手信铺也讲“封装”。每张牌桌是一只印着澳门地名的铁罐，每一帧报文是一件贴了标签的包裹。
这是一个要用的界面，不是海报：世界只提供字体、配色、疏密和两个招牌动作，布局和控件都是大家认得的样子。

使用场景是教室和宿舍，光线亮，常投影，所以是浅色。

## Colors

- **薄荷绿 mint**：底子。mint-2 是页面底，mint-3 是“没轮到你”的名牌。
- **翠绿 jade**：罐身，也就是台面；jade-deep 只用来印花。
- **墨绿 ink**：文字、描边、顶栏。
- **蛋黄 yolk**：只给两样东西——主按钮、轮到你。罐盖的边圈和墨绿底上的字（品牌、筹码数、选中项）是印刷色，不算信号。
- **朱红 red**：只给全下、危险操作、红心方块。
- 没有第五种信号色。TCP 用空心标签，UDP 用墨绿实心标签，网关用虚线标签。

规则：一屏里同时出现两处蛋黄实底，就说明有一处用错了（等待室里“你”的座位用浅一档的 yolk-0）。

## Typography

- **黄油体（HuangYou）**：只给桌名、页面标题、名次这类 20px 以上的字，单字重，禁止合成粗体。
- **界面文字**：系统中文黑体，西文和数字用 Sofia Sans 半窄体，等宽数字。金额一律千分位、右对齐到同一条线。
- 两个字体文件都是子集，放在 `public/fonts/`。改了标题文案要重新取黄油体子集：把 `public/js` 里出现过的汉字去重，
  拼进 `https://fonts.googleapis.com/css2?family=ZCOOL+QingKe+HuangYou&text=…`，下载返回的 woff2 覆盖 `huangyou.woff2`。两款字体都是 OFL 许可。

## Layout

- 登录页左边只有网站图标和名字，右边只有登录表单；不放介绍、不放别的插画，也不列正在打的比赛。观战从大厅进。
- 最宽 1216px。大厅左边是牌桌列表和聊天，列表右上角是“房间号”输入框；右边 348px 是“开打”和成分表；1020px 以下变单列，“开打”紧跟在列表后面。
- 牌桌页占满一屏：顶栏、台面、右栏（记录 / 聊天 / 牌型，抓包打开时停靠在这里）、底部操作区。
- 台面的牌和名牌按台面自己的大小算（容器查询），下注的位置由 `table.js` 的 `#placeBets` 找空处，保证不压牌、不压名牌。
- 一手打完，操作区问亮不亮牌：“不亮”在前，“亮牌”在后，都是白底；顶上的细条和秒数是剩下的时间。不用蛋黄底，那是“轮到你”。
- 手机上操作区高度固定，轮到你时台面不会跳。抓包只盖台面，操作区永远露着。
- 横屏手机（高度小于 560px）：操作区移到右边。

## Elevation & Depth

层次靠描边：外框 2px 墨绿，内线 1px mint-3，内容停在内线以内。只有对话框、提示条、浮层有一层软阴影。没有渐变、发光、毛玻璃、立体按键。

## Shapes

圆角 8 / 12 / 18px。台面是方一点的罐角（26～58px），里面一圈 4px 蛋黄线、一圈墨绿细线。罐盖是圆的，大号罐盖边圈印字。

## Components

- **按钮**：全站一种形状，2px 描边。主按钮蛋黄，危险朱红，其余白底。没有阴影，按下去下移 1px。悬停色只给有鼠标的设备（`@media (hover: hover)`），触屏上点完不会粘住。
- **名牌**：第一行名字和庄 / 小 / 大的记号，第二行左边动作、右边筹码；高度不变，牌悬在外面，不占位置。轮到谁谁亮（蛋黄），其余压暗。
- **房间号牌**：等待室里一块浅薄荷底、墨绿描边的牌子，上面小字“房间号”，下面 34px 粗体数字，三位一组，旁边是“复制”。数字用界面字体，不用黄油体，念起来不会错。
- **错误**：填错一格，就写在那一格下面（朱红字），光标回到那一格；和某一格无关的才用提示条。
- **牌**：白底描边，左上点数和小花色，右下大花色；牌背墨绿底薄荷小菱形。自己弃掉的牌压暗，不消失；自己亮出来的人，名牌上写“亮牌”。
- **网络成分表**：照食品标签：粗线标题、逐行、数字右对齐。
- **包裹标签**：一帧的五个帧头格（魔数、版本、类型、长度、序号）配对应的原始字节，下面是净含量和字段。
- **罐盖**：`art.js` 的 `lid`（小）、`bigLid`（大，边圈印字）、`landmark`（台面线稿）。画布 96×96，描边 1.8，颜色只取上面的令牌。

招牌动作：
1. **开盖**：等待室的大罐盖在开打时变成台面中央的边圈（View Transitions，`view-transition-name: lid`）。
2. **成分表与拆包裹**：点开就是逐帧。

## Do's and Don'ts

- 要：金额写在按钮上；状态写在固定的格子里；出错说清发生了什么、接下来怎么办。
- 要：新地名补一枚罐盖线描；没有线描的桌名自动用“杏仁饼”盖第一个字。
- 不要：红日加放射线（会联想到旭日旗）；校徽、校名商标；粤语说法。
- 不要：把黄油体用在小字上；给卡片加单侧粗边；用渐变条纹当装饰。
