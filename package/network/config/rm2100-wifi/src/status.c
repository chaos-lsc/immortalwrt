// SPDX-License-Identifier: GPL-2.0-only
#include <err.h>
#include <ifaddrs.h>
#include <iwlib.h>
#include <json-c/json.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RTPRIV_IOCTL_GET_MAC_TABLE_STRUCT (SIOCIWFIRSTPRIV + 0x1f)

/* 两个驱动的 RT_802_11_MAC_ENTRY 在 LastRxRate 之前使用相同的偏移。
 * MT7603E 的第四个 RSSI 字节属于填充区域，实际仅使用两根天线。 */
struct station {
	uint8_t ap_idx;
	struct ether_addr addr;
	uint8_t aid, psm, mimo_ps;
	int8_t rssi[4];
	uint32_t connected_time;
	uint16_t tx_rate;
	uint32_t rx_rate;
};

struct mt7615_station {
	struct station sta;
	int16_t stream_snr[3], sounding_snr[3];
};

struct mt7603_table {
	uint32_t count;
	struct station entry[41];
};

struct mt7615_table {
	uint32_t count;
	struct mt7615_station entry[75];
};

_Static_assert(offsetof(struct station, rssi) == 10, "AvgRssi0");
_Static_assert(offsetof(struct station, tx_rate) == 20, "TxRate");
_Static_assert(offsetof(struct station, rx_rate) == 24, "LastRxRate");
_Static_assert(sizeof(struct mt7603_table) == 1152, "MT7603E MAC table");
_Static_assert(sizeof(struct mt7615_table) == 3004, "MT7615D MAC table");

static void add(json_object *obj, const char *key, json_object *value)
{
	if (!value || json_object_object_add(obj, key, value))
		errx(EXIT_FAILURE, "json-c: %s", key);
}

/* SDK 将 HTTRANSMIT_SETTING.word 同时用于发送和接收速率。
 * 返回值的单位为 0.1 Mbps，零表示没有可确认的测量值。 */
static unsigned int rate_tenths(uint32_t word, bool is_5g)
{
	static const unsigned int cck[] = { 10, 20, 55, 110 };
	static const unsigned int ofdm[] = {
		60, 90, 120, 180, 240, 360, 480, 540,
		480, 240, 120, 60, 540, 360, 180, 90
	};
	static const unsigned int carriers[] = { 52, 108, 234, 468 };
	static const unsigned int bits_times_six[] = { 3, 6, 9, 12, 18, 24, 27, 30, 36, 40 };
	unsigned int mcs = word & 63, bw = (word >> 7) & 3;
	unsigned int nss, divisor, numerator;
	bool short_gi = word & 0x200;

	if (!word || word > UINT16_MAX)
		return 0;
	switch (word >> 13) {
	case 0: /* CCK */
		if (is_5g || bw || mcs == 4 || mcs > 7)
			return 0;
		return cck[mcs & 3];
	case 1: /* OFDM，发送使用索引，接收使用硬件编号。 */
		return !bw && mcs < 16 ? ofdm[mcs] : 0;
	case 2: /* HT Mixed */
	case 3: /* HT Greenfield */
		if (bw > 1 || mcs > 32)
			return 0;
		if (mcs == 32)
			return bw == 1 ? (short_gi ? 67 : 60) : 0;
		nss = (mcs >> 3) + 1;
		if (!is_5g && nss > 2)
			return 0;
		mcs &= 7;
		break;
	case 4: /* VHT */
		nss = (mcs >> 4) + 1;
		mcs &= 15;
		if (!is_5g || mcs > 9 || (bw == 0 && mcs == 9 && nss != 3) ||
		    (bw == 2 && mcs == 6 && nss == 3) ||
		    (bw == 3 && nss > 2))
			return 0;
		break;
	default:
		return 0;
	}

	/* 每个 OFDM 符号持续 3.6 或 4 微秒，保留一位小数。 */
	divisor = 6 * (short_gi ? 36 : 40);
	numerator = carriers[bw] * nss * bits_times_six[mcs] * 100;
	return (numerator + divisor / 2) / divisor;
}

