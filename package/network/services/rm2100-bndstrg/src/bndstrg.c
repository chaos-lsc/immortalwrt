/* SPDX-License-Identifier: GPL-2.0-only */
#include <iwlib.h>
#include <json-c/json.h>
#include <libmnl/libmnl.h>
#include <linux/rtnetlink.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <sys/file.h>
#include <sys/signalfd.h>
#include <time.h>

#include "driver.h"

#define STATUS_FILE "/var/run/rm2100/bndstrg.json"
#define MAC "%02x:%02x:%02x:%02x:%02x:%02x"
#define ADDRESS(a) (a)[0], (a)[1], (a)[2], (a)[3], (a)[4], (a)[5]
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

struct radio {
	const char *name;
	int index, threshold;
	uint8_t band, channel, bssid[6];
	bool requested, enabled, reported;
	struct neighbor neighbor;
	uint64_t slots;
	time_t last_info;
	unsigned requests, accepted, rejected, timeouts, transitions;
};

struct client {
	uint8_t addr[6], slot;
	struct radio *current, *pending;
	bool btm, capable[3], waiting, moved;
	time_t last_seen, last_status, since, requested, cooldown;
};

static struct radio radios[] = {
	{ .name = "ra0", .band = BAND_2G },
	{ .name = "rai0", .band = BAND_5G }
};
static struct client clients[2 * MAX_CLIENTS];
static int wext, dwell, cooldown;
static time_t now;

static void __attribute__((noreturn, format(printf, 1, 2))) fail(const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	vfprintf(stderr, fmt, args);
	va_end(args);
	fputc('\n', stderr);
	exit(EXIT_FAILURE);
}

static int number(const char *s, int low, int high)
{
	char *end;
	long n = strtol(s, &end, 10);
	if (s == end || *end || n < low || n > high)
		fail("Invalid parameter '%s', expected %d..%d", s, low, high);
	return n;
}

static int driver_send(const struct radio *r, struct bndstrg_msg *msg)
{
	struct iwreq request = {
		.u.data = {
			.pointer = msg,
			.length = sizeof(*msg),
			.flags = OID_SET | OID_BNDSTRG_MSG
		}
	};
	return iw_set_ext(wext, r->name, SIOCIWFIRSTPRIV + 1, &request);
}

static void send_message(struct radio *r, struct bndstrg_msg *msg)
{
	int rc = driver_send(r, msg);
	if (rc)
		fail("%s action %u failed (%d) %s", r->name, msg->action, rc,
		     rc < 0 ? strerror(errno) : "driver rejected message");
}

static void send_control(struct radio *r, enum action action)
{
	struct bndstrg_msg msg = { .action = action };
	strcpy(msg.data.ifname, r->name);
	send_message(r, &msg);
}

static int toggle(struct radio *r, bool on)
{
	struct bndstrg_msg msg = { .action = BNDSTRG_ONOFF };
	msg.data.toggle.band = r->band;
	msg.data.toggle.channel = r->channel;
	msg.data.toggle.enabled = on;
	msg.data.toggle.mode = POST_CONNECTION_STEERING;
	strcpy(msg.data.toggle.ifname, r->name);
	return driver_send(r, &msg);
}

static void stop(void)
{
	for (size_t i = 0; i < COUNT(radios); i++) {
		struct radio *r = &radios[i];
		if (r->requested && if_nametoindex(r->name) == (unsigned)r->index && toggle(r, false))
			fprintf(stderr, "%s failed to disable steering\n", r->name);
	}
	unlink(STATUS_FILE);
	unlink(STATUS_FILE ".new");
	iw_sockets_close(wext);
}

static bool ready(void)
{
	return radios[0].enabled && radios[1].enabled &&
	       radios[0].reported && radios[1].reported;
}

