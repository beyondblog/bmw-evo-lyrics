<!-- SPDX-License-Identifier: MPL-2.0 -->
# 上车测试指南（0.3.0）

> 开发者自签名版本。修改主机软件有变砖风险，请在驻车状态下测试。
> 本应用只读取总线和车机里的文字，往仪表的导航绘图区写文字；
> 不写编码、不刷固件。退出或关闭设置后，它会清空绘图区并还给原厂导航。

## 原理

手机音乐 App 打开“车载歌词”后，会把**当前这句歌词**当成歌名发给车机，
所以 iDrive 多媒体那里原本显示歌名的位置会一句一句地显示歌词。
Lyrics 做的就是**找到车机里的这个“歌名”**，然后用 HUDTerminal（MOST 82/00，
指南针用的那个绘图区）把它显示在仪表上。

车机里“歌名”可能出现在好几个地方，这一版**同时盯着所有地方**，并全部记日志：

| 来源 | 在哪里 | 日志里的样子 |
| --- | --- | --- |
| MOST | 总线上的每一条消息里的字符串；另外每 20 秒主动询问 AuxiliaryInput（24）和播放器（31/32）的 TrackInformation 0x434 和 iAP2 0xCE4 | `most 24.53.CE4 #1` |
| PPS | QNX 的 `/pps`、`/var/pps` 下的对象（iAP2、媒体播放器），名字带 media/iap/carplay/nowplaying 的每 0.5 秒读一次 | `pps /pps/.../nowplaying#title` |
| 车辆数据 | NBT Manager 的 `entertainment.*.statusMetaInfo` 等 6 项 | `cds entertainment.md.statusMetaInfo` |

每个文字来源都会打分。**一直在变的、像歌名的**分数高，会被自动选中显示到仪表上。
（0.2.2 实车验证：自动选中的就是 CarPlay 的 `MediaItemTitle`。0.3.0 去掉了手动选来源，0.2 里手动选过的会自动忘掉。）

## 0.3.0：中控屏变成音乐页

“当前 / 来源 / 日志”三个页签去掉了，中控屏现在是一个音乐页：

| 位置 | 内容 | 从哪来 |
| --- | --- | --- |
| 左边 | 专辑封面；找不到时是紫色渐变加 ♪ | 见下面“封面” |
| 右上 | `波点音乐 · 正在播放`／`已暂停`；最右边小字 `仪表：显示中` | PPS `PlaybackAppName`、`PlaybackStatus` |
| 歌名、歌手 · 专辑 | `我想，我想`／`洪启 · 一个人的旅行` | 车载歌词打开时 `MediaItemArtist` 是 `洪启 — 我想，我想`，拆成歌手和歌名 |
| 上一句（暗） | 刚唱过的那句 | |
| 当前这句（大字） | 新的一句从下往上淡入；最多两行，再长末尾显示 … | 和仪表上的是同一句 |
| 波形 | 72 根紫→粉→橙的条，播放时跳动，暂停时落平 | **模拟的**：车机不给 App 任何音频数据，跟着歌曲节奏随机生成，每首歌不一样 |
| 进度条 | `1:04 ━━━━●──── 3:45`，播放时每帧往前走 | `PlaybackElapsedTimeInMilliseconds`（每 0.5 秒）和 `MediaItemPlaybackDurationInMilliseconds` |

没开车载歌词时，大字那里会提示“在音乐 App 里打开‘车载歌词’……”。没有音乐时显示“等待音乐”。

字体：安装包里带了思源黑体（Noto Sans SC，常用简繁汉字 + 日文假名 + 西文，约 1 万字），
所以歌词里的**任何常用字**都能显示（以前内置字库只有几百个字）。

### 封面

CarPlay 只告诉车机封面的编号和大小（`MediaItemArtworkFileTransferIdentifier`、`MediaItemArtworkSize`，
比如 164 号、88926 字节），**没有告诉存在哪**。所以后台服务会在 `/dev/shmem`、`/tmp`、`/var/tmp`、
`/fs/tmpfs`、`/var` 里找**大小正好相同**的文件（新封面出现后找 3 次：立刻、2 秒后、10 秒后），
找到就显示（JPEG/PNG）。**这一步在车上没验证过**，找不到就显示 ♪，不影响别的。日志里会写：

- `artwork 164: /xxx/yyy (JPEG, ff d8 ff e0; …)`：找到了
- `artwork 164 (88926 bytes): no file of that size (N entries, M ms)`：没找到
- `artwork: an image file …`：第一次搜索时顺带列出的图片文件（帮我判断封面放在哪）
- `artwork: … cannot be listed (…)`：没权限读的目录

## 需要的文件

| 文件 | 用途 |
| --- | --- |
| `lyrics-0.3.0.nbt` | 安装包，已用指南针的开发者密钥签名 |

和指南针用同一把开发者密钥（指纹 `2e7e 0e68 201e 965b`），车上已经加过，**不用再加密钥**。

## 步骤

