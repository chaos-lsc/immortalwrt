// SPDX-License-Identifier: GPL-2.0-only
#include <linux/etherdevice.h>
#include "nf_hnat_mtk.h"
#include "hnat.h"
#include "rm2100.h"
#include "updates.h"

static struct sk_buff packet;
/* nf_ct_set 使用指针最低三位存放连接跟踪状态。 */
static struct nf_conn connection __aligned(8);
static struct foe_entry flow;
static struct flow_batch batch;
static u8 source[ETH_ALEN] __aligned(2);

#define CHECK(expr) ((expr) ? (void)0 : __builtin_exit(__LINE__))

int main(void)
{
	struct flow_update notice = { .generation = 23 };
	unsigned int i;

	CHECK(!rm2100_marked(&packet));
	packet.mark = 1;
	CHECK(rm2100_marked(&packet));
	packet.mark = 0;
	nf_ct_set(&packet, &connection, IP_CT_ESTABLISHED);
	CHECK(!rm2100_marked(&packet));
	connection.mark = 0x100;
	CHECK(rm2100_marked(&packet));

	/* 网桥删除 MAC 时需要覆盖下行流量和源地址已经转换的上行流量。 */
	flow.bfib1.pkt_type = IPV4_HNAPT;
	flow.ipv4_hnapt.new_dip = 0xc0a80101;
	flow.ipv4_hnapt.dmac_hi = 0x02112233;
	flow.ipv4_hnapt.dmac_lo = 0x4455;
	put_unaligned_be32(0x02112233, notice.mac);
	put_unaligned_be16(0x4455, notice.mac + 4);
	CHECK(update_matches(&flow, &notice, source, 22, 24));
	notice.mac[5] = 0x56;
	CHECK(!update_matches(&flow, &notice, source, 22, 24));
	ether_addr_copy(source, notice.mac);
	CHECK(update_matches(&flow, &notice, source, 22, 24));

	notice.family = AF_INET;
	notice.valid = true;
	notice.ip[0] = 0xc0a80101;
	CHECK(update_matches(&flow, &notice, source, 22, 24));
	notice.mac[5] = 0x55;
	CHECK(!update_matches(&flow, &notice, source, 22, 24));
	notice.valid = false;
	CHECK(update_matches(&flow, &notice, source, 22, 24));

	flow.bfib1.pkt_type = IPV6_5T_ROUTE;
	flow.ipv6_5t_route.ipv6_dip0 = 0x20010db8;
	flow.ipv6_5t_route.ipv6_dip1 = 0;
	flow.ipv6_5t_route.ipv6_dip2 = 0;
	flow.ipv6_5t_route.ipv6_dip3 = 1;
	notice.valid = true;
	notice.family = AF_INET6;
	notice.ip[0] = 0x20010db8;
	CHECK(!update_matches(&flow, &notice, source, 22, 24));
	notice.ip[3] = 1;
	CHECK(update_matches(&flow, &notice, source, 22, 24));
	CHECK(!update_matches(&flow, &notice, source, 23, 24));
	CHECK(!update_matches(&flow, &notice, source, 24, 24));
	notice.generation = U32_MAX;
	CHECK(update_matches(&flow, &notice, source, U32_MAX - 1, 1));
	CHECK(!update_matches(&flow, &notice, source, 0, 1));

	/* 相同通知使用最新序号。达到队列上限时仍需保留新连接。 */
	merge_update(&batch, &notice);
	notice.generation = 1;
	merge_update(&batch, &notice);
	CHECK(batch.count == 1 && batch.items[0].generation == 1);
	for (i = 2; i <= UPDATE_LIMIT; i++) {
		notice.ip[3] = i;
		merge_update(&batch, &notice);
	}
	CHECK(batch.count == UPDATE_LIMIT);
	notice.generation = 2;
	notice.valid = false;
	merge_update(&batch, &notice);
	CHECK(batch.count == 1);
	CHECK(update_matches(&flow, &batch.items[0], source, 1, 3));
	CHECK(!update_matches(&flow, &batch.items[0], source, 2, 3));
	return 0;
}
