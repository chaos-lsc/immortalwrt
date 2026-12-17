/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RM2100_HNAT_PRIVATE_H
#define RM2100_HNAT_PRIVATE_H

#include <linux/netfilter.h>
#include <linux/rm2100_hnat.h>
#include <net/netfilter/nf_conntrack.h>
#include <rm2100-hnat-wifi.h>

struct rm2100_counters {
	atomic64_t ext_rx, ext_return, ext_tx, ext_drop, keepalive;
	atomic64_t bound_v4, bound_v6, bound_wifi, bound_apcli, flushed;
};

extern struct rm2100_counters rm2100_stats;
extern spinlock_t rm2100_foe_lock;
extern u32 rm2100_generation;
extern u32 rm2100_bound_generation[RM2100_HNAT_ENTRIES];

static inline bool rm2100_marked(const struct sk_buff *skb)
{
	enum ip_conntrack_info info;
	const struct nf_conn *ct = nf_ct_get(skb, &info);

	return skb->mark || (ct && READ_ONCE(ct->mark));
}

struct net_device *get_dev_from_index(int index);
int get_index_from_dev(const struct net_device *dev);
bool rm2100_is_apcli(unsigned int index);
bool rm2100_deliver_wifi(struct sk_buff *skb);
void rm2100_flush(void);
int rm2100_flow_init(void);
void rm2100_flow_exit(void);
unsigned int rm2100_egress(void *priv, struct sk_buff *skb,
			   const struct nf_hook_state *state);
struct foe_entry ppe_fill_L2_info(struct ethhdr *eth, struct foe_entry entry,
				  struct hnat_hw_path *hw_path);
struct foe_entry ppe_fill_info_blk(struct ethhdr *eth, struct foe_entry entry,
				   struct hnat_hw_path *hw_path);

#endif
