/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RM2100_WEXT_H
#define RM2100_WEXT_H

#include <linux/capability.h>
#include <linux/uaccess.h>
#include <net/iw_handler.h>

static int rm2100_wext_standard(struct net_device *dev,
				struct iw_request_info *info,
				union iwreq_data *data, char *extra)
{
	struct iwreq req = {};
	int ret;

	if (info->cmd == SIOCGIWRANGE) {
		struct iw_range *range = (struct iw_range *)extra;

		range->we_version_compiled = WIRELESS_EXT;
		range->we_version_source = 14;
		range->max_qual.qual = 100;
		data->data.length = sizeof(*range);
		return 0;
	}

	if (info->cmd == SIOCGIWESSID) {
		RT_CMD_AP_IOCTL_CONFIG config = {
			.net_dev = dev,
			.wdev = RTMP_OS_NETDEV_GET_WDEV(dev),
			.priv_flags = RT_DEV_PRIV_FLAGS_GET(dev),
			.CmdId_RTPRIV_IOCTL_SET = RTPRIV_IOCTL_SET,
			.name = dev->name,
		};
		RT_CMD_AP_IOCTL_SSID ssid = {};
		RTMP_IOCTL_INPUT_STRUCT input = {};
		void *adapter;

		GET_PAD_FROM_NET_DEV(adapter, dev);
		if (!adapter)
			return -ENETDOWN;
		if (RTMP_AP_IoctlHandle(adapter, NULL, CMD_RTPRIV_IOCTL_PREPARE,
					0, &config, 0) != NDIS_STATUS_SUCCESS)
			return config.Status < 0 ? config.Status : -EIO;
		ssid.priv_flags = config.priv_flags;
		ssid.apidx = config.apidx;
		ret = RTMP_AP_IoctlHandle(adapter, &input,
				CMD_RTPRIV_IOCTL_AP_SIOCGIWESSID, 0, &ssid, 0);
		if (ret || ssid.length < 0 || ssid.length > IW_ESSID_MAX_SIZE ||
		    (ssid.length && !ssid.pSsidStr))
			return -EIO;
		if (ssid.length)
			memcpy(extra, ssid.pSsidStr, ssid.length);
		data->essid.length = ssid.length;
		data->essid.flags = !!ssid.length;
		return 0;
	}

	strscpy(req.ifr_name, dev->name, IFNAMSIZ);
	req.u = *data;
	ret = rt28xx_ap_ioctl(dev, (struct ifreq *)&req, info->cmd);
	if (!ret)
		*data = req.u;
	return ret;
}

static int rm2100_wext_private(struct net_device *dev,
			       struct iw_request_info *info,
			       union iwreq_data *data, char *extra)
{
	struct iwreq req = {};
	unsigned int i;
	int ret;

	/* 部分 SDK 写入命令使用奇数编号，WEXT 会将其视为读取操作。 */
	if (!capable(CAP_NET_ADMIN))
		return -EPERM;
	if (!data->data.pointer ||
	    !access_ok(data->data.pointer, data->data.length))
		return -EFAULT;
	if ((info->cmd == RTPRIV_IOCTL_SET || info->cmd == RTPRIV_IOCTL_SHOW) &&
	    (!data->data.length ||
	     data->data.length > (info->cmd == RTPRIV_IOCTL_SET ? 1536 : 1024)))
		return -EINVAL;

	strscpy(req.ifr_name, dev->name, IFNAMSIZ);
	req.u.data = data->data;
	ret = rt28xx_ap_ioctl(dev, (struct ifreq *)&req, info->cmd);
	if (ret)
		return ret < 0 ? ret : -EIO;
	data->data.length = req.u.data.length;
	if (!IW_IS_GET(info->cmd))
		return 0;

	/* SDK 已向调用方写入结果，WEXT 会把 extra 再复制一次。 */
	for (i = 0; i < ARRAY_SIZE(ap_privtab); i++) {
		u16 args = ap_privtab[i].get_args;
		size_t len;

		if (ap_privtab[i].cmd != info->cmd || !args)
			continue;
		if ((args & IW_PRIV_TYPE_MASK) != IW_PRIV_TYPE_CHAR)
			return -EOPNOTSUPP;
		len = min_t(size_t, args & IW_PRIV_SIZE_MASK, data->data.length);
		if (copy_from_user(extra, data->data.pointer, len))
			return -EFAULT;
		break;
	}
	return 0;
}

static const iw_handler rm2100_standard_handlers[] = {
	[SIOCGIWNAME - SIOCIWFIRST] = rm2100_wext_standard,
	[SIOCGIWFREQ - SIOCIWFIRST] = rm2100_wext_standard,
	[SIOCGIWMODE - SIOCIWFIRST] = rm2100_wext_standard,
	[SIOCGIWRANGE - SIOCIWFIRST] = rm2100_wext_standard,
	[SIOCGIWAP - SIOCIWFIRST] = rm2100_wext_standard,
	[SIOCGIWESSID - SIOCIWFIRST] = rm2100_wext_standard,
	[SIOCGIWRATE - SIOCIWFIRST] = rm2100_wext_standard,
};

static const iw_handler rm2100_private_handlers[] = {
	[RT_PRIV_IOCTL - SIOCIWFIRSTPRIV] = rm2100_wext_private,
	[RT_PRIV_IOCTL_EXT - SIOCIWFIRSTPRIV] = rm2100_wext_private,
	[RTPRIV_IOCTL_SET - SIOCIWFIRSTPRIV] = rm2100_wext_private,
	[RTPRIV_IOCTL_SHOW - SIOCIWFIRSTPRIV] = rm2100_wext_private,
	[RTPRIV_IOCTL_STATISTICS - SIOCIWFIRSTPRIV] = rm2100_wext_private,
	[RTPRIV_IOCTL_GSITESURVEY - SIOCIWFIRSTPRIV] = rm2100_wext_private,
	[RTPRIV_IOCTL_GET_MAC_TABLE - SIOCIWFIRSTPRIV] = rm2100_wext_private,
	[RTPRIV_IOCTL_GET_MAC_TABLE_STRUCT - SIOCIWFIRSTPRIV] = rm2100_wext_private,
	[RTPRIV_IOCTL_GET_DRIVER_INFO - SIOCIWFIRSTPRIV] = rm2100_wext_private,
};

#define RM2100_WEXT_HANDLERS \
	.standard = rm2100_standard_handlers, \
	.num_standard = ARRAY_SIZE(rm2100_standard_handlers), \
	.private = rm2100_private_handlers, \
	.num_private = ARRAY_SIZE(rm2100_private_handlers)

#endif
