<!-- SPDX-License-Identifier: MPL-2.0 -->
# 上车测试指南（0.3.6）

> 开发者自签名版本。修改主机软件有变砖风险，请在驻车状态下测试。
> 本应用只读取总线上媒体功能块的曲目文字和车机的娱乐文字，往仪表的导航绘图区写文字；
> 不写编码、不刷固件。退出或关闭设置后，它会清空绘图区并还给原厂导航。

## 原理

手机音乐 App 打开“车载歌词”后，会把**当前这句歌词**当成歌名发给车机，
所以 iDrive 多媒体那里原本显示歌名的位置会一句一句地显示歌词。
Lyrics 做的就是**找到车机里的这个“歌名”**，然后用 HUDTerminal（MOST 82/00，
指南针用的那个绘图区）把它显示在仪表上。

车机里“歌名”可能出现在两类地方，这一版**同时盯着**：

| 来源 | 在哪里 | 日志里的样子 |
| --- | --- | --- |
| MOST | AuxiliaryInput（24）的 TrackPosition 0x434 和 iAP2 0xCE4，播放器（31/32）的 0x434 和 0x200 里的字符串；另外每 20 秒主动询问一次（设置 **Ask the media FBlocks**） | `most 24.53.CE4 #1` |
| 车辆数据 | NBT Manager 的 `entertainment.*.statusMetaInfo` 等 6 项 | `cds entertainment.md.statusMetaInfo` |

每个文字来源都会打分。**一直在变的、像歌名的**分数高，会被自动选中显示到仪表上。
（0.3.0 去掉了手动选来源，0.2 里手动选过的会自动忘掉。）

**0.3.6 的变化（按应用商店审核的要求）**：

- 不再读 QNX 的 PPS（`/pps`），也不再在 `/dev/shmem`、`/tmp` 等目录里找封面。
  0.2.2～0.3.5 实车上自动选中的是 PPS 里 CarPlay 的 `MediaItemTitle`，**这一版去掉了它**，
  所以要在车上确认歌词现在从 MOST（`most 24.xx.CE4` 或 `most 24.xx.434`）或车辆数据过来（见下面的步骤）。
- MOST 只接收上面这几个功能和播放控制要用的几个功能（不再接收总线上的所有消息）。
  安装时审核页上的 MOST 权限会变短，需要重新确认。
- 普通日志里只写文字从哪来、多长，**不写文字内容，也不写十六进制**；文字内容只在 **Debug log** 打开时写。
- 设置 **Read PPS objects** 去掉了；**Automatic source** 里的 `pps` 去掉了，以前选了 `pps` 的会按 `auto` 处理
  （日志 `source auto (stored: no longer a choice)`）。

## 0.3.0：中控屏变成音乐页

“当前 / 来源 / 日志”三个页签去掉了，中控屏现在是一个音乐页：

| 位置 | 内容 | 从哪来 |
| --- | --- | --- |
| 左边 | 紫色渐变加 ♪（0.3.6 起**不再显示封面**） | |
| 右上 | `正在播放`／`已暂停`，右边三个按钮：上一首、播放/暂停、下一首 | MOST：CarPlay 播放器（24.70）的 TrackTime 0xC8E 在走就是播放，停了 2.5 秒就算暂停 |
| 上一句（暗） | 刚唱过的那句 | |
| 当前这句（大字） | 新的一句从下往上淡入；最多两行，再长末尾显示 … | 和仪表上的是同一句 |
| 波形 | 72 根紫→粉→橙的条，播放时跳动，暂停时落平 | **模拟的**：车机不给 App 任何音频数据，跟着歌曲节奏随机生成，每首歌不一样 |

0.3.6 起音乐页**没有封面、歌名、歌手、专辑和进度条**：这些以前是从 PPS 读的，这一版不读 PPS 了。
暂停会晚最多 2.5 秒才显示出来。换歌是看播放器的 TrackPosition 0x434 有没有变。

没开车载歌词时，大字那里会提示“在音乐 App 里打开‘车载歌词’……”。没有音乐时显示“等待音乐”。

字体：安装包里带的思源黑体（Noto Sans SC 的子集，常用简繁汉字 + 日文假名 + 西文，约 1 万字）
**只用在中控屏的音乐页上**，所以中控屏上歌词里的常用字都能显示。
**仪表用的是它自己的字库**，安装包里的字体管不到仪表：仪表上没有的字会显示成 `?`
（下面步骤里专门测一下中文和日文歌）。

### 播放控制（上一首／下一首已在实车验证；暂停／播放 0.3.5 按“切换”处理）

- 旋钮左右转：在三个按钮之间移动（播放键外的紫色光圈、或上下首按钮后面的浅色圆底表示当前按钮）；按下旋钮：按下这个按钮。
- 旋钮左右拨（推）：直接上一首／下一首。触摸屏可以直接点。
- 短按 BACK：退出。

指令走 MOST，发给正在播放的 CarPlay 播放器（AuxiliaryInput 24.70）。固件里有这些功能的名字
（DeckStatusAuxIn 0x200、AuxIn_NextTrackPosition 0xC90、AuxIn_PreviousTrackPosition 0xC91），
但**参数格式没有资料**，所以程序会：

