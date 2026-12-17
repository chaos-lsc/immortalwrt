// SPDX-License-Identifier: GPL-2.0-only
#include <linux/bitfield.h>
#include <linux/etherdevice.h>
#include <linux/if_vlan.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/rtnetlink.h>
#include <linux/seq_file.h>
#include <linux/unaligned.h>
#include <linux/workqueue.h>
#include <net/dsa.h>
#include <net/neighbour.h>
#include <net/switchdev.h>
#include "nf_hnat_mtk.h"
#include "hnat.h"
#include "rm2100.h"
#include "updates.h"

/* MT7621 的 act_dp 只有六位。使用短编号，避免 ifindex 增长后被截断。 */
struct wifi_port {
	struct net_device __rcu *dev;
	bool apcli;
};

static struct wifi_port ports[MAX_IF_NUM];
/* 路由转发会改写源地址，保留进入 PPE 时的终端地址。 */
static u8 ingress_source[RM2100_HNAT_ENTRIES][ETH_ALEN] __aligned(2);
static unsigned int next_port;
static struct nf_hook_ops wired[4];
struct rm2100_counters rm2100_stats;
DEFINE_SPINLOCK(rm2100_foe_lock);
u32 rm2100_generation;
u32 rm2100_bound_generation[RM2100_HNAT_ENTRIES];

static const struct mtk_hnat_data mt7621_data = {
	.num_of_sch = 2,
	.version = MTK_HNAT_V1_1,
};

struct net_device *get_dev_from_index(int index)
{
	if (index <= 0 || index >= ARRAY_SIZE(ports))
		return NULL;
	return rcu_dereference(ports[index].dev);
}

int get_index_from_dev(const struct net_device *dev)
{
	int i;

	for (i = 1; i < ARRAY_SIZE(ports); i++)
		if (rcu_access_pointer(ports[i].dev) == dev)
			return i;
	return 0;
}

bool rm2100_is_apcli(unsigned int index)
{
	return index && index < ARRAY_SIZE(ports) && READ_ONCE(ports[index].apcli);
}

int rm2100_hnat_wifi_register(struct net_device *dev, bool apcli)
{
	int i;

	ASSERT_RTNL();
	if (!net_eq(dev_net(dev), &init_net))
		return -EOPNOTSUPP;
	if (get_index_from_dev(dev))
		return -EALREADY;
	for (i = 1; i < ARRAY_SIZE(ports); i++) {
		next_port = next_port % MAX_EXT_DEVS + 1;
		if (rcu_access_pointer(ports[next_port].dev))
			continue;
		dev_hold(dev);
		WRITE_ONCE(ports[next_port].apcli, apcli);
		rcu_assign_pointer(ports[next_port].dev, dev);
		return 0;
	}
	return -ENOSPC;
}
EXPORT_SYMBOL_GPL(rm2100_hnat_wifi_register);

void rm2100_hnat_wifi_unregister(struct net_device *dev)
{
	int id;

	ASSERT_RTNL();
	id = get_index_from_dev(dev);
	if (!id)
		return;
	RCU_INIT_POINTER(ports[id].dev, NULL);
	rm2100_flush();
	synchronize_net();
	dev_put(dev);
}
EXPORT_SYMBOL_GPL(rm2100_hnat_wifi_unregister);

#define SCAN_STEP 64
static struct flow_batch pending;

static void clear_entries(const struct flow_update *updates, unsigned int nr,
			  unsigned int first, unsigned int end)
{
	unsigned int i, j, count = 0;

	lockdep_assert_held(&rm2100_foe_lock);
	for (i = first; i < end; i++) {
		struct foe_entry *entry = hnat_priv->foe_table_cpu[0] + i;

		if (!entry_hnat_is_bound(entry))
			continue;
		dma_rmb();
		for (j = 0; j < nr; j++) {
			if (!update_matches(entry, &updates[j], ingress_source[i],
					    rm2100_bound_generation[i], rm2100_generation))
				continue;
			WRITE_ONCE(entry->ipv4_hnapt.info_blk1, 0);
			count++;
			break;
		}
	}
	if (count) {
		dma_wmb();
		hnat_cache_ebl(1);
		atomic64_add(count, &rm2100_stats.flushed);
	}
}