static void publish(void)
{
	struct json_object *root = json_object_new_object();
	json_object_object_add(root, "ready", json_object_new_boolean(ready()));
	json_object_object_add(root, "updated", json_object_new_int64(now));
	for (size_t i = 0; i < COUNT(radios); i++) {
		struct radio *r = &radios[i];
		struct json_object *obj = json_object_new_object();
		json_object_object_add(root, r->name, obj);
		json_object_object_add(obj, "channel", json_object_new_int(r->channel));
		json_object_object_add(obj, "clients", json_object_new_int(__builtin_popcountll(r->slots)));
		json_object_object_add(obj, "requests", json_object_new_int64(r->requests));
		json_object_object_add(obj, "accepted", json_object_new_int64(r->accepted));
		json_object_object_add(obj, "rejected", json_object_new_int64(r->rejected));
		json_object_object_add(obj, "timeouts", json_object_new_int64(r->timeouts));
		json_object_object_add(obj, "transitions", json_object_new_int64(r->transitions));
	}
	if (json_object_to_file(STATUS_FILE ".new", root) || rename(STATUS_FILE ".new", STATUS_FILE))
		fail("Cannot publish status %s", strerror(errno));
	json_object_put(root);
}

static struct client *find_client(const uint8_t *addr, bool create)
{
	struct client *oldest = NULL;
	for (size_t i = 0; i < COUNT(clients); i++) {
		struct client *c = &clients[i];
		if (!memcmp(c->addr, addr, 6))
			return c;
		if (!c->current && !c->pending && c->cooldown <= now &&
		    (!oldest || c->last_seen < oldest->last_seen))
			oldest = c;
	}
	if (!create || !oldest)
		return NULL;
	*oldest = (struct client){0};
	memcpy(oldest->addr, addr, 6);
	return oldest;
}

static void update_entry(struct client *c, enum action action)
{
	struct bndstrg_msg msg = { .action = action };
	msg.data.entry.index = c->slot;
	memcpy(msg.data.entry.addr, c->addr, 6);
	send_message(c->current, &msg);
}

static void disconnect_client(struct client *c)
{
	update_entry(c, CLI_DEL);
	c->current->slots &= ~(UINT64_C(1) << c->slot);
	c->current = NULL;
	c->since = 0;
	c->btm = false;
}

static void client_event(struct radio *r, const struct client_event *event)
{
	if (!r->requested || event->channel != r->channel || event->band != r->band ||
	    event->type > AUTH || (event->addr[0] & 1) || !memcmp(event->addr, (uint8_t[6]){0}, 6))
		return;
	struct client *c = find_client(event->addr, event->type != DISASSOC);
	if (!c)
		return;
	c->last_seen = now;
	c->capable[r->band] = true;
	if (event->type == DISASSOC && c->current == r) {
		fprintf(stderr, "%s disconnected " MAC "\n", r->name, ADDRESS(c->addr));
		disconnect_client(c);
	}
	if (event->type != ASSOC)
		return;

	if (c->current && c->current != r)
		disconnect_client(c);
	if (!c->current) {
		if (r->slots == UINT64_MAX)
			return;
		c->current = r;
		c->slot = __builtin_ctzll(~r->slots);
		r->slots |= UINT64_C(1) << c->slot;
		update_entry(c, CLI_ADD);
	}
	c->btm = event->assoc.btm && !event->assoc.wps;
	c->since = 0;
	c->last_status = now;
	fprintf(stderr, "%s associated " MAC " BTM=%d\n", r->name, ADDRESS(c->addr), c->btm);
	if (c->pending && c->pending != r && !c->moved && now - c->requested <= 20) {
		c->pending->transitions++;
		fprintf(stderr, "BTM transition " MAC " %s -> %s\n",
			ADDRESS(c->addr), c->pending->name, r->name);
		c->moved = true;
		if (!c->waiting)
			c->pending = NULL;
	}
}

static void request_transition(struct client *c, struct radio *target, int rssi)
{
	struct bndstrg_msg msg = { .action = BNDSTRG_WNM_BTM };
	struct btm_command *btm = &msg.data.btm;
	btm->command = BTM_REQUEST;
	btm->size = sizeof(*btm) - 2;
	btm->ifindex = c->current->index;
	memcpy(btm->addr, c->addr, 6);
	btm->length = 4;
	btm->mode = 1;
	btm->validity = 10;
	btm->candidate = target->neighbor;
	send_message(c->current, &msg);
	c->current->requests++;
	c->pending = c->current;
	c->waiting = true;
	c->moved = false;
	c->requested = now;
	c->since = 0;
	c->cooldown = now + cooldown;
	fprintf(stderr, "BTM request " MAC " %s RSSI=%d target=%s channel=%u\n",
		ADDRESS(c->addr), c->current->name, rssi, target->name, target->channel);
}

