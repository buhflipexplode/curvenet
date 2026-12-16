/* SPDX-License-Identifier: 0BSD */
/*
 * Copyright (C) 2026 by buhflipexplode <buhflipexplode@proton.me>
 *
 * bt_mgmt: clean-room 0BSD Linux AF_BLUETOOTH HCI Management & L2CAP/HIDP backend.
 */

#define _POSIX_C_SOURCE 200809L

#include "bt_mgmt.h"
#include "rfkill.h"

#include <ctype.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

/* Clean 0BSD wire structures matching Linux kernel net/bluetooth UAPI */
struct cn_sockaddr_hci {
	sa_family_t hci_family;
	uint16_t hci_dev;
	uint16_t hci_channel;
};

struct cn_sockaddr_l2 {
	sa_family_t l2_family;
	uint16_t l2_psm;
	uint8_t l2_bdaddr[6];
	uint16_t l2_cid;
	uint8_t l2_bdaddr_type;
};

struct cn_hidp_connadd_req {
	int ctrl_sock;
	int intr_sock;
	uint16_t parser;
	uint16_t rd_size;
	uint8_t *rd_data;
	uint8_t country;
	uint8_t subclass;
	uint16_t vendor;
	uint16_t product;
	uint16_t version;
	char name[128];
	uint32_t idle_to;
	uint32_t flags;
};

#define CN_HIDPCONNADD _IOW('H', 200, int)
#define CN_L2CAP_PSM_HID_CTRL 0x0011U
#define CN_L2CAP_PSM_HID_INTR 0x0013U

struct cn_bt_mgmt {
	int fd;
	int is_unix_mock;
};

static uint16_t get_le16(const uint8_t *p)
{
	return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t get_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void put_le16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v & 0xffU);
	p[1] = (uint8_t)((v >> 8) & 0xffU);
}

int cn_bt_parse_mac(const char *mac, uint8_t bdaddr[6])
{
	unsigned int b[6];
	int i;
	if (!mac)
		return -EINVAL;
	if (sscanf(mac, "%2x:%2x:%2x:%2x:%2x:%2x",
		   &b[5], &b[4], &b[3], &b[2], &b[1], &b[0]) != 6)
		return -EINVAL;
	for (i = 0; i < 6; i++)
		bdaddr[i] = (uint8_t)b[i];
	return 0;
}

void cn_bt_format_mac(const uint8_t bdaddr[6], char out[18])
{
	snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X",
		 bdaddr[5], bdaddr[4], bdaddr[3],
		 bdaddr[2], bdaddr[1], bdaddr[0]);
}

void cn_bt_classify_cod(uint32_t cod, uint8_t addr_type, char *out, size_t cap)
{
	uint32_t major = (cod >> 8) & 0x1fU;
	if (major == 4U) {
		snprintf(out, cap, "Audio");
	} else if (major == 5U) {
		snprintf(out, cap, "Input");
	} else if (major == 2U) {
		snprintf(out, cap, "Phone");
	} else if (addr_type != CN_BDADDR_BREDR) {
		snprintf(out, cap, "BLE");
	} else {
		snprintf(out, cap, "Dev");
	}
}

static void parse_eir(const uint8_t *eir, size_t len, char *name, size_t name_cap,
		      uint32_t *cod_out)
{
	size_t pos = 0;
	while (pos + 2 <= len) {
		uint8_t flen = eir[pos];
		uint8_t ftype;
		size_t dlen;
		if (flen == 0 || pos + 1U + flen > len)
			break;
		ftype = eir[pos + 1U];
		dlen = (size_t)flen - 1U;
		if ((ftype == 0x08U || ftype == 0x09U) && dlen > 0) {
			/* Shortened (0x08) or Complete (0x09) Local Name */
			size_t cp = dlen < name_cap - 1U ? dlen : name_cap - 1U;
			if (ftype == 0x09U || !name[0]) {
				memcpy(name, &eir[pos + 2U], cp);
				name[cp] = '\0';
			}
		} else if (ftype == 0x0DU && dlen >= 3U && cod_out) {
			/* Class of Device */
			*cod_out = (uint32_t)eir[pos + 2U] |
				   ((uint32_t)eir[pos + 3U] << 8) |
				   ((uint32_t)eir[pos + 4U] << 16);
		} else if (ftype == 0x19U && dlen >= 2U && cod_out && *cod_out == 0) {
			/* LE Appearance */
			uint16_t app = get_le16(&eir[pos + 2U]);
			uint16_t cat = app >> 6;
			if (cat == 15U) /* HID */
				*cod_out = (5U << 8);
			else if (cat == 33U || cat == 34U) /* Audio */
				*cod_out = (4U << 8);
			else if (cat == 1U) /* Phone */
				*cod_out = (2U << 8);
		}
		pos += 1U + flen;
	}
}

