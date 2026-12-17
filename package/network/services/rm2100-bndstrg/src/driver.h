/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RM2100_BNDSTRG_DRIVER_H
#define RM2100_BNDSTRG_DRIVER_H

#include <stddef.h>
#include <stdint.h>

/* MT7603E 与 MT7615D 的 BNDSTRG_DRIVER_VER 3.1.3，MIPS32 小端 ABI。 */
#define OID_BNDSTRG_MSG 0x0950
#define OID_WNM_EVENT 0x094b
#define OID_SET 0x8000
#define POST_CONNECTION_STEERING 2
#define BTM_REQUEST 3
#define BTM_RESPONSE 2
#define MAX_CLIENTS 64

enum action {
	CLI_EVENT = 1, CLI_ADD = 2, CLI_DEL = 3, CLI_STATUS_REQ = 4, CLI_STATUS_RSP = 5,
	INF_STATUS_QUERY = 8, INF_STATUS_RSP = 9, BNDSTRG_ONOFF = 12, REJECT_EVENT = 15,
	HEARTBEAT_MONITOR = 16, BNDSTRG_WNM_BTM = 17, BNDSTRG_NEIGHBOR_REPORT = 19
};
enum frame_type { PROBE = 0, DISASSOC = 1, ASSOC = 2, AUTH = 3 };
enum band { BAND_5G = 1, BAND_2G = 2 };

struct neighbor {
	uint8_t bssid[6];
	uint32_t info;
	uint8_t op_class, channel, phy;
} __attribute__((packed));

/* 驱动把邻居报告追加至 BTM 帧，请求长度只包含前面的四个字节。 */
struct btm_command {
	uint8_t command, size;
	uint32_t ifindex;
	uint8_t addr[6];
	uint32_t length;
	uint8_t mode;
	uint16_t disassoc_timer;
	uint8_t validity;
	struct neighbor candidate;
} __attribute__((packed));

struct btm_response {
	uint32_t ifindex;
	uint8_t addr[6];
	uint32_t length;
	uint8_t payload[];
} __attribute__((packed));

struct client_event {
	uint8_t type, band, channel, addr[6];
	union {
		struct { uint8_t ht, vht, nss, btm, wps; } assoc;
		struct { uint8_t ht, ios, vht, nss; int8_t rssi[4]; } probe;
		int8_t auth_rssi[4];
	};
};

struct client_status {
	uint8_t index, result, addr[6];
	int8_t rssi;
	uint32_t tx_rate, rx_rate;
	uint64_t tx_bytes, rx_bytes;
	uint8_t tx_phy, rx_phy, tx_mcs, rx_mcs, tx_bw, rx_bw;
	uint8_t tx_sgi, rx_sgi, tx_stbc, rx_stbc, tx_ant, rx_ant;
	uint64_t tx_packets, rx_packets;
};

struct bndstrg_msg {
	uint8_t action;
	union {
		struct client_event event;
		struct { uint8_t index, addr[6]; } entry;
		struct client_status status;
		char ifname[32];
		struct {
			uint8_t ready, channel, vht;
			uint32_t table_address;
			char ifname[32];
			uint8_t nvram, nss, band;
			uint32_t table_size;
		} info;
		struct { uint8_t band, channel, enabled, mode; char ifname[32]; } toggle;
		struct { uint8_t addr[6], band, channel, report[64]; } neighbor;
		struct btm_command btm;
		uint32_t owner;
	} data;
};

_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "Little endian required");
_Static_assert(sizeof(struct bndstrg_msg) == 80, "BNDSTRG_MSG");
_Static_assert(offsetof(struct bndstrg_msg, data) == 8, "BNDSTRG_MSG.data");
_Static_assert(offsetof(struct bndstrg_msg, data.info.table_size) == 52, "table_size");
_Static_assert(offsetof(struct bndstrg_msg, data.event.assoc.btm) == 20, "BTMSupport");
_Static_assert(offsetof(struct bndstrg_msg, data.status.rssi) == 16, "data_Rssi");
_Static_assert(sizeof(struct neighbor) == 13, "RRM_NEIGHBOR_REP_INFO");
_Static_assert(sizeof(struct btm_command) == 33, "wnm_command");
_Static_assert(offsetof(struct btm_command, candidate) == 20, "btm_req_data");
_Static_assert(sizeof(struct btm_response) == 14, "btm_rsp_data");

#endif