static void add_rate(json_object *obj, uint32_t word, bool is_5g, bool tx)
{
	unsigned int rate = rate_tenths(word, is_5g);
	char value[16];

	if (!rate)
		return;
	add(obj, tx ? "tx_bw" : "rx_bw", json_object_new_int(20 << ((word >> 7) & 3)));
	snprintf(value, sizeof(value), "%u.%u", rate / 10, rate % 10);
	add(obj, tx ? "tx_rate" : "rx_rate", json_object_new_double_s(rate / 10.0, value));
}

static void read_stations(int fd, const char *name, bool is_5g, unsigned int ap_idx,
			  json_object *result)
{
	union {
		struct mt7603_table mt7603;
		struct mt7615_table mt7615;
	} table = { 0 };
	struct iwreq req = { 0 };
	size_t length = is_5g ? sizeof(table.mt7615) : sizeof(table.mt7603);
	json_object *list;
	uint32_t count;

	req.u.data.pointer = &table;
	req.u.data.length = length;
	if (iw_get_ext(fd, name, RTPRIV_IOCTL_GET_MAC_TABLE_STRUCT, &req) < 0)
		err(EXIT_FAILURE, "%s: MAC_TABLE_STRUCT", name);
	count = is_5g ? table.mt7615.count : table.mt7603.count;
	if (req.u.data.length != length || count > (is_5g ? 75U : 41U))
		errx(EXIT_FAILURE, "%s: invalid MAC_TABLE_STRUCT", name);
	list = json_object_new_array();
	add(result, name, list);
	for (uint32_t i = 0; i < count; i++) {
		const struct station *sta = is_5g ? &table.mt7615.entry[i].sta
						  : &table.mt7603.entry[i];
		char mac[18];
		json_object *obj;
		int rssi = -127;

		/* MT7603E 的查询结果包含全部 BSS。 */
		if (sta->ap_idx != ap_idx)
			continue;
		obj = json_object_new_object();
		if (!obj || json_object_array_add(list, obj))
			errx(EXIT_FAILURE, "json-c: %s", name);
		iw_ether_ntop(&sta->addr, mac);
		add(obj, "mac", json_object_new_string(mac));
		for (int j = 0; j < (is_5g ? 4 : 2); j++)
			if (sta->rssi[j] < 0 && sta->rssi[j] > rssi)
				rssi = sta->rssi[j];
		if (rssi > -127)
			add(obj, "rssi", json_object_new_int(rssi));
		add_rate(obj, sta->tx_rate, is_5g, true);
		add_rate(obj, sta->rx_rate, is_5g, false);
	}
}

int main(int argc, char **argv)
{
	struct ifaddrs *interfaces;
	json_object *result;
	const char *output;
	int fd;

	if (argc != 1)
		errx(EXIT_FAILURE, "usage: %s", argv[0]);
	if (getifaddrs(&interfaces))
		err(EXIT_FAILURE, "getifaddrs");
	fd = iw_sockets_open();
	if (fd < 0)
		err(EXIT_FAILURE, "iw_sockets_open");
	result = json_object_new_object();
	if (!result)
		errx(EXIT_FAILURE, "json-c: object");
	for (struct ifaddrs *it = interfaces; it; it = it->ifa_next) {
		const char *name = it->ifa_name;
		const char *suffix;
		bool is_5g;
		unsigned long index;

		if (!it->ifa_addr || it->ifa_addr->sa_family != AF_PACKET ||
		    !(it->ifa_flags & IFF_UP) || strncmp(name, "ra", 2))
			continue;
		is_5g = name[2] == 'i';
		suffix = name + (is_5g ? 3 : 2);
		if (!*suffix || suffix[strspn(suffix, "0123456789")])
			continue;
		index = strtoul(suffix, NULL, 10);
		if (index <= UINT8_MAX)
			read_stations(fd, name, is_5g, index, result);
	}
	iw_sockets_close(fd);
	freeifaddrs(interfaces);
	output = json_object_to_json_string_ext(result, JSON_C_TO_STRING_PLAIN);
	if (!output || puts(output) == EOF || fflush(stdout))
		err(EXIT_FAILURE, "stdout");
	json_object_put(result);
	return EXIT_SUCCESS;
}
