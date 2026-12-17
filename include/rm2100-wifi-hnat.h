/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RM2100_WIFI_HNAT_H
#define RM2100_WIFI_HNAT_H

#include <linux/netdevice.h>
#ifdef RM2100_WIFI_HNAT
#include <rm2100-hnat-wifi.h>
#endif

/* 设备私有区同时保存回调表和原驱动入口，随 net_device 一起释放。 */
struct rm2100_wifi_ops {
	struct net_device_ops ops;
#ifdef RM2100_WIFI_HNAT
	int (*open)(struct net_device *);
	int (*stop)(struct net_device *);
	bool apcli;
#endif
};

#ifdef RM2100_WIFI_HNAT
static int rm2100_wifi_open(struct net_device *dev)
{
	const struct rm2100_wifi_ops *wifi =
		container_of_const(dev->netdev_ops, struct rm2100_wifi_ops, ops);
	int ret;

	ret = wifi->open(dev);
	if (ret)
		return ret;

	ret = rm2100_hnat_wifi_register(dev, wifi->apcli);
	if (ret)
		wifi->stop(dev);
	return ret;
}

static int rm2100_wifi_stop(struct net_device *dev)
{
	const struct rm2100_wifi_ops *wifi =
		container_of_const(dev->netdev_ops, struct rm2100_wifi_ops, ops);

	rm2100_hnat_wifi_unregister(dev);
	return wifi->stop(dev);
}

static void rm2100_wifi_install_ops(struct net_device_ops *ops, int type)
{
	struct rm2100_wifi_ops *wifi =
		container_of(ops, struct rm2100_wifi_ops, ops);

	if (type != INT_MAIN && type != INT_MBSSID && type != INT_APCLI)
		return;
	wifi->apcli = type == INT_APCLI;
	wifi->open = ops->ndo_open;
	wifi->stop = ops->ndo_stop;
	ops->ndo_open = rm2100_wifi_open;
	ops->ndo_stop = rm2100_wifi_stop;
}
#endif
#endif