cn_bt_mgmt_t *cn_bt_mgmt_open(void)
{
	const char *mock = getenv("CURVEBT_MGMT_SOCK");
	cn_bt_mgmt_t *m = calloc(1, sizeof(*m));
	int fd;

	if (!m)
		return NULL;
	m->fd = -1;

	if (mock && *mock) {
		struct sockaddr_un sa;
		fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
		if (fd < 0) {
			free(m);
			return NULL;
		}
		memset(&sa, 0, sizeof(sa));
		sa.sun_family = AF_UNIX;
		snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", mock);
		if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
			close(fd);
			free(m);
			return NULL;
		}
		m->fd = fd;
		m->is_unix_mock = 1;
		return m;
	}

	fd = socket(AF_BLUETOOTH, SOCK_RAW | SOCK_CLOEXEC, CN_BTPROTO_HCI);
	if (fd < 0) {
		free(m);
		return NULL;
	}
	{
		struct cn_sockaddr_hci sa;
		memset(&sa, 0, sizeof(sa));
		sa.hci_family = AF_BLUETOOTH;
		sa.hci_dev = CN_HCI_DEV_NONE;
		sa.hci_channel = CN_HCI_CHANNEL_CONTROL;
		if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
			close(fd);
			free(m);
			return NULL;
		}
	}
	m->fd = fd;
	return m;
}

void cn_bt_mgmt_close(cn_bt_mgmt_t *m)
{
	if (!m)
		return;
	if (m->fd >= 0)
		close(m->fd);
	free(m);
}

static int mgmt_send(cn_bt_mgmt_t *m, uint16_t opcode, uint16_t index,
		     const void *param, uint16_t param_len)
{
	uint8_t buf[512];
	ssize_t n;

	if (!m || m->fd < 0 || (size_t)param_len + 6U > sizeof(buf))
		return -EINVAL;
	put_le16(&buf[0], opcode);
	put_le16(&buf[2], index);
	put_le16(&buf[4], param_len);
	if (param_len > 0 && param)
		memcpy(&buf[6], param, param_len);

	do {
		n = write(m->fd, buf, (size_t)param_len + 6U);
	} while (n < 0 && errno == EINTR);
	if (n < 0)
		return -errno;
	return 0;
}

static ssize_t mgmt_recv_packet(cn_bt_mgmt_t *m, uint8_t *buf, size_t cap,
				int timeout_ms)
{
	struct pollfd pfd;
	int pr;
	ssize_t n;

	pfd.fd = m->fd;
	pfd.events = POLLIN;
	pfd.revents = 0;

	do {
		pr = poll(&pfd, 1, timeout_ms);
	} while (pr < 0 && errno == EINTR);
	if (pr == 0)
		return -ETIMEDOUT;
	if (pr < 0)
		return -errno;

	do {
		n = read(m->fd, buf, cap);
	} while (n < 0 && errno == EINTR);
	if (n < 0)
		return -errno;
	return n;
}

static void upsert_device(cn_bt_device_t *devs, size_t max_devs,
			  size_t *dev_count, const cn_bt_device_t *cand)
{
	size_t i;
	for (i = 0; i < *dev_count; i++) {
		if (strcmp(devs[i].addr, cand->addr) == 0) {
			if (cand->name[0])
				snprintf(devs[i].name, sizeof(devs[i].name), "%s", cand->name);
			if (cand->has_rssi) {
				devs[i].rssi = cand->rssi;
				devs[i].has_rssi = 1;
			}
			if (cand->type_tag[0] &&
			    (strcmp(devs[i].type_tag, "Dev") == 0 ||
			     strcmp(devs[i].type_tag, "BLE") == 0))
				snprintf(devs[i].type_tag, sizeof(devs[i].type_tag),
					 "%s", cand->type_tag);
			return;
		}
	}
	if (*dev_count < max_devs) {
		devs[*dev_count] = *cand;
		(*dev_count)++;
	}
}

