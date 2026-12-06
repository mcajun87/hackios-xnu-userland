# hackios-xnu-userland（REDMI K90 移植分支）

本仓库是 [HackiOS K90 移植](https://github.com/iola1999/hackios-redmi-k90-annibale)的用户态部分：init 与注入库、launchd 任务、APFS 镜像构建、从 IPSW 提取 iOS 文件的脚本、Mesa 补丁与 AIR（Metal IR）前端，以及 Adreno 830 固件。默认分支 `k90-port`。使用方法、当前进展和排查记录都在顶层工作区。

本仓库 fork 自 OOSEX GANG 的 [hackios-xnu-userland](https://github.com/oosexgang/hackios-xnu-userland)，保留其 Git 历史。

## 1. 获取

本仓库作为顶层工作区的子模块检出在 `hackios-xnu-userland/`，与 [K90 内核仓库](https://github.com/iola1999/hackios-xnu-kernel)并列：

```sh
git submodule update --init --recursive
```

## 2. 目录

| 路径 | 内容 |
|---|---|
| `userland/build.sh` | 构建用户态程序与 APFS 镜像，变量说明在文件开头。iOS 26：在 `userland/` 执行 `COMPILE_ONLY=1 IOS=../ios26 bash build.sh`（需要 Xcode），生成供顶层 `package.py` 打包辅助盘的 `root/`；系统卷使用 IPSW 中的原版 APFS 容器 |
| `userland/src/` | 按职责分为 6 个子目录：`boot/`（`init.c`、`stage0.c`）、`inject/`（注入 SpringBoard、系统应用与守护进程的库 `inject_sb26*.c`、`inject_app.c`、`ax.m` 等）、`gfx/`（OpenGL ES 到 Mesa 桥接 `eagl.c`、drawable 与 DRM/IOMFB 适配）、`services/`（触摸与按键 `input26_service.c`、蓝牙 `bluetool.c`、音频插件、相机服务）、`apps/`（控制端 `annsh.c`、`anntouch.c`）、`tests/`（测试与探针程序，含检查网络配置和请求 Wi-Fi DHCP 的 [`net_test.m`](userland/src/tests/net_test.m)）；IPA 安装器由顶层子模块 `TrollStore/` 构建为 `TrollStore.app` 与 `trollstorehelper` |
| `userland/var/`、`var.skel.extra` | `/private/var` 的默认内容 |
| `ios26/` | `fetch.sh` 完整提取 iPhone 17 的 iOS 26.6.2 `os.dmg`、`systemos.dmg` 与 `appos.dmg`（IPSW 需另行下载），供 helper、launchd 任务生成和框架分析使用；`full-system.py` 生成元数据并校验提取状态 |
| `tools/mk-mesa.sh`、`tools/mesa/` | Mesa 加本项目补丁。K90 用 26.2.5 与 `REBASE=26`，补丁说明见 [tools/mesa/rebase-26/README.md](tools/mesa/rebase-26/README.md) |
| `tools/mesa/air/`、`tools/air/` | AIR 前端与检查工具。[AIR 设计记录](docs/air.md)和 [AIR 语料报告](docs/air-report.md)保留 iOS 16.5 的上游测量。报告可由 `tools/air/check.sh` 生成；当前 K90 验收单独记录。 |
| `tools/apfs/` | 在电脑上写入和读取 APFS 镜像 |
| `firmware-gen8/` | Adreno 830 固件，见 [firmware-gen8/README.md](firmware-gen8/README.md) |

蜂窝缓存到期后，SystemStatus 和 CoreTelephony 只使用当次取得的字段。设备快照和 sysctl 均取不到字段时，调用系统原方法。宿主已验证两秒内复用和有效 sysctl 回退，标准 arm64e 构建通过。实机显示恢复待验。[用户态回归](tools/tests/test-cellular-service-state.py)

真机已确认 `systemstatusd` 映射 `aee5369` 的候选库，文件读回摘要与严格签名检查通过，同轮 Wi-Fi 活态检查通过。缓存到期后读失败的显示回退由宿主验证。[顶层 P13 载入与验收](https://github.com/iola1999/hackios-redmi-k90-annibale/blob/main/docs/analysis/2026-12-01-rca-p13-baseband-sahara-sbl.md#91-systemstatus-发布合成)

独立基带模式（`bb=0`）下，SystemStatus 读取内核快照显示服务状态，有效快照中的空运营商名会清除旧缓存，随后由 `CTCarrier` 读取系统原结果。修复所在的 `c8f0b97` 已通过宿主、隔离 arm64e 链接和发布包读回，真机已确认 `systemstatusd` 载入该发布库。搭载同一发布库的候选中，状态栏裁剪仅显示 Wi-Fi 和电量，同次开机打开的原版设置主列表无「蜂窝网络」入口。打开设置前读到基带为 `QMI_READY`，此后又读到 5G 已注册。原版 CommCenter 接管仍待验收，界面服务状态仍须与同一时段的注册读数核对。[显示实现](userland/src/inject/inject_cellular.inc) · [发布库载入](https://github.com/iola1999/hackios-redmi-k90-annibale/blob/main/docs/analysis/2026-12-01-rca-p13-baseband-sahara-sbl.md#91-systemstatus-发布合成) · [顶层 P13 界面实测](https://github.com/iola1999/hackios-redmi-k90-annibale/blob/main/docs/analysis/2026-12-01-rca-p13-baseband-sahara-sbl.md#94-12-月-4-日的实体卡与注册读数)

CoreTelephony 的制式适配仅在同一内核快照确认 USIM 就绪、网络已注册且制式可映射时提供项目值。单值方法优先采用项目制式，取不到时调用系统原方法。多订阅方法优先返回原方法的非 `nil` 字典，原值为 `nil` 时才尝试用合格快照生成字典。[顶层 P13 制式修复](https://github.com/iola1999/hackios-redmi-k90-annibale/blob/main/docs/analysis/2026-12-01-rca-p13-baseband-sahara-sbl.md#98-nas-制式与-coretelephony-显示)

制式候选已通过宿主检查、arm64e 签名和隔离辅助盘读回。真机确认 `systemstatusd` 映射了 `189d036` 的制式库，文件读回摘要及严格签名检查均通过。实机 CoreTelephony 方法返回值、原版接管与业务仍待各自验收。

较早的 Placement 观测轮通过留机和 Wi-Fi 检查，当轮只读快照显示主 GW 已选，USIM 为 `PIN_REQUIRED`，未建立 `READY` 区间。[顶层 P13 同轮实测](https://github.com/iola1999/hackios-redmi-k90-annibale/blob/main/docs/analysis/2026-12-01-rca-p13-baseband-sahara-sbl.md#94-12-月-4-日的实体卡与注册读数)

12 月 5 日 07:20，实载 `0e9158b6` 的恢复开机中，签名只读快照确认主 GW 未分配，NAS 仍在搜索，`ready_interval=0`。PIN1 状态和剩余次数未知。[顶层 P13 07:20 留机快照](https://github.com/iola1999/hackios-redmi-k90-annibale/blob/main/docs/analysis/2026-12-01-rca-p13-baseband-sahara-sbl.md#93-原厂预配记录的采集条件)

同版原厂 Android 冷启动的首条已选 3GPP 应用记录显示 USIM 仍为 `APPSTATE_PIN`。首次选择来源仍待确认。[顶层 P13 原厂采集](https://github.com/iola1999/hackios-redmi-k90-annibale/blob/main/docs/analysis/2026-12-01-rca-p13-baseband-sahara-sbl.md#93-原厂预配记录的采集条件)

`CTCarrier.allowsVOIP` 保留系统原 getter。主 USIM 已选且等待 PIN1 的宿主回放通过，隔离 arm64e 库构建和签名检查通过。真机仍待只更换该库复核载入及返回值。[顶层 P13 验证范围](https://github.com/iola1999/hackios-redmi-k90-annibale/blob/main/docs/analysis/2026-12-01-rca-p13-baseband-sahara-sbl.md#98-nas-制式与-coretelephony-显示)

iOS 26 的 Metal 驱动在内核仓库的 `tools/userland-driver/`。根盘、Metal 驱动与 AIR 库的打包由顶层工作区的 `tools/k90auto/` 完成，见顶层 [k90auto 说明](https://github.com/iola1999/hackios-redmi-k90-annibale/blob/main/tools/k90auto/README.md)；Mesa 的 iOS 交叉构建见顶层 [Mesa 26.2.5 移植层](https://github.com/iola1999/hackios-redmi-k90-annibale/blob/main/docs/analysis/mesa-rebase-2026-10.md)。

## 3. 许可证

- 仓库不含 iOS 文件。系统盘在使用者自己的机器上由 `ios26/fetch.sh` 从 IPSW 取出。
- 本仓库的代码按 [MIT License](LICENSE) 发布。
- Mesa（MIT）不在仓库里：`tools/mk-mesa.sh` 下载固定版本，`tools/mesa/*.patch` 与 `tools/mesa/rebase-26/*.patch` 是对它的修改。
- apfsprogs（GPL-2.0）不在仓库里：`tools/apfs/check-image.sh` 下载它，只构建 `apfsck`。
- `firmware-gen8/` 的固件按 [LICENSE.qcom.txt](firmware-gen8/LICENSE.qcom.txt) 与 [NOTICE.qcom.txt](firmware-gen8/NOTICE.qcom.txt) 分发。
- HackiOS 是独立研究项目，与 Apple Inc. 没有关联，也没有得到其授权或认可。

上游作者：OOSEX GANG，动态见 [t.me/oosexgangdevs](https://t.me/oosexgangdevs)。