static void client_status(struct radio *r, const struct client_status *status)
{
	struct client *c = find_client(status->addr, false);
	if (!c || c->current != r || c->slot != status->index || status->result)
		return;
	struct radio *target = r->band == BAND_2G ? &radios[1] : &radios[0];
	int rssi = status->rssi;
	bool crossing = r->band == BAND_2G ? rssi >= r->threshold : rssi <= r->threshold;

	if (now - c->last_status > 4)
		c->since = 0;
	c->last_seen = c->last_status = now;
	if (!ready() || !c->btm || !c->capable[target->band] || !crossing ||
	    rssi >= 0 || rssi < -110 || c->pending || now < c->cooldown) {
		c->since = 0;
		return;
	}
	if (!c->since)
		c->since = now;
	if (now - c->since >= dwell)
		request_transition(c, target, rssi);
}

static void receive_btm(struct radio *r, const uint8_t *buf, size_t len)
{
	/* 两款驱动分别使用 8 位和 32 位的 wnm_event.event_len。 */
	size_t header = r->band == BAND_2G ? 2 : 5;
	if (len < header || buf[0] != BTM_RESPONSE)
		return;
	uint32_t size = 0;
	memcpy(&size, buf + 1, header - 1);
	if (size != len - header || size <= sizeof(struct btm_response))
		fail("%s invalid WNM response size", r->name);
	const struct btm_response *rsp = (const void *)(buf + header);
	if (rsp->ifindex != (unsigned)r->index || rsp->length != size - sizeof(*rsp))
		fail("%s invalid BTM response", r->name);
	struct client *c = find_client(rsp->addr, false);
	if (!c || c->pending != r || !c->waiting)
		return;
	/* MT7603E 在状态码前保留 DialogToken。仅有一个字节时，两侧均表示超时。 */
	size_t status = r->band == BAND_2G ? 1 : 0;
	if (rsp->length != 1 && rsp->length < status + 2)
		fail("%s truncated BTM response", r->name);
	c->waiting = false;
	if (rsp->length == 1) {
		r->timeouts++;
		fprintf(stderr, "%s BTM timeout " MAC "\n", r->name, ADDRESS(c->addr));
	} else if (rsp->payload[status]) {
		r->rejected++;
		c->pending = NULL;
		fprintf(stderr, "%s BTM rejected " MAC " status=%u\n",
			r->name, ADDRESS(c->addr), rsp->payload[status]);
	} else {
		r->accepted++;
		fprintf(stderr, "%s BTM accepted " MAC "\n", r->name, ADDRESS(c->addr));
	}
	if (c->moved)
		c->pending = NULL;
}

static void receive_message(struct radio *r, const void *data, size_t len)
{
	struct bndstrg_msg msg;
	if (len != sizeof(msg))
		fail("%s invalid BNDSTRG_MSG size %zu", r->name, len);
	memcpy(&msg, data, sizeof(msg));
	switch (msg.action) {
	case INF_STATUS_RSP:
		if (strncmp(msg.data.info.ifname, r->name, sizeof(msg.data.info.ifname)))
			return;
		if (!msg.data.info.ready || msg.data.info.band != r->band ||
		    msg.data.info.table_size != MAX_CLIENTS || !msg.data.info.channel ||
		    (r->band == BAND_2G) != (msg.data.info.channel <= 14))
			fail("%s invalid interface status", r->name);
		if (r->channel && r->channel != msg.data.info.channel)
			fail("%s changed channel", r->name);
		r->channel = msg.data.info.channel;
		r->last_info = now;
		if (!r->requested && radios[0].channel && radios[1].channel) {
			for (size_t i = 0; i < COUNT(radios); i++) {
				struct radio *radio = &radios[i];
				if (toggle(radio, true))
					fail("%s cannot enable steering", radio->name);
				radio->requested = true;
				send_control(radio, HEARTBEAT_MONITOR);
			}
		}
		break;
	case BNDSTRG_ONOFF:
		if (!r->requested || !msg.data.toggle.enabled || msg.data.toggle.band != r->band ||
		    msg.data.toggle.channel != r->channel ||
		    strncmp(msg.data.toggle.ifname, r->name, sizeof(msg.data.toggle.ifname)))
			fail("%s unexpected steering state", r->name);
		r->enabled = true;
		fprintf(stderr, "%s steering enabled on channel %u\n", r->name, r->channel);
		break;
	case BNDSTRG_NEIGHBOR_REPORT:
		memcpy(&r->neighbor, msg.data.neighbor.report, sizeof(r->neighbor));
		if (msg.data.neighbor.band != r->band || msg.data.neighbor.channel != r->channel ||
		    r->neighbor.channel != r->channel || !r->neighbor.op_class ||
		    memcmp(r->neighbor.bssid, r->bssid, 6))
			fail("%s neighbor report does not match the main BSS", r->name);
		r->reported = true;
		break;
	case CLI_EVENT:
		client_event(r, &msg.data.event);
		break;
	case CLI_STATUS_RSP:
		client_status(r, &msg.data.status);
		break;
	case REJECT_EVENT:
		if (msg.data.owner != (uint32_t)getpid())
			fail("%s owned by PID %u", r->name, msg.data.owner);
		break;
	default:
		break;
	}
}

