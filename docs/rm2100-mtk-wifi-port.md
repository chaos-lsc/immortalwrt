# 红米 AC2100（RM2100）联发科无线驱动与硬件转发

[按功能审查代码](rm2100-code-review.md)

## 构建镜像

推送到 `dev` 或 `master` 会触发 [RM2100 firmware](../.github/workflows/rm2100.yml)。也可在 GitHub 的 Actions 页面选择分支并手动运行。镜像测试通过后，在运行页面的 Artifacts 区域下载 `rm2100-<提交哈希>`。解压后在该目录执行 `sha256sum -c sha256sums` 校验全部文件。固件保留 30 天。

适用设备为 `xiaomi,redmi-router-ac2100`，构建目标为 `ramips/mt7621`。当前版本基于 ImmortalWrt 提交 `78eb1c4aeb24ef3f48676a682255beb7fa31bc8b`，使用 Linux 6.18.67 和 GCC 14。驱动源码来自 `padavanonly/immortalwrt` 提交 `edd25462a13ab1fde900869b4d1464601d857dc3`，下载地址和 SHA-256 记录在 [rm2100-sdk.mk](../include/rm2100-sdk.mk)。

在包含本次改动的全新工作目录执行以下命令。构建环境需要具备 ImmortalWrt 的主机依赖。

```sh
cp config/rm2100-mtwifi.feeds feeds.conf
./scripts/feeds update -a
./scripts/feeds install -a -p packages
./scripts/feeds install -a -p luci
cp config/rm2100-mtwifi.config .config
make defconfig
make -j12 download
make -j12
```

构建结果位于 `bin/targets/ramips/mt7621/`。三个内核模块需要与镜像中的内核共同编译。专用构建配置选择以下组件。

| 组件 | 功能 |
| --- | --- |
| [kmod-rm2100-hnat](../package/kernel/rm2100-hnat/) | 联发科 SDK 的 `mtkhnat.ko`，管理 MT7621 的硬件流表和无线中继转发 |
| [kmod-rm2100-mt7603e](../package/kernel/rm2100-mt7603e/) | 2.4 GHz 的 `mt7603e.ko`，接入点从 `ra0` 开始编号，客户端为 `apcli0` |
| [kmod-rm2100-mt7615d](../package/kernel/rm2100-mt7615d/) | 5 GHz 的 `mt_wifi.ko`，接入点从 `rai0` 开始编号，客户端为 `apclii0` |
| [rm2100-wifi](../package/network/config/rm2100-wifi/) | netifd 驱动、LuCI 页面、驱动参数生成和终端状态查询 |
| [rm2100-bndstrg](../package/network/services/rm2100-bndstrg/) | 两个主接入点之间的双频引导 |

[MT7603 发送补丁](../package/kernel/rm2100-mt7603e/patches/220-ampdu-skip-unused-header-cache.patch)移除了普通 A-MPDU 发送路径中未被复用的帧头副本。驱动直接使用当前数据包的完整帧头，保留原有聚合发送功能。

## 无线中断与扫描

- 5 GHz 接口启动后，[中断设置脚本](../package/network/config/rm2100-wifi/files/usr/libexec/rm2100/mt7615-irq)从 `/sys/class/net/rai0/device/irq` 取得中断号。当允许的 CPU 为 0 至 3 且实际处理器为 CPU 0 时，将其分配到 CPU 3。这样可以把 MT7615 接收队列与 CPU 0 上的有线接收线程分开，避免两者共用同一处理器的页面片段缓存。保留原有队列长度、缓冲区大小和已有的自定义 CPU 分配。
- 两款无线驱动保留完整的公共扫描表，中继接口独立保存重试所需的候选信息。MT7603E 和 MT7615D 每个接口分别可保存 128 和 256 个候选。MT7615D 直接在公共扫描表中查找同频段的 OWE 配对信息。

## 镜像验证

构建完成后，在项目根目录执行 `bash package/network/config/rm2100-wifi/tests/image.sh`。保留构建时的交叉编译器和内核构建目录。主机需要安装 Node.js、`qemu-mipsel`、`fdtget`、binutils 和 kmod。脚本校验镜像哈希、板型、分区容量、编译生成的设备树、内核 ABI、驱动符号依赖和硬件转发配置，并使用镜像内的 MIPS 程序检查无线参数、保留配置升级和在线更新。

镜像测试会调用 `make -s -f package/kernel/rm2100-hnat/tests/flow.mk test-flow`。这条命令也可单独运行。它使用本次构建的内核和 SDK 头文件编译 MIPS 测试程序，在 QEMU 中验证数据包标记、连接跟踪标记、IPv4 与 IPv6 邻居匹配、MAC 地址迁移、通知合并、队列容量和序号回绕。PPE 的实际转发行为需要在设备上验证。

镜像的兼容版本为 `1.1`，有线交换机使用 DSA。原系统使用 swconfig 时，旧网络配置无法直接沿用。

