// SPDX-License-Identifier: GPL-2.0-only
#include <linux/etherdevice.h>
#include <linux/if_bridge.h>
#include <linux/if_vlan.h>
#include <linux/jhash.h>
#include <linux/netfilter_bridge.h>
#include <linux/netfilter_ipv4.h>
#include <linux/netfilter_ipv6.h>
#include <net/dsa.h>
#include <net/flow_dissector.h>
#include <net/netfilter/nf_conntrack.h>
#include <net/netfilter/nf_conntrack_helper.h>
#include <net/tcp.h>
#include <net/xfrm.h>
#include "nf_hnat_mtk.h"
#include "hnat.h"
#include "rm2100.h"

enum rm2100_forwarding {
	ROUTED = 1,
	BRIDGED = 2,
};

/* 由内核解析线上实际发送的二层封装和转换后的地址、端口。 */
struct flow_packet {
	struct flow_dissector_key_control control;
	struct flow_dissector_key_basic basic;
	struct flow_dissector_key_addrs addr;
	struct flow_dissector_key_ports ports;
	struct flow_dissector_key_vlan vlan, cvlan;
	struct flow_dissector_key_pppoe pppoe;
	struct flow_dissector_key_ip ip;
	struct flow_dissector_key_tcp tcp;
};

static struct flow_dissector parser;
#define FIELD(id, member) { .key_id = FLOW_DISSECTOR_KEY_##id, \
			    .offset = offsetof(struct flow_packet, member) }
static const struct flow_dissector_key fields[] = {
	FIELD(CONTROL, control), FIELD(BASIC, basic),
	FIELD(IPV4_ADDRS, addr.v4addrs), FIELD(IPV6_ADDRS, addr.v6addrs),
	FIELD(PORTS, ports), FIELD(VLAN, vlan), FIELD(CVLAN, cvlan),
	FIELD(PPPOE, pppoe), FIELD(IP, ip), FIELD(TCP, tcp),
};
#undef FIELD

static bool packet_keys(struct sk_buff *skb, struct flow_packet *p)
{
	struct ethhdr *eth = (struct ethhdr *)skb->data;
	__be16 proto;

	if (skb_headlen(skb) < ETH_HLEN || is_multicast_ether_addr(eth->h_dest) ||
	    !is_valid_ether_addr(eth->h_source) || skb->encapsulation)
		return false;
	proto = skb_vlan_tag_present(skb) ? skb->vlan_proto : eth->h_proto;
	if (!__skb_flow_dissect(dev_net(skb->dev), skb, &parser, p, skb->data,
				proto, ETH_HLEN, skb_headlen(skb),
				FLOW_DISSECTOR_F_STOP_AT_ENCAP))
		return false;
	if (p->control.flags & (FLOW_DIS_IS_FRAGMENT | FLOW_DIS_ENCAPSULATION) ||
	    p->cvlan.vlan_tpid ||
	    (p->vlan.vlan_tpid && p->vlan.vlan_tpid != htons(ETH_P_8021Q)))
		return false;
	if (p->basic.ip_proto == IPPROTO_TCP)
		return (ntohs(p->tcp.flags) & (TCPHDR_SYN | TCPHDR_FIN | TCPHDR_RST | TCPHDR_ACK))
			== TCPHDR_ACK;
	return p->basic.ip_proto == IPPROTO_UDP;
}

/* 绑定之前再次核实原始流，排除在排队期间重新分配的表项。 */
static u32 flow_cookie(const struct foe_entry *e)
{
	const u8 *tuple = (const u8 *)e + sizeof(u32);
	u32 size = IS_IPV4_HNAPT(e) ? 12 : 36;

	return jhash(tuple, size, READ_ONCE(rm2100_generation) ^ e->udib1.udp) | BIT(31);
}