static void apply_updates(struct work_struct *work)
{
	/* 同一 work_struct 的回调串行执行，复用固定的批处理缓冲区。 */
	static struct flow_update updates[UPDATE_LIMIT];
	unsigned int nr, first;

	spin_lock_bh(&rm2100_foe_lock);
	nr = pending.count;
	memcpy(updates, pending.items, nr * sizeof(*updates));
	pending.count = 0;
	spin_unlock_bh(&rm2100_foe_lock);
	if (!nr)
		return;
	for (first = 0; first < RM2100_HNAT_ENTRIES; first += SCAN_STEP) {
		spin_lock_bh(&rm2100_foe_lock);
		clear_entries(updates, nr, first, min(first + SCAN_STEP, RM2100_HNAT_ENTRIES));
		spin_unlock_bh(&rm2100_foe_lock);
		cond_resched();
	}
}
static DECLARE_WORK(update_work, apply_updates);

static void queue_update(struct flow_update *update)
{
	rcu_read_lock();
	if (!rm2100_hnat_active())
		goto out;
	spin_lock_bh(&rm2100_foe_lock);
	WRITE_ONCE(rm2100_generation, rm2100_generation + 1);
	update->generation = rm2100_generation;
	merge_update(&pending, update);
	spin_unlock_bh(&rm2100_foe_lock);
	schedule_work(&update_work);
out:
	rcu_read_unlock();
}

static void flush_now(const u8 *mac)
{
	struct flow_update update = {};

	if (mac)
		memcpy(update.mac, mac, ETH_ALEN);
	rcu_read_lock();
	if (!rm2100_hnat_active())
		goto out;
	spin_lock_bh(&rm2100_foe_lock);
	WRITE_ONCE(rm2100_generation, rm2100_generation + 1);
	update.generation = rm2100_generation;
	clear_entries(&update, 1, 0, RM2100_HNAT_ENTRIES);
	spin_unlock_bh(&rm2100_foe_lock);
out:
	rcu_read_unlock();
}

void rm2100_flush(void)
{
	flush_now(NULL);
}

void rm2100_hnat_wifi_flush(const u8 *mac)
{
	if (mac && !is_zero_ether_addr(mac))
		flush_now(mac);
}
EXPORT_SYMBOL_GPL(rm2100_hnat_wifi_flush);

/* 未命中时 PPE 将内部 VLAN 送回 QDMA，用它恢复初始无线接口。 */
bool rm2100_hnat_wifi_rx(struct sk_buff *skb)
{
	struct net_device *ppd;
	struct ethhdr *eth;
	unsigned int id;
	bool consumed = false;

	memset(skb->rm2100_hnat, 0, sizeof(skb->rm2100_hnat));
	if (rm2100_marked(skb) || skb_headlen(skb) < ETH_HLEN || skb_vlan_tag_present(skb))
		return false;
	eth = (struct ethhdr *)skb->data;
	if (is_multicast_ether_addr(eth->h_dest) ||
	    (eth->h_proto != htons(ETH_P_IP) && eth->h_proto != htons(ETH_P_IPV6)))
		return false;
	rcu_read_lock();
	if (!rm2100_hnat_active())
		goto out;
	id = get_index_from_dev(skb->dev);
	ppd = dev_get_by_name_rcu(&init_net, hnat_priv->ppd);
	if (!id || !netif_carrier_ok(skb->dev) || !ppd ||
	    !netif_running(ppd) || !netif_carrier_ok(ppd))
		goto out;
	skb_reset_mac_header(skb);
	skb_set_network_header(skb, ETH_HLEN);
	skb->protocol = eth->h_proto;
	skb->dev = ppd;
	__vlan_hwaccel_put_tag(skb, htons(ETH_P_8021Q), id);
	rm2100_hnat_set_to_ppe(skb);
	atomic64_inc(&rm2100_stats.ext_rx);
	dev_queue_xmit(skb);
	consumed = true;
out:
	rcu_read_unlock();
	return consumed;
}
EXPORT_SYMBOL_GPL(rm2100_hnat_wifi_rx);