1. 车上已经装好 NBT Manager，手机 App 已和车配对，指南针的开发者密钥已经在车上（装指南针时加过）。
2. **安装**：把 `lyrics-0.3.0.nbt` 传到手机，在 App 里导入并安装。
   车机的审核页会列出权限：后台运行、MOST 总线（接收所有消息，向 82/24/31/32 发送）、
   车辆数据（娱乐系统的文字）。确认安装。
3. **先用演示模式确认仪表能显示**：设置 **Demo lyrics** 设为 on，启动 Lyrics。
   仪表导航区会轮流显示几句演示歌词，其中第三句比较长，会向左滚动。看到了就说明显示这一半没问题，再把 Demo 改回 off。
4. **真实测试**：手机连 CarPlay，打开音乐 App 的“车载歌词”（QQ 音乐、网易云、酷狗都有），播放一首歌。
   确认 iDrive 多媒体界面的歌名在一句一句变。
5. **启动 Lyrics**，看中控屏的音乐页（见上面的表）。确认：
   - 歌名、歌手、专辑对不对；歌词和仪表上的是否同步；
   - 进度条和时间是否跟着走，暂停时是否停住、波形是否落平；
   - 左边是封面还是 ♪；
   - 动画卡不卡（波形每秒 25 帧，换句时有 0.28 秒的淡入）。

仪表状态（右上角小字）：`显示中` 正常；`暂无内容` 还没找到歌名；`正在测量` 开头几秒正常；
`布局未知` 把设置 **Cluster layout** 改成 `classic` 再试，不行再试 `plane`；
`没有绘图终端` / `MOST 未连接` / `没有 MOST 通道` 说明这条路走不通，带日志回来；
`原厂导航在画，等待中` 原厂导航在用这块区域。

长按返回键退出。

## 设置

| 设置 | 默认 | 说明 |
| --- | --- | --- |
| Lyrics in the cluster | on | 关掉就不往仪表发 |
| Automatic source | auto | 自动选择时只考虑 most / pps / cds 中的一种 |
| Cluster text field | top | 文字放在导航区的哪一行（top / middle / small） |
| Width in Chinese chars | 9 | 仪表那一栏放得下几个汉字（英文字母和数字按半个汉字算）。超过就滚动。最后一个字被挡住就调小，右边空着就调大 |
| Long lines | scroll | 放不下的长句：`scroll` 先停 1.2 秒，再每 0.4 秒向左移一个字，滚到句尾就停住，直到下一句（不循环）；`fast` 每 0.25 秒一个字；`slow` 每 0.6 秒一个字；`pages` 不滚动，每 3 秒翻一页，停在最后一页 |
| When there is no title | blank | 歌名为空时清空仪表（blank）还是保留上一句（keep） |
| Ask the media FBlocks | on | 每 20 秒主动向 24/31/32 询问曲目信息 |
| Read PPS objects | on | 读 /pps |
| Cluster layout | auto | 同指南针：auto / classic / plane |
| Demo lyrics | off | 演示歌词 |
| Scan handles at start | off | 同指南针：启动时扫描绘图区句柄（会多花几秒） |
| Debug log | off | 把每一条 MOST 消息按十六进制写进日志（量很大，只在排查时开） |

## 请带回来的东西

1. 中控音乐页和仪表的照片或视频（放歌时拍，最好有一次换句）。
2. **日志**：手机 App 里 Lyrics 的日志（应用日志和 service 日志都要）。重点是：
   - `song (first): '…' by '…', album '…', Playing, 1:01 of 3:45, app '…', artwork 164 (88926 bytes), lyrics on: '…'`：读到的歌曲信息
   - `artwork …`：封面找没找到（见上面“封面”）
   - `fonts: Noto Sans SC (any character)`：字体加载成功；如果是 `built in (common characters)`，说明这台车的 NBT Manager 不支持随包文件，生僻字会显示不出来
   - `ui: N frames in 10 s: drawing … us, showing … us`（打开 **Debug log** 才有）：每帧画图用的时间，判断动画卡不卡
   - `showing source …` / `cluster text: '…'`：发到仪表的内容
3. 觉得卡、或封面没出来：把 **Debug log** 设为 on，放一首歌 1 分钟再带日志回来。

## 测完以后

- 想随车启动：NBT Manager 设置里对 Lyrics 打开 "Start with the car on"（只启动后台服务）。
- 想关掉：**Lyrics in the cluster** 改为 off，或在 NBT Manager 里停止/卸载。

## 重新打包

```sh
# 需要 ../sdk（release/sdk.ref 指定的提交，含子模块）和 ../manager
make -C ../sdk toolchain            # 只需一次
make -j"$(nproc)" host test         # 电脑上的测试
python3 tools/make_ttf.py           # 只在改字符表时：重做 assets/fonts
make -j"$(nproc)" native native-check
make APP_KEY=keys/compass-signing-key.pem APP_VERSION=0.3.1 APP_SEQ=3001 package
```

`APP_SEQ` 每次发布必须比上一次大，车机才会当作更新。
已经打好的包也可以只换签名：`sh tools/resign.sh build/lyrics-0.3.0.nbt keys/compass-signing-key.pem`。