static bool matches_ct(const struct foe_entry *e, const struct nf_conntrack_tuple *tuple)
{
	if ((tuple->dst.protonum != IPPROTO_TCP && tuple->dst.protonum != IPPROTO_UDP) ||
	    (tuple->dst.protonum == IPPROTO_UDP) != e->udib1.udp)
		return false;
	if (IS_IPV4_HNAPT(e)) {
		const struct hnat_ipv4_hnapt *v4 = &e->ipv4_hnapt;

		return tuple->src.l3num == NFPROTO_IPV4 &&
		       v4->sip == ntohl(tuple->src.u3.ip) &&
		       v4->dip == ntohl(tuple->dst.u3.ip) &&
		       v4->sport == ntohs(tuple->src.u.all) &&
		       v4->dport == ntohs(tuple->dst.u.all);
	}
	if (tuple->src.l3num != NFPROTO_IPV6)
		return false;
	const struct hnat_ipv6_5t_route *v6 = &e->ipv6_5t_route;

	return v6->sport == ntohs(tuple->src.u.all) && v6->dport == ntohs(tuple->dst.u.all) &&
	       v6->ipv6_sip0 == ntohl(tuple->src.u3.ip6[0]) &&
	       v6->ipv6_sip1 == ntohl(tuple->src.u3.ip6[1]) &&
	       v6->ipv6_sip2 == ntohl(tuple->src.u3.ip6[2]) &&
	       v6->ipv6_sip3 == ntohl(tuple->src.u3.ip6[3]) &&
	       v6->ipv6_dip0 == ntohl(tuple->dst.u3.ip6[0]) &&
	       v6->ipv6_dip1 == ntohl(tuple->dst.u3.ip6[1]) &&
	       v6->ipv6_dip2 == ntohl(tuple->dst.u3.ip6[2]) &&
	       v6->ipv6_dip3 == ntohl(tuple->dst.u3.ip6[3]);
}

static bool learnable(const struct foe_entry *e)
{
	return e->udib1.state == UNBIND && !e->udib1.sta &&
	       (IS_IPV4_HNAPT(e) || IS_IPV6_5T_ROUTE(e));
}

static unsigned int forward(void *priv, struct sk_buff *skb, const struct nf_hook_state *state)
{
	const struct foe_entry *e;
	struct nf_conn *ct;
	enum ip_conntrack_info info;
	bool bridge = state->pf == NFPROTO_BRIDGE;

	if (!rm2100_hnat_active() || !is_magic_tag_valid(skb) || !skb_hnat_is_hashed(skb))
		return NF_ACCEPT;
	if (skb_hnat_reason(skb) == HIT_BIND_KEEPALIVE_DUP_OLD_HDR) {
		atomic64_inc(&rm2100_stats.keepalive);
		return NF_DROP;
	}
	if (skb_hnat_reason(skb) != HIT_UNBIND_RATE_REACH || rm2100_marked(skb) ||
	    skb_hnat_alg(skb) || (skb_dst(skb) && dst_xfrm(skb_dst(skb))) ||
	    secpath_exists(skb) || skb->encapsulation)
		return NF_ACCEPT;
	e = hnat_priv->foe_table_cpu[0] + skb_hnat_entry(skb);
	if (!learnable(e))
		return NF_ACCEPT;
	dma_rmb();
	if (bridge) {
		if (!FROM_EXT(skb) && !IS_EXT(state->out))
			return NF_ACCEPT;
	} else {
		ct = nf_ct_get(skb, &info);
		if (!ct || !nf_ct_is_confirmed(ct) || nf_ct_is_dying(ct) ||
		    (info != IP_CT_ESTABLISHED && info != IP_CT_ESTABLISHED_REPLY) ||
		    nfct_help(ct) || test_bit(IPS_SEQ_ADJUST_BIT, &ct->status) ||
		    test_bit(IPS_OFFLOAD_BIT, &ct->status) ||
		    !matches_ct(e, nf_ct_tuple(ct, CTINFO2DIR(info))))
			return NF_ACCEPT;
	}
	skb_hnat_filled(skb) = bridge ? BRIDGED : ROUTED;
	skb->rm2100_hnat[2] = flow_cookie(e);
	return NF_ACCEPT;
}

