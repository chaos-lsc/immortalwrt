/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_RM2100_HNAT_H
#define _LINUX_RM2100_HNAT_H

#include <linux/skbuff.h>

#define RM2100_HNAT_ENTRIES	8192U
#define RM2100_HNAT_ENTRY_SIZE	80U

/*
 * 注册和注销由模块在 RTNL 之外调用。核心层依次获取 RTNL 和内部互斥锁。
 * fe_start、fe_stop 在这两把锁下运行，回调不能再次获取 RTNL。
 * FE 寄存器映射由以太网驱动持有，仅在成功启动至停止期间有效。
 * DMA 表由以太网设备持有，模块在每次启动时等待 PPE 空闲后重新初始化。
 * eth_rx 在 RCU 读侧运行，返回 true 表示接管整个以太网帧。
 */
struct rm2100_hnat_ops {
	bool (*eth_rx)(struct sk_buff *skb, u32 rxd4);
	int (*fe_start)(void __iomem *base, void *table, dma_addr_t dma);
	void (*fe_stop)(void);
};

int rm2100_hnat_register(const struct rm2100_hnat_ops *ops);
void rm2100_hnat_unregister(const struct rm2100_hnat_ops *ops);

#if IS_ENABLED(CONFIG_RM2100_SDK_HNAT)
/* 以太网驱动持有 RTNL，在首个端口启动和最后一个端口停用时调用。 */
int rm2100_hnat_fe_start(void __iomem *base, struct device *dma_dev);
void rm2100_hnat_fe_stop(void);
bool rm2100_hnat_eth_rx(struct sk_buff *skb, u32 rxd4);
bool rm2100_hnat_active(void);

/* SDK 回送帧复用已清空的描述符，排队规则可以独立使用 skb->cb。 */
#define RM2100_HNAT_TO_PPE	0x78681415U

static inline void rm2100_hnat_set_to_ppe(struct sk_buff *skb)
{
	skb->rm2100_hnat[2] = RM2100_HNAT_TO_PPE;
}

static inline bool rm2100_hnat_is_to_ppe(const struct sk_buff *skb)
{
	return skb->rm2100_hnat[2] == RM2100_HNAT_TO_PPE;
}
#else
static inline int rm2100_hnat_fe_start(void __iomem *base, struct device *dma_dev)
{
	return 0;
}

static inline void rm2100_hnat_fe_stop(void)
{
}

static inline bool rm2100_hnat_eth_rx(struct sk_buff *skb, u32 rxd4)
{
	return false;
}

static inline bool rm2100_hnat_active(void)
{
	return false;
}

static inline bool rm2100_hnat_is_to_ppe(const struct sk_buff *skb)
{
	return false;
}
#endif
#endif /* _LINUX_RM2100_HNAT_H */