static int wireless_event(const struct nlattr *attr, void *data)
{
	if (mnl_attr_get_type(attr) != IFLA_WIRELESS)
		return MNL_CB_OK;
	struct radio *r = data;
	struct stream_descr stream;
	struct iw_event event;
	int rc;

	iw_init_event_stream(&stream, mnl_attr_get_payload(attr), mnl_attr_get_payload_len(attr));
	while ((rc = iw_extract_event_stream(&stream, &event, WIRELESS_EXT)) > 0) {
		if (rc != 1 || event.cmd != IWEVCUSTOM || !event.u.data.pointer)
			continue;
		if (event.u.data.flags == OID_BNDSTRG_MSG)
			receive_message(r, event.u.data.pointer, event.u.data.length);
		else if (event.u.data.flags == OID_WNM_EVENT)
			receive_btm(r, event.u.data.pointer, event.u.data.length);
	}
	if (rc < 0)
		fail("%s invalid WEXT event", r->name);
	return MNL_CB_OK;
}

static int link_event(const struct nlmsghdr *nlh, void *data)
{
	(void)data;
	if (nlh->nlmsg_type != RTM_NEWLINK && nlh->nlmsg_type != RTM_DELLINK)
		return MNL_CB_OK;
	const struct ifinfomsg *link = mnl_nlmsg_get_payload(nlh);
	if (mnl_nlmsg_get_payload_len(nlh) < sizeof(*link))
		fail("Invalid route event");
	for (size_t i = 0; i < COUNT(radios); i++) {
		struct radio *r = &radios[i];
		if (link->ifi_index != r->index)
			continue;
		if (nlh->nlmsg_type == RTM_DELLINK || !(link->ifi_flags & IFF_UP))
			fail("%s unavailable", r->name);
		return mnl_attr_parse(nlh, sizeof(*link), wireless_event, r);
	}
	return MNL_CB_OK;
}

static void read_events(int fd)
{
	struct sockaddr_nl peer;
	socklen_t size = sizeof(peer);
	char buffer[32768];
	ssize_t n = recvfrom(fd, buffer, sizeof(buffer), MSG_TRUNC, (void *)&peer, &size);
	if (n < 0)
		fail("Receive route event %s", strerror(errno));
	if (size != sizeof(peer) || peer.nl_pid)
		return;
	if ((size_t)n > sizeof(buffer) || mnl_cb_run(buffer, n, 0, 0, link_event, NULL) < 0)
		fail("Invalid route message");
}

static void tick(time_t started)
{
	if (!ready() && now - started >= 5)
		fail("Missing status, neighbor report or enable confirmation");
	for (size_t i = 0; i < COUNT(radios); i++) {
		struct radio *r = &radios[i];
		if (!r->enabled)
			continue;
		if (now - r->last_info >= 15)
			fail("%s lost status response", r->name);
		send_control(r, HEARTBEAT_MONITOR);
		if (now - r->last_info >= 10)
			send_control(r, INF_STATUS_QUERY);
		if (r->slots)
			send_control(r, CLI_STATUS_REQ);
	}
	for (size_t i = 0; i < COUNT(clients); i++) {
		struct client *c = &clients[i];
		if (c->current && now - c->last_status > 15)
			disconnect_client(c);
		if (c->pending && now - c->requested > 20) {
			if (c->waiting)
				c->pending->timeouts++;
			if (!c->moved)
				fprintf(stderr, "%s no transition observed " MAC "\n",
					c->pending->name, ADDRESS(c->addr));
			c->pending = NULL;
			c->waiting = false;
		}
	}
	publish();
}