1. **跟 iDrive 学**：你用方向盘或 iDrive 自带的界面暂停、播放、切歌时，iDrive 会发指令给播放器。
   Lyrics 看到指令后，如果 2.5 秒内歌曲播放／换了歌（暂停要等 TrackTime 停，所以是 5 秒内），就记住这条指令（日志 `control pause: 200 0 02 (iDrive sent it, then paused), kept`）。
2. **没学到时自己试**：按按钮会依次试几种候选指令，每次看 3 秒内歌曲有没有变化（暂停是 5.5 秒）。
   没变化屏幕上会短暂提示“播放器没有响应”，下次自动换下一种；有用的就记住。

**实车结果**：

- **下一首／上一首（0.3.3 起可用）**：`24.70 434` 的 Increment／Decrement（op 3／4），参数 `00000001`。
  生效后保存为“已验证”（`controls` 文件里行尾带 ` ok`），之后不会再被别的指令替换。
- **暂停／播放（0.3.4 的日志）**：`24.70 CCF "hu:play"` 是**切换**，每发一次就在暂停和播放之间切一下；
  `"hu:pause"` 完全没用。所以 0.3.4 里只有碰巧发了 `hu:play` 的那次才有反应，连按时才“有时成功”。
- **0.3.5 的做法**：暂停和播放都发 `hu:play`，但只在需要的时候发：在播放时按暂停才发，暂停时按播放才发；
  刚按过（3 秒内、手机还没回报）就按刚才要求的状态算，所以连按不会来回切。
  已经是那个状态时什么也不发（日志 `control pause: already paused, nothing sent`）。
  0.3.4 碰巧记成“有效”的 `hu:pause` 会在启动时自动忘掉；CD0～CDF（iDrive 转给 CarPlay 的触摸和旋钮）都不再学。
- **0.3.6**：播放／暂停／换歌改为看 MOST（TrackTime 和 TrackPosition），不再看 PPS，**这一版要重新验证**。
  以前学到的、不在安装包 MOST 权限里的指令会在启动时自动忘掉（日志 `… forgotten (not a function the package may send to)`）。

**请这样测**：

1. 用 CarPlay 放歌，打开 Lyrics。
2. 在 Lyrics 界面上按一次暂停，等 3 秒；按一次播放，等 3 秒。重复两三次。
3. 再试试快速连按暂停／播放，看最后的状态是不是跟按钮一致。
4. 再按几次下一首／上一首，看歌词和右上的状态是否跟着变。
5. 带回日志：看 `control pause: …`、`control play: …`、`control next: …` 这几行。

### 语言

默认跟随 NBT Manager 的语言（NBT Manager 设为“自动”时跟随 iDrive 的语言）。
设置里的 **Language** 可以手动选：auto / en / zh / ja / de / fr（意大利语、西班牙语跟随 auto）。

## 需要的文件

| 文件 | 用途 |
| --- | --- |
| `lyrics-0.3.6.nbt` | 安装包，已用指南针的开发者密钥签名 |

和指南针用同一把开发者密钥（指纹 `2e7e 0e68 201e 965b`），车上已经加过，**不用再加密钥**。

## 步骤

1. 车上已经装好 NBT Manager，手机 App 已和车配对，指南针的开发者密钥已经在车上（装指南针时加过）。
2. **安装**：把 `lyrics-0.3.6.nbt` 传到手机，在 App 里导入并安装。
   车机的审核页会列出权限：后台运行、MOST 总线（只接收 82/00、52/00 和 24/31/32 的几个功能，
   向 82/00 和 24/31/32 的几个功能发送）、车辆数据（娱乐系统的文字）。确认安装。
3. **先用演示模式确认仪表能显示**：设置 **Demo lyrics** 设为 on，启动 Lyrics。
   仪表导航区会轮流显示几句演示歌词，其中第三句比较长，会向左滚动。看到了就说明显示这一半没问题，再把 Demo 改回 off。
4. **真实测试**：手机连 CarPlay，打开音乐 App 的“车载歌词”（QQ 音乐、网易云、酷狗都有），播放一首歌。
   确认 iDrive 多媒体界面的歌名在一句一句变。
5. **启动 Lyrics**，看中控屏的音乐页（见上面的表）。确认：
   - **歌词有没有出来**（这一版不读 PPS，最关键）；日志里 `showing source …` 是哪一个来源（`most 24.xx.CE4`、`most 24.xx.434` 还是 `cds …`）；
   - 歌词和仪表上的是否同步；
   - 右上是否显示“正在播放”，在手机上暂停后 3 秒内是否变成“已暂停”、波形是否落平；
   - 换歌时日志里有没有 `another song`；
   - 动画卡不卡（波形每秒 25 帧，换句时有 0.28 秒的淡入）。
