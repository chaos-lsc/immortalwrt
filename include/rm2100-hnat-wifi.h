/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RM2100_HNAT_WIFI_H
#define RM2100_HNAT_WIFI_H

#include <linux/netdevice.h>

/* 在 RTNL 保护下登记和撤销主接入点、附加接入点及无线客户端。 */
int rm2100_hnat_wifi_register(struct net_device *dev, bool apcli);
void rm2100_hnat_wifi_unregister(struct net_device *dev);
/* 仅返回 true 时，调用方移交整个以太网帧的所有权。 */
bool rm2100_hnat_wifi_rx(struct sk_buff *skb);
bool rm2100_hnat_wifi_tx(struct sk_buff *skb);
void rm2100_hnat_wifi_flush(const u8 *mac);

#endif