static void handle_mgmt_event(cn_bt_mgmt_t *m, uint16_t ev, uint16_t index,
			      const uint8_t *data, uint16_t dlen,
			      cn_bt_device_t *devs, size_t max_devs,
			      size_t *dev_count,
			      cn_bt_prompt_cb_t prompt_cb, void *userdata)
{
	if (ev == CN_MGMT_EV_DEVICE_FOUND && dlen >= 14U && devs && dev_count) {
		cn_bt_device_t d;
		uint16_t eir_len;
		uint32_t cod = 0;
		memset(&d, 0, sizeof(d));
		cn_bt_format_mac(&data[0], d.addr);
		d.addr_type = data[6];
		d.rssi = (int8_t)data[7];
		d.has_rssi = 1;
		eir_len = get_le16(&data[12]);
		if ((size_t)14U + eir_len <= dlen)
			parse_eir(&data[14], eir_len, d.name, sizeof(d.name), &cod);
		if (!d.name[0])
			snprintf(d.name, sizeof(d.name), "%s", d.addr);
		cn_bt_classify_cod(cod, d.addr_type, d.type_tag, sizeof(d.type_tag));
		upsert_device(devs, max_devs, dev_count, &d);
	} else if (ev == CN_MGMT_EV_USER_CONFIRM_REQUEST && dlen >= 12U) {
		cn_bt_prompt_t pr;
		char ans[32];
		int accept = 1;
		memset(&pr, 0, sizeof(pr));
		pr.kind = CN_BT_PROMPT_CONFIRM_PASSKEY;
		cn_bt_format_mac(&data[0], pr.addr);
		pr.addr_type = data[6];
		pr.passkey = get_le32(&data[8]);
		ans[0] = '\0';
		if (prompt_cb)
			accept = prompt_cb(&pr, ans, sizeof(ans), userdata);
		mgmt_send(m,
			  accept ? CN_MGMT_OP_USER_CONFIRM_REPLY :
				   CN_MGMT_OP_USER_CONFIRM_NEG_REPLY,
			  index, &data[0], 7U);
	} else if (ev == CN_MGMT_EV_PIN_CODE_REQUEST && dlen >= 8U) {
		cn_bt_prompt_t pr;
		char pin[32];
		int ok = 0;
		memset(&pr, 0, sizeof(pr));
		pr.kind = CN_BT_PROMPT_PIN_CODE;
		cn_bt_format_mac(&data[0], pr.addr);
		pr.addr_type = data[6];
		pr.secure_pin = data[7];
		pin[0] = '\0';
		if (prompt_cb)
			ok = prompt_cb(&pr, pin, sizeof(pin), userdata);
		if (ok && pin[0]) {
			uint8_t rp[24];
			size_t plen = strlen(pin);
			if (plen > 16U) plen = 16U;
			memset(rp, 0, sizeof(rp));
			memcpy(&rp[0], &data[0], 7U);
			rp[7] = (uint8_t)plen;
			memcpy(&rp[8], pin, plen);
			mgmt_send(m, CN_MGMT_OP_PIN_CODE_REPLY, index, rp, sizeof(rp));
		} else {
			mgmt_send(m, CN_MGMT_OP_PIN_CODE_NEG_REPLY, index, &data[0], 7U);
		}
	} else if (ev == CN_MGMT_EV_PASSKEY_NOTIFY && dlen >= 12U && prompt_cb) {
		cn_bt_prompt_t pr;
		char dummy[16];
		memset(&pr, 0, sizeof(pr));
		pr.kind = CN_BT_PROMPT_PASSKEY_NOTIFY;
		cn_bt_format_mac(&data[0], pr.addr);
		pr.addr_type = data[6];
		pr.passkey = get_le32(&data[7]);
		dummy[0] = '\0';
		(void)prompt_cb(&pr, dummy, sizeof(dummy), userdata);
	}
}