static bool receive_external(struct sk_buff *skb)
{
	struct net_device *dev;
	u16 tci;

	skb_reset_mac_header(skb);
	skb->protocol = eth_hdr(skb)->h_proto;
	if (skb->protocol != htons(ETH_P_8021Q) || !pskb_may_pull(skb, VLAN_ETH_HLEN) ||
	    __vlan_get_tag(skb, &tci) || skb_vlan_pop(skb))
		goto drop;
	dev = get_dev_from_index(tci & VLAN_VID_MASK);
	if (!dev || !netif_running(dev) || !netif_carrier_ok(dev))
		goto drop;
	skb_hnat_iface(skb) = FOE_MAGIC_EXT;
	skb_hnat_info(skb)->wcid = tci & VLAN_VID_MASK;
	skb->protocol = eth_type_trans(skb, dev);
	atomic64_inc(&rm2100_stats.ext_return);
	netif_rx(skb);
	return true;
drop:
	atomic64_inc(&rm2100_stats.ext_drop);
	kfree_skb(skb);
	return true;
}

static bool receive_ethernet(struct sk_buff *skb, u32 rxd4)
{
	unsigned int src = FIELD_GET(GENMASK(21, 19), rxd4);

	memset(skb->rm2100_hnat, 0, sizeof(skb->rm2100_hnat));
	if (unlikely(skb_headlen(skb) < ETH_HLEN))
		return false;
	skb_hnat_entry(skb) = FIELD_GET(GENMASK(13, 0), rxd4);
	skb_hnat_reason(skb) = FIELD_GET(GENMASK(18, 14), rxd4);
	skb_hnat_sport(skb) = src;
	skb_hnat_magic_tag(skb) = HNAT_MAGIC_TAG;
	skb_hnat_iface(skb) = src == NR_GMAC2_PORT ? FOE_MAGIC_GE_WAN : FOE_MAGIC_GE_LAN;
	if (skb_hnat_reason(skb) == HIT_UNBIND_RATE_REACH && skb_hnat_is_hashed(skb)) {
		const struct ethhdr *eth = (const struct ethhdr *)skb->data;

		spin_lock_bh(&rm2100_foe_lock);
		ether_addr_copy(ingress_source[skb_hnat_entry(skb)], eth->h_source);
		spin_unlock_bh(&rm2100_foe_lock);
	}
	if (rm2100_deliver_wifi(skb))
		return true;
	if (src == NR_QDMA_PORT)
		return receive_external(skb);
	return false;
}

static int register_egress(struct net_device *dev)
{
	struct nf_hook_ops *ops;
	int i, err;

	if (!dsa_user_dev_check(dev) && strcmp(dev->name, hnat_priv->wan))
		return 0;
	for (i = 0; i < ARRAY_SIZE(wired); i++)
		if (wired[i].dev == dev)
			return 0;
	for (i = 0; i < ARRAY_SIZE(wired); i++) {
		ops = &wired[i];
		if (ops->dev)
			continue;
		ops->dev = dev;
		ops->pf = NFPROTO_NETDEV;
		ops->hooknum = NF_NETDEV_EGRESS;
		ops->priority = INT_MAX;
		ops->hook = rm2100_egress;
		err = nf_register_net_hook(&init_net, ops);
		if (err)
			ops->dev = NULL;
		return err;
	}
	return -ENOSPC;
}

static void unregister_egress(struct net_device *dev)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(wired); i++) {
		if (wired[i].dev != dev)
			continue;
		nf_unregister_net_hook(&init_net, &wired[i]);
		wired[i].dev = NULL;
	}
}