## 首次启动

下列状态适用于全新配置。保留设置升级后，设备中已保存的配置可能改变服务状态。

| 服务 | 初始状态与使用方式 |
| --- | --- |
| SDK 硬件 NAT | 随以太网启动。无线客户端关联后，可为符合条件的中继流量建立硬件转发表项 |
| 2.4 GHz 和 5 GHz 无线网络 | 开机自动启用，名称均为 `RM2100`，采用开放认证，无需密码即可接入 `lan` |
| 双频引导 | `ra0` 和 `rai0` 启动后自动启用，在「网络 → 无线」查看运行状态 |

## 无线网络与双频引导

全新配置首次启动时，两个主接入点的 `encryption` 均为 `none`，不写入 `key`。无线覆盖范围内的设备无需密码即可加入局域网。在 LuCI 的「网络 → 无线」中编辑任一主网络，选择「WPA2-PSK (AES)」并设置密码。双频引导开启时，保存并应用后两个频段同步使用该密码。

默认地区代码为 `CN`。2.4 GHz 使用信道 6、20 MHz 带宽，5 GHz 使用信道 36、80 MHz 带宽。

保留配置升级时，[初始化脚本](../package/network/config/rm2100-wifi/files/usr/share/rm2100/defaults.uc)逐个检查频段，保留已有主网络的认证设置和密码。原配置启用双频引导且已有主网络使用 WPA2-PSK 时，缺失的主网络沿用该网络的名称、所属网络、认证设置和密码。其余需要补全的主网络使用 WPA2-PSK 和新生成的随机密码。两个主网络的设置不匹配、频段停用或信号阈值冲突时关闭双频引导。

双频引导服务根据终端的信号强度发出切换建议。默认情况下，2.4 GHz 信号达到 −58 dBm 时建议切换到 5 GHz，5 GHz 信号降至 −74 dBm 时建议切换到 2.4 GHz。信号需要连续满足条件 8 秒，两次建议至少间隔 90 秒。服务需要在两个频段都观察到同一终端，终端需要支持 802.11v BTM 并接受切换建议。

- 2.4 GHz 支持 20 和 40 MHz。5 GHz 提供非 DFS 信道，支持 20、40 和 80 MHz，信道 165 使用 20 MHz。
- 每个频段支持一至八个接入点，并可同时启用一个无线客户端。无线客户端需要与上游接入点使用相同信道。接入点可使用 WPA2-PSK（AES）或开放认证。管理帧保护适用于使用 WPA2-PSK 的接入点。
- 「隔离客户端」按接入点生效。启用后，驱动禁止在同一接入点的终端之间直接转发单播、广播和组播。跨接入点的访问权限由所属网络、网桥和防火墙配置决定。
- 在「网络 → 无线」的「双频引导」中管理两个频段的共同开关。启用时，两个主网络采用 2.4 GHz 主网络的名称、所属网络、加密方式、密码和管理帧保护设置。此后编辑任一主网络会同步这些设置。驱动会为两个主接入点开启 802.11k 和 802.11v。

netifd 从 `/etc/config/wireless` 获取启用的接口，按启动顺序生成 `/var/run/rm2100/mt7615.1.dat` 和 `mt7615.2.dat`。运行期间这些文件含有无线凭据，目录仅供 root 访问。关闭对应频段时删除其参数文件。

[在线更新脚本](../package/network/config/rm2100-wifi/files/usr/share/rm2100/reload.uc)按频段比较 netifd 保存的配置摘要和接入点设置。配置未变时保留运行中的接口。修改双频引导的信号阈值、持续时间或切换间隔时，procd 更新引导服务。修改客户端隔离或 5 GHz 的 802.11k 设置时，脚本通过 `iwpriv` 更新对应接入点。信道、认证、接口数量、接口顺序或所属网络等发生变化时，重新加载受影响频段的驱动。

## 硬件 NAT 和无线中继