static int mgmt_call(cn_bt_mgmt_t *m, uint16_t opcode, uint16_t index,
		     const void *param, uint16_t param_len,
		     uint8_t *resp_out, size_t resp_cap, size_t *resp_len_out,
		     int timeout_ms, cn_bt_prompt_cb_t prompt_cb, void *userdata)
{
	uint8_t buf[1024];
	int tries = 0;
	int r = mgmt_send(m, opcode, index, param, param_len);
	if (r < 0)
		return r;

	while (tries++ < 64) {
		ssize_t n = mgmt_recv_packet(m, buf, sizeof(buf), timeout_ms);
		uint16_t ev, ev_idx, ev_len;
		if (n < 0)
			return (int)n;
		if (n < 6)
			continue;
		ev = get_le16(&buf[0]);
		ev_idx = get_le16(&buf[2]);
		ev_len = get_le16(&buf[4]);
		if ((size_t)ev_len + 6U > (size_t)n)
			continue;

		if (ev == CN_MGMT_EV_CMD_COMPLETE && ev_len >= 3U) {
			uint16_t rop = get_le16(&buf[6]);
			uint8_t status = buf[8];
			if (rop == opcode) {
				size_t plen = (size_t)ev_len - 3U;
				if (resp_out && resp_cap > 0) {
					size_t cp = plen < resp_cap ? plen : resp_cap;
					if (cp > 0)
						memcpy(resp_out, &buf[9], cp);
				}
				if (resp_len_out)
					*resp_len_out = plen;
				return status == 0 ? 0 : -(int)status;
			}
		} else if (ev == CN_MGMT_EV_CMD_STATUS && ev_len >= 3U) {
			uint16_t rop = get_le16(&buf[6]);
			uint8_t status = buf[8];
			if (rop == opcode)
				return status == 0 ? 0 : -(int)status;
		} else {
			handle_mgmt_event(m, ev, ev_idx, &buf[6], ev_len,
					  NULL, 0, NULL, prompt_cb, userdata);
		}
	}
	return -ETIMEDOUT;
}

int cn_bt_mgmt_read_info(cn_bt_mgmt_t *m, uint16_t index, cn_bt_adapter_t *out)
{
	uint8_t resp[512];
	size_t rlen = 0;
	int r;

	memset(out, 0, sizeof(*out));
	out->index = index;
	snprintf(out->hci_name, sizeof(out->hci_name), "hci%u", index);

	r = mgmt_call(m, CN_MGMT_OP_READ_INFO, index, NULL, 0,
		      resp, sizeof(resp), &rlen, 2000, NULL, NULL);
	if (r < 0)
		return r;
	if (rlen < 24U)
		return -EPROTO;

	cn_bt_format_mac(&resp[0], out->addr);
	out->supported_settings = get_le32(&resp[12]);
	out->current_settings = get_le32(&resp[16]);
	out->powered = (out->current_settings & CN_MGMT_SETTING_POWERED) != 0;
	out->pairable = (out->current_settings & CN_MGMT_SETTING_BONDABLE) != 0;
	out->discoverable = (out->current_settings & CN_MGMT_SETTING_DISCOVERABLE) != 0;

	if (rlen >= 280U) {
		memcpy(out->name, &resp[23], 249U);
		out->name[249] = '\0';
	} else if (rlen > 23U) {
		size_t nl = rlen - 23U;
		if (nl >= sizeof(out->name))
			nl = sizeof(out->name) - 1U;
		memcpy(out->name, &resp[23], nl);
		out->name[nl] = '\0';
	}
	if (!out->name[0])
		snprintf(out->name, sizeof(out->name), "hci%u", index);
	return 0;
}

