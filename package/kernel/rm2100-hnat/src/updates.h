/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RM2100_HNAT_UPDATES_H
#define RM2100_HNAT_UPDATES_H

#include <linux/etherdevice.h>
#include <linux/unaligned.h>

/* 通知只保存地址和状态，避免延长邻居和网桥端口的生命周期。 */
struct flow_update {
	u32 generation;
	u32 ip[4];
	u8 mac[ETH_ALEN];
	u8 family;
	bool valid;
};

#define UPDATE_LIMIT 32
struct flow_batch {
	unsigned int count;
	struct flow_update items[UPDATE_LIMIT];
};

static inline void merge_update(struct flow_batch *batch, const struct flow_update *update)
{
	unsigned int i;

	for (i = 0; i < batch->count; i++) {
		struct flow_update *item = &batch->items[i];

		if (item->family == update->family && item->valid == update->valid &&
		    ether_addr_equal(item->mac, update->mac) &&
		    !memcmp(item->ip, update->ip, sizeof(update->ip))) {
			item->generation = update->generation;
			return;
		}
	}
	if (batch->count == UPDATE_LIMIT) {
		/* 队列已满时合并成一次清理，覆盖本次通知前绑定的所有表项。 */
		batch->items[0] = (struct flow_update){ .generation = update->generation };
		batch->count = 1;
		return;
	}
	batch->items[batch->count++] = *update;
}

static inline bool neighbor_matches(const struct foe_entry *entry, const struct flow_update *update)
{
	const struct hnat_ipv6_5t_route *v6 = &entry->ipv6_5t_route;

	if (IS_IPV4_GRP(entry))
		return update->family == AF_INET && entry->ipv4_hnapt.new_dip == update->ip[0];
	return update->family == AF_INET6 &&
	       v6->ipv6_dip0 == update->ip[0] && v6->ipv6_dip1 == update->ip[1] &&
	       v6->ipv6_dip2 == update->ip[2] && v6->ipv6_dip3 == update->ip[3];
}

static inline bool update_matches(const struct foe_entry *entry, const struct flow_update *update,
				  const u8 *source, u32 bound, u32 generation)
{
	u32 hi = get_unaligned_be32(update->mac);
	u16 lo = get_unaligned_be16(update->mac + 4);
	bool dst, src;

	/* 用无符号差值比较先后顺序，序号回绕时仍跳过通知之后绑定的表项。 */
	if (generation - bound <= generation - update->generation)
		return false;
	if (update->family == AF_UNSPEC && is_zero_ether_addr(update->mac))
		return true;
	if (update->valid && !neighbor_matches(entry, update))
		return false;
	if (IS_IPV4_GRP(entry)) {
		dst = entry->ipv4_hnapt.dmac_hi == hi && entry->ipv4_hnapt.dmac_lo == lo;
		src = entry->ipv4_hnapt.smac_hi == hi && entry->ipv4_hnapt.smac_lo == lo;
	} else {
		dst = entry->ipv6_5t_route.dmac_hi == hi && entry->ipv6_5t_route.dmac_lo == lo;
		src = entry->ipv6_5t_route.smac_hi == hi && entry->ipv6_5t_route.smac_lo == lo;
	}
	if (update->valid)
		return !dst;
	return dst || src || ether_addr_equal(source, update->mac) ||
	       neighbor_matches(entry, update);
}

#endif