static time_t uptime(void)
{
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts))
		fail("Cannot read monotonic clock %s", strerror(errno));
	return ts.tv_sec;
}

int main(int argc, char **argv)
{
	if (argc == 2 && !strcmp(argv[1], "--version")) {
		printf("BNDSTRG_DRIVER_VER=3.1.3 OID=%#x size=%zu data=%zu BTM=%zu\n",
		       OID_BNDSTRG_MSG, sizeof(struct bndstrg_msg),
		       offsetof(struct bndstrg_msg, data), sizeof(struct btm_command));
		return 0;
	}
	if (argc != 5)
		fail("Usage rm2100-bndstrg NEAR_DBM FAR_DBM DWELL_SECONDS COOLDOWN_SECONDS");
	radios[0].threshold = number(argv[1], -100, -20);
	radios[1].threshold = number(argv[2], -105, -25);
	if (radios[0].threshold <= radios[1].threshold)
		fail("Near RSSI must be greater than far RSSI");
	dwell = number(argv[3], 2, 300);
	cooldown = number(argv[4], 20, 3600);

	sigset_t signals;
	sigemptyset(&signals);
	sigaddset(&signals, SIGTERM);
	sigaddset(&signals, SIGINT);
	if (sigprocmask(SIG_BLOCK, &signals, NULL))
		fail("Cannot set signal mask %s", strerror(errno));
	int signal_fd = signalfd(-1, &signals, SFD_CLOEXEC);
	if (signal_fd < 0)
		fail("Cannot create signal descriptor %s", strerror(errno));
	wext = iw_sockets_open();
	if (wext < 0)
		fail("Cannot open WEXT socket %s", strerror(errno));
	struct mnl_socket *nl = mnl_socket_open(NETLINK_ROUTE);
	if (!nl || mnl_socket_bind(nl, RTMGRP_LINK, MNL_SOCKET_AUTOPID))
		fail("Cannot subscribe to link events %s", strerror(errno));

	for (size_t i = 0; i < COUNT(radios); i++) {
		struct radio *r = &radios[i];
		struct ifreq req = {0};
		strcpy(req.ifr_name, r->name);
		r->index = if_nametoindex(r->name);
		if (!r->index || ioctl(wext, SIOCGIFFLAGS, &req) || !(req.ifr_flags & IFF_UP))
			fail("%s missing or down", r->name);
		if (ioctl(wext, SIOCGIFHWADDR, &req))
			fail("%s cannot read BSSID %s", r->name, strerror(errno));
		memcpy(r->bssid, req.ifr_hwaddr.sa_data, 6);
	}
	int lock = open("/var/run/rm2100/bndstrg.lock", O_CREAT | O_RDWR | O_CLOEXEC, 0600);
	if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB))
		fail("Cannot lock service %s", strerror(errno));
	if (atexit(stop))
		fail("Cannot register shutdown handler");
	time_t started = now = uptime();
	publish();
	for (size_t i = 0; i < COUNT(radios); i++)
		send_control(&radios[i], INF_STATUS_QUERY);

	struct pollfd fds[] = {
		{ .fd = signal_fd, .events = POLLIN },
		{ .fd = mnl_socket_get_fd(nl), .events = POLLIN }
	};
	time_t next = now + 1;
	for (;;) {
		if (poll(fds, COUNT(fds), 1000) < 0)
			fail("Poll failed %s", strerror(errno));
		if (fds[0].revents & POLLIN)
			break;
		if ((fds[0].revents | fds[1].revents) & (POLLERR | POLLHUP | POLLNVAL))
			fail("Event socket unavailable");
		now = uptime();
		if (fds[1].revents & POLLIN)
			read_events(fds[1].fd);
		if (now >= next) {
			tick(started);
			next = now + 1;
		}
	}
	mnl_socket_close(nl);
	close(signal_fd);
	return 0;
}
