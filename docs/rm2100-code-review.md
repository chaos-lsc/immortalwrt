# RM2100 代码审查顺序

## 01 首次启动与升级

[系统启动脚本](../package/base-files/files/etc/init.d/boot) → [wifi config](../package/network/config/wifi-scripts/files/sbin/wifi) → [90-rm2100-wireless](../package/network/config/rm2100-wifi/files/etc/uci-defaults/90-rm2100-wireless) → [defaults.uc](../package/network/config/rm2100-wifi/files/usr/share/rm2100/defaults.uc)

- 从 `boot()` 和 `uci_apply_defaults()` 进入。检查板型判断和配置文件权限，再看 `read_band()`、`fresh`、`configure()` 以及最后的 `commit()`。系统可能提前创建空的 `wireless` 文件。
- 全新配置下，`rm2100_ap2g` 和 `rm2100_ap5g` 均使用 `RM2100`、`lan` 和 `encryption=none`，省略 `key`。两个频段同时启用双频引导。
- 对照 [首次启动测试](../package/network/config/rm2100-wifi/tests/defaults.uc) 和 [升级测试](../package/network/config/rm2100-wifi/tests/upgrade.uc)。检查已有密码是否保留、缺失频段如何补全，以及只存在旧版无线配置时是否会意外开放局域网。

## 02 LuCI 修改无线设置

[无线页面](../package/network/config/rm2100-wifi/wireless.js) → [rpcd 权限](../package/network/config/rm2100-wifi/files/usr/share/rpcd/acl.d/rm2100-wifi.json) → [菜单和权限测试](../package/network/config/rm2100-wifi/tests/menu.js)

从 `render()` 进入 `addRadio()`、`addSteering()` 和 `addNetworks()`，再跟踪弹窗和整个页面的 `parse()` 如何调用 `syncAndValidateRadios()`。分别检查从 5 GHz 主网络设置 WPA2 密码、关闭双频引导后单独修改密码、添加访客网络三种操作。确认同步方向、密码校验、接口顺序和访客网络的独立性。

## 03 netifd 启动无线接口

[驱动发现](../package/network/config/netifd/files/lib/netifd/utils.uc) → [mtwifi.sh](../package/network/config/rm2100-wifi/files/lib/netifd/wireless/mtwifi.sh) → [profile.uc](../package/network/config/rm2100-wifi/files/usr/share/rm2100/profile.uc) → [l1profile.dat](../package/network/config/rm2100-wifi/files/etc/wireless/l1profile.dat)

- 从 `handler_load()` 读取驱动声明，跟踪 `drv_mtwifi_setup()` → `mtwifi_select()` → `mtwifi_setup()` → `mtwifi_check_pair()`。核对 2.4 GHz 使用 `ra0` 和 `mt7615.1.dat`，5 GHz 使用 `rai0` 和 `mt7615.2.dat`。
- 对照 [参数测试](../package/network/config/rm2100-wifi/tests/profile.js)，检查开放认证生成 `AuthMode=OPEN`、`EncrypType=NONE` 且省略 `WPAPSK1`。WPA2 需要有效密钥。附加接入点和无线客户端各自使用对应的认证参数。
- 返回 `mtwifi_up()` 查看接口如何交给 netifd，再沿 `mtwifi_stop_radio()` 和 `mtwifi_close()` 检查停用顺序、启动失败时的资源释放和凭据文件删除。

## 04 在线更新与客户端隔离

[reload.uc](../package/network/config/rm2100-wifi/files/usr/share/rm2100/reload.uc) → [mtwifi_update()](../package/network/config/rm2100-wifi/files/lib/netifd/wireless/mtwifi.sh) → [内核无线扩展](../target/linux/ramips/patches-6.18/980-rm2100-wireless-extensions.patch) → [私有命令处理](../include/rm2100-wext.h) → [MT7603E 广播和组播隔离](../package/kernel/rm2100-mt7603e/patches/230-isolate-broadcast-multicast.patch)

对照 [更新测试](../package/network/config/rm2100-wifi/tests/reload.js)，检查每种设置触发的动作。重复应用相同配置时保留接口，修改引导阈值时更新服务，修改隔离时通过 `iwpriv` 更新指定接入点，切换开放认证与 WPA2 时重新加载对应驱动。5 GHz 需要同时设置 `NoForwarding` 和 `NoForwardingMBCast`。

## 05 双频引导与终端状态

- **引导决策**沿 [procd 服务](../package/network/services/rm2100-bndstrg/files/rm2100-bndstrg.init) → [驱动消息定义](../package/network/services/rm2100-bndstrg/src/driver.h) → [bndstrg.c](../package/network/services/rm2100-bndstrg/src/bndstrg.c) 阅读。跟踪 `client_event()`、`client_status()`、`request_transition()`、`receive_btm()`，检查两个频段的观察记录、信号阈值、持续时间、切换间隔和终端响应。
- **驱动响应**对照 [MT7603E 对话编号](../package/kernel/rm2100-mt7603e/patches/130-steering-dialog.patch)、[MT7603E 超时处理](../package/kernel/rm2100-mt7603e/patches/190-btm-timeouts.patch) 和 [MT7615D 事件分发](../package/kernel/rm2100-mt7615d/patches/120-btm-dispatch.patch)，检查过期响应和终端离线时的资源释放。
- **状态显示**从 [status.c](../package/network/config/rm2100-wifi/src/status.c) 的 `read_stations()`、`rate_tenths()` 返回 [无线页面](../package/network/config/rm2100-wifi/wireless.js) 的 `poll.add()`。核对终端所属接入点、信号强度、速率单位及引导服务状态的更新时间。