static bool fill_network(struct foe_entry *e, const struct flow_packet *p, bool bridge,
			 unsigned int output, unsigned int id, u16 vlan_id)
{
	struct hnat_info_blk2 *info;
	u16 type = p->pppoe.type ? ETH_P_PPP_SES : ntohs(p->basic.n_proto);

	if (e->udib1.udp != (p->basic.ip_proto == IPPROTO_UDP))
		return false;
	if (IS_IPV4_HNAPT(e)) {
		struct hnat_ipv4_hnapt *v4 = &e->ipv4_hnapt;

		if (p->control.addr_type != FLOW_DISSECTOR_KEY_IPV4_ADDRS)
			return false;
		v4->new_sip = ntohl(p->addr.v4addrs.src);
		v4->new_dip = ntohl(p->addr.v4addrs.dst);
		v4->new_sport = ntohs(p->ports.src);
		v4->new_dport = ntohs(p->ports.dst);
		if (bridge && (v4->sip != v4->new_sip || v4->dip != v4->new_dip ||
			       v4->sport != v4->new_sport || v4->dport != v4->new_dport))
			return false;
		v4->act_dp = id;
		v4->vlan1 = vlan_id;
		v4->etype = type;
		info = &v4->iblk2;
	} else {
		struct hnat_ipv6_5t_route *v6 = &e->ipv6_5t_route;
		const struct flow_dissector_key_ipv6_addrs *ip = &p->addr.v6addrs;

		if (p->control.addr_type != FLOW_DISSECTOR_KEY_IPV6_ADDRS ||
		    v6->sport != ntohs(p->ports.src) || v6->dport != ntohs(p->ports.dst) ||
		    v6->ipv6_sip0 != ntohl(ip->src.s6_addr32[0]) ||
		    v6->ipv6_sip1 != ntohl(ip->src.s6_addr32[1]) ||
		    v6->ipv6_sip2 != ntohl(ip->src.s6_addr32[2]) ||
		    v6->ipv6_sip3 != ntohl(ip->src.s6_addr32[3]) ||
		    v6->ipv6_dip0 != ntohl(ip->dst.s6_addr32[0]) ||
		    v6->ipv6_dip1 != ntohl(ip->dst.s6_addr32[1]) ||
		    v6->ipv6_dip2 != ntohl(ip->dst.s6_addr32[2]) ||
		    v6->ipv6_dip3 != ntohl(ip->dst.s6_addr32[3]))
			return false;
		v6->act_dp = id;
		v6->vlan1 = vlan_id;
		v6->etype = type;
		info = &v6->iblk2;
	}
	info->dp = output;
	info->port_mg = 0x3f;
	info->dscp = p->ip.tos;
	return true;
}

/* 未知单播会复制到多个出口，只允许网桥已经学到的端口绑定流表。 */
static bool bridge_destination(struct net_device *dev, const u8 *mac, u16 vid)
{
	struct net_device_path_ctx ctx = {};
	struct net_device_path path = {};
	const struct net_device *br;

	if (!netif_is_bridge_port(dev))
		return true;
	br = netdev_master_upper_dev_get_rcu(dev);
	if (!br || !netif_is_bridge_master(br) || !br->netdev_ops->ndo_fill_forward_path)
		return false;
	ctx.dev = br;
	ether_addr_copy(ctx.daddr, mac);
	if (br_vlan_enabled(br)) {
		if (!vid && br_vlan_get_pvid_rcu(dev, &vid))
			return false;
		if (!vid)
			return false;
		ctx.num_vlans = 1;
		ctx.vlan[0].id = vid;
		ctx.vlan[0].proto = htons(ETH_P_8021Q);
	}
	return !br->netdev_ops->ndo_fill_forward_path(&ctx, &path) && ctx.dev == dev;
}