int cn_bt_mgmt_list_adapters(cn_bt_mgmt_t *m, cn_bt_adapter_t *out, size_t max,
			     size_t *count_out)
{
	uint8_t resp[256];
	size_t rlen = 0, i, n = 0;
	uint16_t num;
	int r;

	if (count_out)
		*count_out = 0;
	r = mgmt_call(m, CN_MGMT_OP_READ_INDEX_LIST, CN_HCI_DEV_NONE, NULL, 0,
		      resp, sizeof(resp), &rlen, 2000, NULL, NULL);
	if (r < 0)
		return r;
	if (rlen < 2U)
		return 0;

	num = get_le16(&resp[0]);
	for (i = 0; i < num && n < max; i++) {
		uint16_t idx;
		if (2U + (i + 1U) * 2U > rlen)
			break;
		idx = get_le16(&resp[2U + i * 2U]);
		if (cn_bt_mgmt_read_info(m, idx, &out[n]) == 0)
			n++;
	}
	if (count_out)
		*count_out = n;
	return 0;
}

static int mgmt_set_bool(cn_bt_mgmt_t *m, uint16_t opcode, uint16_t index, int on)
{
	uint8_t val = on ? 1U : 0U;
	return mgmt_call(m, opcode, index, &val, 1U, NULL, 0, NULL, 2000, NULL, NULL);
}

int cn_bt_mgmt_set_powered(cn_bt_mgmt_t *m, uint16_t index, int on)
{
	int r;
	if (on) {
		(void)cn_rfkill_set(CN_RFKILL_BLUETOOTH, 0);
		(void)mgmt_set_bool(m, CN_MGMT_OP_SET_SSP, index, 1);
		(void)mgmt_set_bool(m, CN_MGMT_OP_SET_LE, index, 1);
		(void)mgmt_set_bool(m, CN_MGMT_OP_SET_CONNECTABLE, index, 1);
		(void)mgmt_set_bool(m, CN_MGMT_OP_SET_BONDABLE, index, 1);
	}
	r = mgmt_set_bool(m, CN_MGMT_OP_SET_POWERED, index, on);
	return r;
}

int cn_bt_mgmt_set_pairable(cn_bt_mgmt_t *m, uint16_t index, int on)
{
	return mgmt_set_bool(m, CN_MGMT_OP_SET_BONDABLE, index, on);
}

int cn_bt_mgmt_set_discoverable(cn_bt_mgmt_t *m, uint16_t index, int on)
{
	uint8_t p[3];
	p[0] = on ? 1U : 0U;
	put_le16(&p[1], 0U); /* no timeout */
	return mgmt_call(m, CN_MGMT_OP_SET_DISCOVERABLE, index, p, sizeof(p),
			 NULL, 0, NULL, 2000, NULL, NULL);
}

int cn_bt_mgmt_start_discovery(cn_bt_mgmt_t *m, uint16_t index)
{
	uint8_t type = 0x07U; /* BR/EDR + LE Public + LE Random */
	return mgmt_call(m, CN_MGMT_OP_START_DISCOVERY, index, &type, 1U,
			 NULL, 0, NULL, 2000, NULL, NULL);
}

int cn_bt_mgmt_stop_discovery(cn_bt_mgmt_t *m, uint16_t index)
{
	uint8_t type = 0x07U;
	return mgmt_call(m, CN_MGMT_OP_STOP_DISCOVERY, index, &type, 1U,
			 NULL, 0, NULL, 2000, NULL, NULL);
}

int cn_bt_mgmt_poll_events(cn_bt_mgmt_t *m, int timeout_ms,
			   cn_bt_device_t *devs, size_t max_devs, size_t *dev_count,
			   cn_bt_prompt_cb_t prompt_cb, void *userdata)
{
	uint8_t buf[1024];
	ssize_t n = mgmt_recv_packet(m, buf, sizeof(buf), timeout_ms);
	uint16_t ev, ev_idx, ev_len;

	if (n == -ETIMEDOUT)
		return 0;
	if (n < 0)
		return (int)n;
	if (n < 6)
		return 0;

	ev = get_le16(&buf[0]);
	ev_idx = get_le16(&buf[2]);
	ev_len = get_le16(&buf[4]);
	if ((size_t)ev_len + 6U > (size_t)n)
		return 0;

	handle_mgmt_event(m, ev, ev_idx, &buf[6], ev_len,
			  devs, max_devs, dev_count, prompt_cb, userdata);
	return 1;
}