固件开机自动加载 `mtkhnat`。MT7621 的两个 GMAC 共用一个 PPE。按[本机设备树](../target/linux/ramips/dts/mt7621_xiaomi_redmi-router-ac2100.dts)的连接方式，GMAC1 经 `eth0` 连接 DSA 交换机，交换机端口 2、3、4 依次对应 `lan1`、`lan2`、`lan3`，GMAC2 直接连接 `wan`。移植参考了 [OpenWrt 论坛关于 SDK 硬件 NAT 的讨论](https://forum.openwrt.org/t/use-mtk-sdk-hwnat-driver-to-replace-hw-flow-offload/128120)，保留了此设备的 DSA 布局。

本机使用 SDK 管理 PPE。firewall4 默认关闭 `flow_offloading` 和 `flow_offloading_hw`，避免其他卸载机制同时处理连接。保留旧配置升级时，原有的防火墙设置仍会生效。这两个选项应当保持关闭。

驱动对符合条件的 IPv4 TCP、UDP 连接执行硬件 NAT，支持 IPv6 五元组路由和涉及无线接口的单播网桥转发。路由连接需要通过防火墙并由连接跟踪确认。网桥需要已经学到目的 MAC 对应的出口。分片和未确认出口的单播继续由内核处理。无线接收、内核转发和绑定流表之前都会检查数据包标记以及已关联的连接跟踪标记，任一标记非零时跳过硬件加速。策略路由规则应在连接建立时设置标记。

启用无线客户端后，`apcli0` 和 `apclii0` 与主接入点、附加接入点共用转发引擎。无线接收端通过 QDMA 将符合条件的帧送往 PPE，未命中的帧返回原无线接口。发往无线端的已绑定流量由 PPE 改写后交给对应无线驱动发送。无线客户端的地址转换由驱动的 MAT 处理。上游连接状态改变、接口注销或终端离开时，模块清理过期表项。

网桥删除或迁移 MAC 地址时，HNAT 通过 `SWITCHDEV_FDB_DEL_TO_DEVICE` 接收通知，按源地址、目的地址和地址转换前的终端 MAC 清理旧流表。IPv4 和 IPv6 邻居变化与网桥通知由同一个工作队列处理。每批最多保存 32 条不同通知，每次持锁检查 64 个表项。超过容量时合并清理本次通知前已绑定的全部表项，后续建立的连接按绑定序号保留。

[内存泄漏修复补丁](../package/kernel/rm2100-hnat/patches/010-fix-ac-memory-leak.patch)来自 [jumptosun 的修复提交](https://github.com/jumptosun/immortalwrt/commit/019c58993cdacc57274ba0f06a62a1598aff7c62)。回送时如果找不到无线出口，驱动使对应表项失效、清除硬件缓存并释放数据包。内核日志对 `EXT device missing` 消息限制输出频率。

### 查看转发状态

在已挂载 debugfs 的路由器上执行以下命令。

```sh
cat /sys/kernel/debug/rm2100_hnat/status
uci get 'firewall.@defaults[0].flow_offloading'
uci get 'firewall.@defaults[0].flow_offloading_hw'
```

| 字段 | 含义 |
| --- | --- |
| `active`、`entries`、`bound` | 转发引擎当前是否启动、流表容量、当前已绑定的表项数量 |
| `port` | 无线接口编号、名称和角色，`apcli` 表示无线客户端 |
| `bound_v4`、`bound_v6` | 各协议累计绑定次数 |
| `bound_wifi`、`bound_apcli` | 涉及无线接口、涉及无线客户端的累计绑定次数，同一表项可以同时计入两项 |
| `ext_rx`、`ext_return`、`ext_tx` | 送往 PPE 的无线帧数、回到原接口的帧数、经 PPE 交给无线出口的帧数 |
| `keepalive`、`ext_drop`、`flushed` | 保活副本数、无线回送异常丢包数、批量清理的表项数 |

绑定次数统计的是创建表项的次数。实测转发效果时，需要同时检查双向吞吐量、处理器占用和转发计数变化。

## 校准和实机验证

两个驱动通过 [设备树](../target/linux/ramips/dts/mt7621_xiaomi_router-ac2100.dtsi) 的 NVMEM 单元只读访问本机 `factory` 分区。MT7603E 从偏移 `0x0` 读取 `0x400` 字节，MT7615D 从偏移 `0x8000` 读取 `0x4da8` 字节。校准数据需要通过长度、芯片标识和 MAC 地址检查。

实机验证需要有线管理连接、可恢复的原固件、已备份的本机校准分区和可用的引导程序恢复入口。使用 initramfs 启动时，检查两个频段分别启用、同时启用、重复应用配置以及停用后的状态。

```sh
ubus call system board
ubus call network.wireless status
ip link show
/usr/sbin/rm2100-wifi-status
ubus call service list '{"name":"rm2100-bndstrg"}'
```

核对每个接入点的 BSSID、所属网桥、认证结果、收发频宽和速率，检查附加接入点的隔离行为及无线客户端的连通性。双频引导测试需要支持 BTM 的终端，结合关联记录、服务状态和连续通信测试确认切换结果。重复启停后检查内核日志、可用内存和无线接口清理情况。

分别对有线 LAN 到 WAN、无线接入点到 WAN、无线客户端到 LAN 以及无线客户端到接入点建立双向持续连接。记录每组传输前后的 `bound`、`bound_wifi`、`bound_apcli` 和 `ext_tx`。在传输期间反复断开和恢复上游，核查旧接口的表项清理、重新关联后的地址转换和流量恢复。每轮停止传输并等待连接过期后，记录 `/proc/meminfo` 中的 `MemAvailable`、`Slab`、`SUnreclaim` 和内核日志，检查内存占用是否持续增长。
