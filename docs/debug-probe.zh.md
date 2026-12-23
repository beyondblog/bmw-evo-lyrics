<!-- SPDX-License-Identifier: MPL-2.0 -->
# 调试版：歌词在哪里（0.3.6-debug）

> 只给车主自己测试用，**不是应用商店的版本**，用你自己的开发者密钥签名、自己安装。
> 测完请装回正式版。

## 这个版本是干什么的

0.3.5 及以前，仪表上的歌词来自 QNX PPS 里 CarPlay 的 `MediaItemTitle`
（歌词 App 把当前这句歌词放在歌名里）。0.3.6 按商店要求不再读 PPS，
所以要弄清楚一件事：**不读 PPS，这句歌词还能不能在 MOST 或车辆数据里找到？**

维护者提到 MOST 的 `AuxIn_CurrentAudioFileInfo`（估计是 FBlock 24 的 C9D），但还没有验证。
这个调试版只为一次试驾回答这个问题：

- 接收 MOST 总线上的**所有消息**（`rx:*.*.*`），发送的范围和 0.3.6 一样；
- 新设置 **Title probe log**（默认 on）：把找到的文字直接写进**普通日志**（不用开 Debug log），每行以 `probe` 开头；
- 版本号 `0.3.6-debug`，序号 `3007`（比 0.3.6 的 3006 大一，能直接装在 0.3.6 或 0.3.5 上面）。

注意：车机只接受序号更大的包。装过这个调试版以后，正式版要用 **3008 或更大**的序号，
或者在 App 里选“Install as recovery”装回 0.3.6。

## 打包和签名

和 [car-test.zh.md](car-test.zh.md) 的“重新打包”一样，只是用 `debug-title-probe` 分支，版本号和序号已经写在 Makefile 里：

```sh
git checkout debug-title-probe
# 需要 ../sdk（release/sdk.ref 指定的提交，含子模块）和 ../manager
make -C ../sdk toolchain            # 只需一次
make -j"$(nproc)" host test test-asan check-static-init   # 电脑上的测试
make -j"$(nproc)" native native-check
make APP_KEY=keys/compass-signing-key.pem package          # build/lyrics-0.3.6-debug.nbt
```

已经打好的包也可以只换签名：`sh tools/resign.sh build/lyrics-0.3.6-debug.nbt keys/compass-signing-key.pem`。
安装时审核页上的 MOST 权限会显示“接收所有消息”，确认即可。

## 在车上怎么测

1. 安装后启动 Lyrics（设置 **Title probe log** 保持 on）。
2. 手机连 CarPlay，用歌词 App 打开“车载歌词”（和以前一样，iDrive 多媒体界面的歌名一句一句变）。
3. 放 **3 首歌**，每首至少听到 **6 句**歌词。
4. 中间用 iDrive 或方向盘：**下一首按两次，上一首按一次**；**暂停一次，再播放一次**。
5. 大概记一下每个操作的时间（几点几分做了什么），手机上看到的一两句歌词也记一下。
6. 在手机 App 里导出 Lyrics 的**应用日志**和 **service 日志**，发给开发者。
   日志里有歌词原文（和十六进制），分享前注意。

顺便请再做维护者要求的两项（步骤见 [car-test.zh.md](car-test.zh.md) 第 6、7 步）：

- **仪表的 `?`**：放一首中文歌和一首日文歌，拍下仪表上哪些字显示成 `?`；
- **和指南针一起开**：Compass 和 Lyrics 同时运行，开关一次导航，看两个应用会不会互相覆盖、闪烁。

## 日志里的行

| 行 | 意思 |
| --- | --- |
| `probe text 24.53.CE4 in-policy op c "第一句 \| 歌手"` | 一条 MOST 消息里的文字变了：FBlock.实例.功能，`in-policy` 表示 0.3.6 的权限也收得到，`outside` 表示只有调试版收得到；最多 80 个字，后面有 `...` 表示被截断 |
| `probe hex 24.70.C9D in-policy op c 60 bytes: 00 01 …` | C9D 的前 48 个字节和总长度（每种内容只写一次）；24/31/32 的 434、CE4 解不出文字时也这样写 |
| `probe cds entertainment.md.statusMetaInfo "…"` | 车辆数据的值变了（最多 120 个字） |
| `probe song 24.70 playing` / `paused` / `another song` | 播放器的状态和换歌 |
| `probe showing most 24.53.CE4 #1` | 仪表上现在显示的是哪个来源 |
| `probe 30s: 24.53.CE4 x6, cds … x6` | 30 秒内文字变过的来源和次数；**次数和歌词句数差不多的那个就是答案** |
| `probe: 12 lines dropped` | 10 秒内超过 30 行，多出来的没写（30 秒统计里仍然算进去） |
| `probe: limit reached, probe off` | 一次运行最多 3000 行，到了就停 |

## 结果怎么看

- 某个 `probe text` 行里的文字**和手机上那句歌词一样**：歌词在 MOST 上。
  看那一行是 `in-policy` 还是 `outside`：`in-policy` 说明 0.3.6 现在的权限就能收到；
  `outside` 说明要把那个功能加进正式版的 MOST 权限。
- 只有 `probe cds …` 行里有歌词：歌词只在车辆数据里。
- 都没有（`probe 30s:` 里没有一个来源的次数跟着歌词变）：不读 PPS 就拿不到歌词。
- C9D 的 `probe hex` 行请原样带回来，维护者要看它的格式。
