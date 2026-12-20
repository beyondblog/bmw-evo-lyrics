<!-- SPDX-License-Identifier: MPL-2.0 -->
# 上车测试指南（0.1.0）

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
自动选错了，可以在中控屏的“来源”页手动选。

## 需要的文件

| 文件 | 用途 |
| --- | --- |
| `lyrics-0.1.0.nbt` | 安装包（还没用你的密钥签名，先按下面第 1 步签一下） |
| `tools/resign.sh` | 用指南针的私钥重新签名的脚本 |
| `keys/compass-signing-key.pem` | 指南针的私钥，在你电脑上。**不要外传、不要提交到 git** |

和指南针用同一把开发者密钥（指纹 `2e7e 0e68 201e 965b`），车上已经加过，**不用再加密钥**。

## 步骤

1. **在 Mac 上签名**（只用系统自带的 openssl，不需要 SDK）：
   ```sh
   sh resign.sh lyrics-0.1.0.nbt ~/路径/keys/compass-signing-key.pem
   ```
   输出 `lyrics-0.1.0-resigned.nbt: signed with the key 2e7e 0e68 201e 965b`，指纹对得上就对了。
2. 车上已经装好 NBT Manager，手机 App 已和车配对，指南针的开发者密钥已经在车上（装指南针时加过）。
3. **安装**：把 `lyrics-0.1.0-resigned.nbt` 传到手机，在 App 里导入并安装。
   车机的审核页会列出权限：后台运行、MOST 总线（接收所有消息，向 82/24/31/32 发送）、
   车辆数据（娱乐系统的文字）。确认安装。
4. **先用演示模式确认仪表能显示**：设置 **Demo lyrics** 设为 on，启动 Lyrics。
   仪表导航区每 4 秒换一句英文演示歌词。看到了就说明显示这一半没问题，再把 Demo 改回 off。
5. **真实测试**：手机连 CarPlay，打开音乐 App 的“车载歌词”（QQ 音乐、网易云、酷狗都有），播放一首歌。
   确认 iDrive 多媒体界面的歌名在一句一句变。
6. **启动 Lyrics**，看中控屏：

### “当前”页

| 行 | 含义 |
| --- | --- |
| `仪表显示：…` | 此刻发到仪表上的文字 |
| `来源（自动）：most 24.53.CE4 #1` | 自动选中的来源；手动选过会显示“来源（手动）” |
| `仪表：显示中（0101, plane）` | 仪表绘图终端的地址和布局。状态见下表 |
| `MOST 消息 N，PPS 对象 M` | 收到的 MOST 消息数，找到的 PPS 对象数。PPS 是 0 说明这台车机没开放 /pps |
| `指令 发送/确认 a/b，拒绝/无应答 c/d` | 发给仪表的指令。拒绝数不为 0，日志里有细节 |
| `车辆数据：开 · 为原厂导航让路 N 次` | 原厂导航画图时让路 12 秒 |

仪表状态：`显示中` 正常；`暂无内容` 还没找到歌名；`正在测量` 开头几秒正常；
`布局未知` 把设置 **Cluster layout** 改成 `classic` 再试，不行再试 `plane`；
`没有绘图终端` / `MOST 未连接` / `没有 MOST 通道` 说明这条路走不通，带日志回来；
`原厂导航在画，等待中` 原厂导航在用这块区域。

### “来源”页

按一下旋钮（在标签上按）切到“来源”页。列表里是**车机上找到的所有文字**，
右边是来源类型和它变化的次数。**放歌的时候，变化次数一直涨、内容就是歌词的那一行，就是我们要的。**

- 选中那一行按下：仪表改为只显示这个来源（会记住，重启也有效）。
- 选“自动（最佳来源）”：恢复自动。

### “日志”页

最近 48 条事件（找到新来源、内容变化、选中来源、仪表状态变化）。

## 设置

| 设置 | 默认 | 说明 |
| --- | --- | --- |
| Lyrics in the cluster | on | 关掉就不往仪表发 |
| Automatic source | auto | 自动选择时只考虑 most / pps / cds 中的一种 |
| Cluster text field | top | 文字放在导航区的哪一行（top / middle / small） |
| Characters at a time | 24 | 每次显示多少字（UTF-16 单位，一个汉字算 1）。仪表放不下就调小 |
| Seconds per part | 3 | 一句太长时分段，每段停留几秒 |
| When there is no title | blank | 歌名为空时清空仪表（blank）还是保留上一句（keep） |
| Ask the media FBlocks | on | 每 20 秒主动向 24/31/32 询问曲目信息 |
| Read PPS objects | on | 读 /pps |
| Cluster layout | auto | 同指南针：auto / classic / plane |
| Demo lyrics | off | 演示歌词 |
| Scan handles at start | off | 同指南针：启动时扫描绘图区句柄（会多花几秒） |
| Debug log | off | 把每一条 MOST 消息按十六进制写进日志（量很大，只在排查时开） |

## 请带回来的东西

1. 仪表的照片、中控“当前”页和“来源”页的照片（放歌时拍）。
2. **日志**：手机 App 里 Lyrics 的日志（应用日志和 service 日志都要）。重点是：
   - `MOST registry:` / `registry:` / `media FBlock in the registry:`：总线上有哪些 FBlock，哪些是媒体的
   - `new MOST text …` / `new PPS text …` / `car data …`：每个文字来源第一次出现（MOST 的带十六进制）
   - `MOST 24.53.CE4 #1: '…'`、`PPS …#title: '…'`：来源内容的每次变化
   - `PPS object …` 和下面 `  | ` 开头的行：每个 PPS 对象的完整内容
   - `showing source …` / `cluster text: '…'`：发到仪表的内容
3. 如果自动没选对，或者“来源”页里没有歌词：把 **Debug log** 设为 on，放一首歌 1 分钟再带日志回来。

## 测完以后

- 想随车启动：NBT Manager 设置里对 Lyrics 打开 "Start with the car on"（只启动后台服务）。
- 想关掉：**Lyrics in the cluster** 改为 off，或在 NBT Manager 里停止/卸载。
- 选中的来源记在应用的数据目录里，卸载后清除。

## 重新打包

```sh
# 需要 ../sdk（release/sdk.ref 指定的提交，含子模块）和 ../manager
make -C ../sdk toolchain            # 只需一次
make -j"$(nproc)" host test         # 电脑上的测试
make -j"$(nproc)" native native-check
make APP_KEY=keys/compass-signing-key.pem APP_VERSION=0.1.1 APP_SEQ=1001 package
```

`APP_SEQ` 每次发布必须比上一次大，车机才会当作更新。
已经打好的包也可以只换签名：`sh tools/resign.sh build/lyrics-0.1.0.nbt keys/compass-signing-key.pem`。