static void bind_flow(struct sk_buff *skb, struct net_device *dev, bool wifi)
{
	struct hnat_hw_path path = { .real_dev = dev };
	struct flow_packet p = {};
	struct foe_entry *foe, e = {};
	struct ethhdr *eth = (struct ethhdr *)skb->data;
	unsigned int input, id = 0, output;
	bool bridge;

	if (!rm2100_hnat_active() || !is_magic_tag_valid(skb) ||
	    !skb_hnat_is_hashed(skb) || skb_hnat_reason(skb) != HIT_UNBIND_RATE_REACH ||
	    (skb_hnat_filled(skb) != ROUTED && skb_hnat_filled(skb) != BRIDGED) ||
	    rm2100_marked(skb) || !netif_running(dev) || !netif_carrier_ok(dev) ||
	    !packet_keys(skb, &p) ||
	    !bridge_destination(dev, eth->h_dest, p.vlan.vlan_id))
		return;
	input = FROM_EXT(skb) ? skb_hnat_info(skb)->wcid : 0;
	if (wifi) {
		id = get_index_from_dev(dev);
		if (!id || id == input)
			return;
		output = NR_PDMA_PORT;
	} else if (dsa_user_dev_check(dev)) {
		output = NR_GMAC1_PORT;
	} else if (!strcmp(dev->name, hnat_priv->wan)) {
		output = NR_GMAC2_PORT;
	} else {
		return;
	}
	if (p.pppoe.type) {
		path.flags |= HNAT_PATH_PPPOE;
		path.pppoe_sid = ntohs(p.pppoe.session_id);
	}
	if (p.vlan.vlan_tpid) {
		path.flags |= HNAT_PATH_VLAN;
		path.vlan_id = p.vlan.vlan_id | (p.vlan.vlan_priority << VLAN_PRIO_SHIFT);
	}
	bridge = skb_hnat_filled(skb) == BRIDGED;
	foe = hnat_priv->foe_table_cpu[0] + skb_hnat_entry(skb);
	spin_lock_bh(&rm2100_foe_lock);
	if (!learnable(foe) || flow_cookie(foe) != skb->rm2100_hnat[2] ||
	    (input && !get_dev_from_index(input)) || (wifi && get_dev_from_index(id) != dev))
		goto out;
	e.bfib1.pkt_type = foe->udib1.pkt_type;
	e.bfib1.udp = foe->udib1.udp;
	memcpy((u8 *)&e + sizeof(u32), (u8 *)foe + sizeof(u32),
	       IS_IPV4_HNAPT(foe) ? 12 : 36);
	if (!fill_network(&e, &p, bridge, output, id, path.vlan_id))
		goto out;
	e = ppe_fill_L2_info(eth, e, &path);
	e = ppe_fill_info_blk(eth, e, &path);
	if (output == NR_GMAC1_PORT &&
	    (int)hnat_dsa_fill_stag(dev, &e, &path, ntohs(p.basic.n_proto), 0) < 0)
		goto out;
	e.bfib1.ttl = !bridge;
	e.bfib1.state = BIND;
	rm2100_bound_generation[skb_hnat_entry(skb)] = rm2100_generation;
	/* 先提交完整的转发参数，最后一次写入才允许 PPE 命中。 */
	memcpy((u8 *)foe + sizeof(u32), (u8 *)&e + sizeof(u32), sizeof(e) - sizeof(u32));
	dma_wmb();
	WRITE_ONCE(foe->ipv4_hnapt.info_blk1, e.ipv4_hnapt.info_blk1);
	dma_wmb();
	atomic64_inc(IS_IPV4_HNAPT((&e)) ? &rm2100_stats.bound_v4 : &rm2100_stats.bound_v6);
	if (input || id)
		atomic64_inc(&rm2100_stats.bound_wifi);
	if (rm2100_is_apcli(input) || rm2100_is_apcli(id))
		atomic64_inc(&rm2100_stats.bound_apcli);
	skb_hnat_filled(skb) = HNAT_INFO_FILLED;
out:
	spin_unlock_bh(&rm2100_foe_lock);
}

unsigned int rm2100_egress(void *priv, struct sk_buff *skb, const struct nf_hook_state *state)
{
	bind_flow(skb, state->out, false);
	return NF_ACCEPT;
}

bool rm2100_hnat_wifi_tx(struct sk_buff *skb)
{
	rcu_read_lock();
	bind_flow(skb, skb->dev, true);
	rcu_read_unlock();
	return false;
}
EXPORT_SYMBOL_GPL(rm2100_hnat_wifi_tx);

static const struct nf_hook_ops hooks[] = {
	{ .pf = NFPROTO_IPV4, .hooknum = NF_INET_FORWARD, .hook = forward, .priority = NF_IP_PRI_LAST },
	{ .pf = NFPROTO_IPV6, .hooknum = NF_INET_FORWARD, .hook = forward, .priority = NF_IP6_PRI_LAST },
	{ .pf = NFPROTO_BRIDGE, .hooknum = NF_BR_FORWARD, .hook = forward, .priority = NF_BR_PRI_LAST },
};

int rm2100_flow_init(void)
{
	skb_flow_dissector_init(&parser, fields, ARRAY_SIZE(fields));
	return nf_register_net_hooks(&init_net, hooks, ARRAY_SIZE(hooks));
}

void rm2100_flow_exit(void)
{
	nf_unregister_net_hooks(&init_net, hooks, ARRAY_SIZE(hooks));
}