## 06 构建选择、校准与驱动资源管理

[机型配置](../config/rm2100-mtwifi.config) → [SDK 来源与校验值](../include/rm2100-sdk.mk) → [无线软件包](../package/network/config/rm2100-wifi/Makefile) → [MT7603E](../package/kernel/rm2100-mt7603e/Makefile) 和 [MT7615D](../package/kernel/rm2100-mt7615d/Makefile)

- 核对目标机型、互斥驱动、内核模块依赖和 LuCI 页面安装位置。再从 [公共设备树](../target/linux/ramips/dts/mt7621_xiaomi_router-ac2100.dtsi) 分别进入 [2.4 GHz 校准](../package/kernel/rm2100-mt7603e/patches/030-read-only-nvmem.patch) 和 [5 GHz 校准](../package/kernel/rm2100-mt7615d/src/mt_wifi_ap/rm2100_nvmem.c)，核对 NVMEM 偏移、长度、芯片标识和 MAC 地址。
- 在 [MT7603E 补丁目录](../package/kernel/rm2100-mt7603e/patches/) 查看 140、160、170、180、220，在 [MT7615D 补丁目录](../package/kernel/rm2100-mt7615d/patches/) 查看 090、095、100、110、150。检查接口反复启停时的设备引用、定时器、线程和扫描候选数量。结合 [中断设置脚本](../package/network/config/rm2100-wifi/files/usr/libexec/rm2100/mt7615-irq) 检查已有 CPU 分配是否保留。

## 07 硬件 NAT 启停与防火墙

[本机设备树](../target/linux/ramips/dts/mt7621_xiaomi_redmi-router-ac2100.dts) → [内核接口](../target/linux/ramips/files/include/linux/rm2100_hnat.h) → [HNAT 注册](../target/linux/ramips/patches-6.18/981-rm2100-hnat-core.patch) → [以太网驱动](../target/linux/ramips/patches-6.18/982-rm2100-hnat-ethernet.patch) → [rm2100.c](../package/kernel/rm2100-hnat/src/rm2100.c)

沿 `rm2100_probe()`、`start_engine()`、`stop_engine()`、`rm2100_remove()` 核对两个 GMAC 共用一个 PPE 时的引擎启停和模块卸载。对照 [HNAT 软件包](../package/kernel/rm2100-hnat/Makefile)、[firewall4 安装条件](../package/network/config/firewall4/Makefile) 和 [防火墙默认值](../package/network/config/firewall4/files/rm2100-hnat.patch)，检查软件与硬件流量卸载选项的生效范围。

## 08 无线中继与流表绑定

[无线接口注册](../include/rm2100-wifi-hnat.h) → [HNAT 回调声明](../include/rm2100-hnat-wifi.h) → [MT7603E 收发](../package/kernel/rm2100-mt7603e/patches/200-sdk-hnat.patch) 和 [MT7615D 收发](../package/kernel/rm2100-mt7615d/patches/130-sdk-hnat.patch) → [rm2100.c](../package/kernel/rm2100-hnat/src/rm2100.c) → [flow.c](../package/kernel/rm2100-hnat/src/flow.c)

从 `rm2100_hnat_wifi_rx()` 跟踪帧进入 QDMA、由 `receive_ethernet()` 和 `receive_external()` 处理回送的过程。检查每个返回值对应的数据包所有权。再检查 `forward()`、`bridge_destination()`、`bind_flow()` 和 [rm2100_marked()](../package/kernel/rm2100-hnat/src/rm2100.h)，核对连接跟踪、网桥出口、数据包标记和连接标记如何限制硬件加速。

## 09 邻居变化、终端离线与流表清理

[rm2100.c](../package/kernel/rm2100-hnat/src/rm2100.c) → [updates.h](../package/kernel/rm2100-hnat/src/updates.h) → [flow_test.c](../package/kernel/rm2100-hnat/tests/flow_test.c)

从 `neighbor_event()` 和 `fdb_event()` 进入 `queue_update()`、`merge_update()`，再沿 `apply_updates()`、`clear_entries()`、`update_matches()` 检查清理范围。重点核对 MAC 迁移、IPv4 和 IPv6 邻居变化、重复通知、队列满和序号回绕。终端离线时单独检查 `flush_now()` 的同步清理。通知发生后新绑定的表项应保留。

## 10 镜像与实机验证

构建完成后在仓库根目录执行 [镜像测试](../package/network/config/rm2100-wifi/tests/image.sh)。脚本会调用 [HNAT 测试](../package/kernel/rm2100-hnat/tests/flow.mk)。

```sh
bash package/network/config/rm2100-wifi/tests/image.sh
```

在 [实机验证说明](rm2100-mtk-wifi-port.md#校准和实机验证) 中核查两个频段的无线接入、设置密码后的重新连接、同一接入点内的终端隔离、双频切换、无线中继和硬件转发计数。