6. **仪表的 `?`**：分别放一首**中文**歌和一首**日文**歌（歌词里有假名），开着车载歌词各听一两句，
   拍下仪表：哪些字显示成了 `?`。中控屏上同一句应该都能显示（那里用的是安装包里的字体）。
   仪表显示 `?` 是仪表自己的字库没有这个字，不是程序出错；把照片和那句歌词一起带回来。
7. **和指南针一起用**：在 NBT Manager 里把 Compass 和 Lyrics **都打开**（都是启动状态），放歌，
   再在 iDrive 里开、关一次导航。确认：仪表上两个应用的内容不会互相闪烁、覆盖后不恢复；
   导航开着时 Lyrics 让开（日志 `another client draws on the cluster`）；关掉其中一个后另一个还能正常显示。
   带回这段时间两个应用的日志。

仪表上没有歌词时：把设置 **Cluster layout** 改成 `classic` 再试，不行再试 `plane`，带日志回来
（日志里的 `cluster:` 行说明仪表的状态）。

短按 BACK 退出。

## 设置

| 设置 | 默认 | 说明 |
| --- | --- | --- |
| Lyrics in the cluster | on | 关掉就不往仪表发 |
| Automatic source | auto | 自动选择时只考虑 most / cds 中的一种（以前存的 `pps` 按 auto 处理） |
| Cluster text field | top | 文字放在导航区的哪一行（top / middle / small） |
| Width in Chinese chars | 9 | 仪表那一栏放得下几个汉字（英文字母和数字按半个汉字算）。超过就滚动。最后一个字被挡住就调小，右边空着就调大 |
| Long lines | scroll | 放不下的长句：`scroll` 先停 1.2 秒，再每 0.4 秒向左移一个字，滚到句尾就停住，直到下一句（不循环）；`fast` 每 0.25 秒一个字；`slow` 每 0.6 秒一个字；`pages` 不滚动，每 3 秒翻一页，停在最后一页 |
| When there is no title | blank | 歌名为空时清空仪表（blank）还是保留上一句（keep） |
| Ask the media FBlocks | on | 每 20 秒主动向 24/31/32 询问曲目信息 |
| Cluster layout | auto | 同指南针：auto / classic / plane |
| Demo lyrics | off | 演示歌词 |
| Language | auto | 界面语言：auto 跟随 NBT Manager／iDrive；en / zh / ja / de / fr |
| Debug log | off | 把找到的文字内容、发到仪表的文字、车辆数据的值和每条媒体消息的来源和长度写进日志（不写十六进制；量大，只在排查时开） |

## 请带回来的东西

1. 中控音乐页和仪表的照片或视频（放歌时拍，最好有一次换句）。
2. **日志**：手机 App 里 Lyrics 的日志（应用日志和 service 日志都要）。重点是：
   - `new MOST text 24.53.CE4 #1 (op c, from 0180, 25 bytes, encoding 00)`：在 MOST 的哪里找到了文字（普通日志不写内容）
   - `media player: 24.70 at …`、`before playing / paused / another song …`：播放器和它的状态
   - `control …`：按钮发了什么、有没有效果（**最关键**）；`button from the screen: …`：按键到了后台但太晚
   - `before paused / before another song …` 和 `… with no command seen on MOST …`：歌曲变化前总线上的指令
   - `media player: 24.70 at …`：找到的播放器；`media command seen: …`：iDrive 发给播放器的指令
   - `control …`：按钮发了什么、有没有效果、学到了什么
   - `fonts: Noto Sans SC (any character)`：字体加载成功；如果是 `built in (common characters)`，说明这台车的 NBT Manager 不支持随包文件，生僻字会显示不出来
   - `ui: N frames in 10 s: drawing … us, showing … us`（打开 **Debug log** 才有）：每帧画图用的时间，判断动画卡不卡
   - `showing source …` / `cluster text: N cells, …`：发到仪表的是哪个来源、多长（打开 Debug log 才写内容）
3. 歌词没出来、显示了不对的文字、或觉得卡：把 **Debug log** 设为 on，放一首歌 1 分钟再带日志回来
   （这时日志里有歌词的文字，分享前注意）。
4. 第 6 步仪表上 `?` 的照片，和第 7 步两个应用一起用时的情况。

## 测完以后

- 想随车启动：NBT Manager 设置里对 Lyrics 打开 "Start with the car on"（只启动后台服务）。
- 想关掉：**Lyrics in the cluster** 改为 off，或在 NBT Manager 里停止/卸载。

## 重新打包

```sh
# 需要 ../sdk（release/sdk.ref 指定的提交，含子模块）和 ../manager
make -C ../sdk toolchain            # 只需一次
make -j"$(nproc)" host test test-asan check-static-init   # 电脑上的测试
python3 tools/make_ttf.py           # 只在改字符表时：重做 assets/fonts
make -j"$(nproc)" native native-check
make APP_KEY=keys/compass-signing-key.pem APP_VERSION=0.3.6 APP_SEQ=3006 package
```

`APP_SEQ` 每次发布必须比上一次大，车机才会当作更新。
已经打好的包也可以只换签名：`sh tools/resign.sh build/lyrics-0.3.6.nbt keys/compass-signing-key.pem`。