static int device_event(struct notifier_block *nb, unsigned long event, void *info)
{
	struct net_device *dev = netdev_notifier_info_to_dev(info);

	if (!net_eq(dev_net(dev), &init_net))
		return NOTIFY_DONE;
	switch (event) {
	case NETDEV_REGISTER:
		return notifier_from_errno(register_egress(dev));
	case NETDEV_CHANGENAME:
		unregister_egress(dev);
		rm2100_flush();
		return notifier_from_errno(register_egress(dev));
	case NETDEV_CHANGE:
		if (rm2100_is_apcli(get_index_from_dev(dev)) ||
		    dsa_user_dev_check(dev) || !strcmp(dev->name, hnat_priv->wan))
			rm2100_flush();
		break;
	case NETDEV_UNREGISTER:
		unregister_egress(dev);
		fallthrough;
	case NETDEV_DOWN:
	case NETDEV_CHANGEADDR:
	case NETDEV_CHANGEMTU:
	case NETDEV_CHANGEUPPER:
		rm2100_flush();
		break;
	}
	return NOTIFY_DONE;
}

static struct notifier_block devices = { .notifier_call = device_event };

static int neighbor_event(struct notifier_block *nb, unsigned long event, void *info)
{
	struct neighbour *n = info;
	struct flow_update update = {};
	unsigned int i;
	u8 state;
	bool dead;

	if (event != NETEVENT_NEIGH_UPDATE || n->dev->addr_len != ETH_ALEN ||
	    !net_eq(dev_net(n->dev), &init_net) ||
	    (n->tbl->family != AF_INET && n->tbl->family != AF_INET6))
		return NOTIFY_DONE;
	state = READ_ONCE(n->nud_state);
	dead = READ_ONCE(n->dead);
	if (!dead && !(state & (NUD_CONNECTED | NUD_STALE | NUD_FAILED)))
		return NOTIFY_DONE;
	update.family = n->tbl->family;
	update.valid = !dead && (state & NUD_VALID);
	neigh_ha_snapshot(update.mac, n, n->dev);
	for (i = 0; i < (update.family == AF_INET ? 1 : 4); i++)
		update.ip[i] = get_unaligned_be32(n->primary_key + i * sizeof(u32));
	queue_update(&update);
	return NOTIFY_DONE;
}

static struct notifier_block neighbors = { .notifier_call = neighbor_event };

static int fdb_event(struct notifier_block *nb, unsigned long event, void *info)
{
	const struct switchdev_notifier_fdb_info *fdb = info;
	struct flow_update update = {};

	/* 网桥在 MAC 迁移时会先通知删除旧端口上的表项。 */
	if (event != SWITCHDEV_FDB_DEL_TO_DEVICE || fdb->is_local ||
	    !net_eq(dev_net(switchdev_notifier_info_to_dev(info)), &init_net))
		return NOTIFY_DONE;
	memcpy(update.mac, fdb->addr, ETH_ALEN);
	if (is_valid_ether_addr(update.mac))
		queue_update(&update);
	return NOTIFY_DONE;
}

static struct notifier_block fdb_events = { .notifier_call = fdb_event };

static int start_engine(void __iomem *base, void *table, dma_addr_t dma)
{
	int err = rm2100_sdk_start(base, table, dma);

	if (err)
		return err;
	memset(ingress_source, 0, sizeof(ingress_source));
	WRITE_ONCE(rm2100_generation, rm2100_generation + 1);
	set_gmac_ppe_fwd(NR_GMAC1_PORT, 1);
	set_gmac_ppe_fwd(NR_GMAC2_PORT, 1);
	return 0;
}

static void stop_engine(void)
{
	/* FE 已经禁止新回调并等待 RCU 读者退出，释放流表前等待扫描结束。 */
	cancel_work_sync(&update_work);
	pending.count = 0;
	rm2100_sdk_stop();
}

static const struct rm2100_hnat_ops operations = {
	.eth_rx = receive_ethernet,
	.fe_start = start_engine,
	.fe_stop = stop_engine,
};

