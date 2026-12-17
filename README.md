# ImmortalWrt - Redmi AC2100 (RM2100)

本项目为红米路由器 AC2100（MT7621）移植了联发科 SDK 的 MT7603E、MT7615D 无线驱动和硬件 NAT（HNAT），可在 LuCI 中管理双频无线网络、无线中继和双频引导。

[构建固件](docs/rm2100-mtk-wifi-port.md#构建镜像) · [验证镜像](docs/rm2100-mtk-wifi-port.md#镜像验证) · [按功能审查代码](docs/rm2100-code-review.md)

## 上游版本

### ImmortalWrt · [`78eb1c4`](https://github.com/immortalwrt/immortalwrt/commit/78eb1c4aeb24ef3f48676a682255beb7fa31bc8b)

内核版本为 Linux 6.18.67，构建目标为 `ramips/mt7621`。仓库提供 [RM2100 构建配置](config/rm2100-mtwifi.config) 和 [软件源版本清单](config/rm2100-mtwifi.feeds)。

### MediaTek SDK · [`edd2546`](https://github.com/padavanonly/immortalwrt/commit/edd25462a13ab1fde900869b4d1464601d857dc3)

无线和 HNAT 驱动取自 `padavanonly/immortalwrt`。[rm2100-sdk.mk](include/rm2100-sdk.mk) 记录了源码归档的下载地址和 SHA-256 校验值。

## 无线网络

> [!WARNING]
> 使用全新配置首次启动时，两个频段的网络名称均为 **RM2100**。覆盖范围内的设备**无需密码即可加入局域网**。请在 LuCI「网络 → 无线」中编辑主网络，选择 WPA2-PSK (AES) 并设置密码。

| 频段 | 驱动 | 主接入点 | 无线客户端 | 默认信道 | 默认带宽 |
| --- | --- | --- | --- | --- | --- |
| 2.4 GHz | [MT7603E](package/kernel/rm2100-mt7603e/) | `ra0` | `apcli0` | 6 | 20 MHz |
| 5 GHz | [MT7615D](package/kernel/rm2100-mt7615d/) | `rai0` | `apclii0` | 36 | 80 MHz |

[双频引导](package/network/services/rm2100-bndstrg/)默认启用。启用期间，在 LuCI 中修改任一主网络的名称或密码，另一频段会同步更新。路由器根据信号强度向支持 802.11v BTM 的终端发送切换建议。

## 硬件 NAT 与无线中继

> [!IMPORTANT]
> 使用 SDK HNAT 时，请保持 firewall4 的 `flow_offloading` 和 `flow_offloading_hw` 关闭。保留配置升级后，请检查这两个选项。使用 swconfig 的旧系统升级到本项目的 DSA 固件时，需要重新配置有线网络。

### 硬件转发支持范围

| 转发路径 | 驱动实现 | 主要条件 |
| --- | --- | --- |
| 有线 LAN ↔ WAN | IPv4 NAT、IPv6 五元组路由 | 连接跟踪已确认 TCP 或 UDP 连接 |
| 无线接入点 ↔ WAN | 主接入点和附加接入点的路由转发 | 无线接口已注册，连接跟踪已确认 |
| 无线客户端 ↔ 有线 LAN 或无线接入点 | 无线中继的单播桥接 | 网桥已学习到目的 MAC 地址对应的出口 |

[HNAT 驱动](package/kernel/rm2100-hnat/)跳过分片报文以及数据包标记或连接标记非零的流量。QEMU 测试覆盖标记检查、邻居变化和流表清理。各路径的硬件加速效果、吞吐量和中继重连仍需[实机验证](docs/rm2100-mtk-wifi-port.md#校准和实机验证)。

## 致谢

感谢 ImmortalWrt 社区和 padavanonly 提供系统及驱动源码，感谢 jumptosun 提供 [HNAT 内存泄漏修复补丁](https://github.com/jumptosun/immortalwrt/commit/019c58993cdacc57274ba0f06a62a1598aff7c62)。

## 许可证

ImmortalWrt 采用 [GPL-2.0-only](COPYING) 许可证。