int cn_bt_mgmt_pair(cn_bt_mgmt_t *m, uint16_t index, const char *mac,
		    uint8_t addr_type, cn_bt_prompt_cb_t prompt_cb, void *userdata,
		    char *errbuf, size_t errcap)
{
	uint8_t p[8];
	int r;

	if (cn_bt_parse_mac(mac, &p[0]) < 0) {
		snprintf(errbuf, errcap, "Invalid Bluetooth MAC address: %s", mac);
		return -EINVAL;
	}
	p[6] = addr_type;
	p[7] = 0x01U; /* DisplayYesNo IO capability */

	r = mgmt_call(m, CN_MGMT_OP_PAIR_DEVICE, index, p, sizeof(p),
		      NULL, 0, NULL, 15000, prompt_cb, userdata);
	if (r < 0) {
		snprintf(errbuf, errcap, "MGMT pair failed (code %d)", -r);
		return r;
	}
	return 0;
}

int cn_bt_mgmt_unpair(cn_bt_mgmt_t *m, uint16_t index, const char *mac,
		      uint8_t addr_type)
{
	uint8_t p[8];
	if (cn_bt_parse_mac(mac, &p[0]) < 0)
		return -EINVAL;
	p[6] = addr_type;
	p[7] = 1U; /* disconnect */
	return mgmt_call(m, CN_MGMT_OP_UNPAIR_DEVICE, index, p, sizeof(p),
			 NULL, 0, NULL, 3000, NULL, NULL);
}

int cn_bt_mgmt_hidp_connect(const char *mac, char *errbuf, size_t errcap)
{
	uint8_t bdaddr[6];
	int ctrl_fd, intr_fd, hidp_fd;
	struct cn_sockaddr_l2 sa;
	struct cn_hidp_connadd_req req;

	if (cn_bt_parse_mac(mac, bdaddr) < 0) {
		snprintf(errbuf, errcap, "Invalid MAC address");
		return -EINVAL;
	}

	ctrl_fd = socket(AF_BLUETOOTH, SOCK_SEQPACKET | SOCK_CLOEXEC, CN_BTPROTO_L2CAP);
	if (ctrl_fd < 0) {
		snprintf(errbuf, errcap, "L2CAP socket failed: %s", strerror(errno));
		return -errno;
	}

	memset(&sa, 0, sizeof(sa));
	sa.l2_family = AF_BLUETOOTH;
	sa.l2_psm = CN_L2CAP_PSM_HID_CTRL;
	memcpy(sa.l2_bdaddr, bdaddr, 6);
	if (connect(ctrl_fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		int e = errno;
		close(ctrl_fd);
		snprintf(errbuf, errcap, "HID control L2CAP connect failed: %s", strerror(e));
		return -e;
	}

	intr_fd = socket(AF_BLUETOOTH, SOCK_SEQPACKET | SOCK_CLOEXEC, CN_BTPROTO_L2CAP);
	if (intr_fd < 0) {
		int e = errno;
		close(ctrl_fd);
		snprintf(errbuf, errcap, "L2CAP intr socket failed: %s", strerror(e));
		return -e;
	}
	sa.l2_psm = CN_L2CAP_PSM_HID_INTR;
	if (connect(intr_fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		int e = errno;
		close(intr_fd);
		close(ctrl_fd);
		snprintf(errbuf, errcap, "HID interrupt L2CAP connect failed: %s", strerror(e));
		return -e;
	}

	hidp_fd = socket(AF_BLUETOOTH, SOCK_RAW | SOCK_CLOEXEC, CN_BTPROTO_HIDP);
	if (hidp_fd < 0) {
		int e = errno;
		close(intr_fd);
		close(ctrl_fd);
		snprintf(errbuf, errcap, "HIDP socket failed: %s", strerror(e));
		return -e;
	}

	memset(&req, 0, sizeof(req));
	req.ctrl_sock = ctrl_fd;
	req.intr_sock = intr_fd;
	snprintf(req.name, sizeof(req.name), "HID-%s", mac);

	if (ioctl(hidp_fd, CN_HIDPCONNADD, &req) < 0) {
		int e = errno;
		close(hidp_fd);
		close(intr_fd);
		close(ctrl_fd);
		snprintf(errbuf, errcap, "HIDPCONNADD ioctl failed: %s", strerror(e));
		return -e;
	}

	close(hidp_fd);
	close(intr_fd);
	close(ctrl_fd);
	return 0;
}