static int status_show(struct seq_file *s, void *unused)
{
	unsigned int i, bound = 0;
	bool active;

	rcu_read_lock();
	active = rm2100_hnat_active();
	if (active)
		for (i = 0; i < hnat_priv->foe_etry_num; i++)
			if (entry_hnat_is_bound((&hnat_priv->foe_table_cpu[0][i])))
				bound++;
	for (i = 1; i < ARRAY_SIZE(ports); i++) {
		struct net_device *dev = get_dev_from_index(i);

		if (dev)
			seq_printf(s, "port %u %s %s\n", i, dev->name,
				   rm2100_is_apcli(i) ? "apcli" : "ap");
	}
	rcu_read_unlock();
	seq_printf(s, "active %u\nentries %u\nbound %u\n", active, hnat_priv->foe_etry_num, bound);
#define COUNTER(n) seq_printf(s, #n " %lld\n", atomic64_read(&rm2100_stats.n))
	COUNTER(ext_rx);
	COUNTER(ext_return);
	COUNTER(ext_tx);
	COUNTER(ext_drop);
	COUNTER(keepalive);
	COUNTER(bound_v4);
	COUNTER(bound_v6);
	COUNTER(bound_wifi);
	COUNTER(bound_apcli);
	COUNTER(flushed);
#undef COUNTER
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(status);

static int load_names(struct mtk_hnat *h)
{
	struct device_node *np = h->dev->of_node;
	const char *lan, *wan, *ppd;
	u32 gmacs, ppes;

	if (of_property_read_string(np, "mtketh-lan", &lan) ||
	    of_property_read_string(np, "mtketh-wan", &wan) ||
	    of_property_read_string(np, "mtketh-ppd", &ppd) ||
	    of_property_read_u32(np, "mtketh-max-gmac", &gmacs) || gmacs != 2 ||
	    of_property_read_u32(np, "mtketh-ppe-num", &ppes) || ppes != 1)
		return -EINVAL;
	if (strscpy(h->lan, lan) < 0 || strscpy(h->wan, wan) < 0 ||
	    strscpy(h->ppd, ppd) < 0 || !strcmp(lan, wan) || strcmp(lan, ppd))
		return -EINVAL;
	h->gmac_num = gmacs;
	h->ppe_num = ppes;
	return 0;
}

static int rm2100_probe(struct platform_device *pdev)
{
	struct mtk_hnat *h;
	int err;

	if (!of_machine_is_compatible("xiaomi,redmi-router-ac2100"))
		return -ENODEV;
	h = devm_kzalloc(&pdev->dev, sizeof(*h), GFP_KERNEL);
	if (!h)
		return -ENOMEM;
	h->dev = &pdev->dev;
	h->data = &mt7621_data;
	h->foe_etry_num = RM2100_HNAT_ENTRIES;
	h->etry_num_cfg = TABLE_8K;
	err = load_names(h);
	if (err)
		return err;
	hnat_priv = h;
	err = rm2100_flow_init();
	if (err)
		goto wait_flows;
	err = register_netdevice_notifier(&devices);
	if (err)
		goto remove_flows;
	err = register_netevent_notifier(&neighbors);
	if (err)
		goto remove_devices;
	err = register_switchdev_notifier(&fdb_events);
	if (err)
		goto remove_neighbors;
	err = rm2100_hnat_register(&operations);
	if (err)
		goto remove_fdb;
	h->root = debugfs_create_dir("rm2100_hnat", NULL);
	debugfs_create_file("status", 0400, h->root, h, &status_fops);
	return 0;

remove_fdb:
	unregister_switchdev_notifier(&fdb_events);
remove_neighbors:
	unregister_netevent_notifier(&neighbors);
remove_devices:
	unregister_netdevice_notifier(&devices);
remove_flows:
	rm2100_flow_exit();
wait_flows:
	synchronize_net();
	return err;
}

static void rm2100_remove(struct platform_device *pdev)
{
	debugfs_remove_recursive(hnat_priv->root);
	rm2100_hnat_unregister(&operations);
	unregister_switchdev_notifier(&fdb_events);
	unregister_netevent_notifier(&neighbors);
	unregister_netdevice_notifier(&devices);
	rm2100_flow_exit();
	synchronize_net();
}

static const struct of_device_id rm2100_match[] = {
	{ .compatible = "mediatek,mtk-hnat_v1" },
	{}
};
MODULE_DEVICE_TABLE(of, rm2100_match);

static struct platform_driver rm2100_driver = {
	.driver = {
		.name = "rm2100-hnat",
		.of_match_table = rm2100_match,
		.suppress_bind_attrs = true,
	},
	.remove = rm2100_remove,
};
module_platform_driver_probe(rm2100_driver, rm2100_probe);
