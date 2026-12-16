/* SPDX-License-Identifier: 0BSD */
/*
 * Copyright (C) 2026 by buhflipexplode <buhflipexplode@proton.me>
 *
 * wpa_ctrl: clean-room 0BSD UNIX datagram control client for wpa_supplicant.
 */

#define _POSIX_C_SOURCE 200809L

#include "wpa_ctrl.h"

#include <ctype.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

struct cn_wpa_ctrl {
	int fd;
	char local_path[108];
};

static unsigned int g_ctrl_seq = 0;

cn_wpa_ctrl_t *cn_wpa_open(const char *iface)
{
	const char *cdir = getenv("CURVENET_WPA_CTRL_DIR");
	cn_wpa_ctrl_t *ctrl;
	struct sockaddr_un local, dest;
	int fd;

	if (!iface || !*iface)
		return NULL;
	if (!cdir || !*cdir)
		cdir = "/run/wpa_supplicant";

	ctrl = calloc(1, sizeof(*ctrl));
	if (!ctrl)
		return NULL;

	fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd < 0) {
		free(ctrl);
		return NULL;
	}

	memset(&local, 0, sizeof(local));
	local.sun_family = AF_UNIX;
	snprintf(ctrl->local_path, sizeof(ctrl->local_path),
		 "/tmp/curvenet-ctrl-%ld-%u.sock",
		 (long)getpid(), ++g_ctrl_seq);
	snprintf(local.sun_path, sizeof(local.sun_path), "%s", ctrl->local_path);
	unlink(ctrl->local_path);

	if (bind(fd, (struct sockaddr *)&local, sizeof(local)) < 0) {
		close(fd);
		free(ctrl);
		return NULL;
	}
	chmod(ctrl->local_path, 0600);

	memset(&dest, 0, sizeof(dest));
	dest.sun_family = AF_UNIX;
	if (iface[0] == '/')
		snprintf(dest.sun_path, sizeof(dest.sun_path), "%s", iface);
	else
		snprintf(dest.sun_path, sizeof(dest.sun_path), "%s/%s", cdir, iface);

	if (connect(fd, (struct sockaddr *)&dest, sizeof(dest)) < 0) {
		close(fd);
		unlink(ctrl->local_path);
		free(ctrl);
		return NULL;
	}

	ctrl->fd = fd;
	return ctrl;
}

void cn_wpa_close(cn_wpa_ctrl_t *ctrl)
{
	if (!ctrl)
		return;
	if (ctrl->fd >= 0)
		close(ctrl->fd);
	if (ctrl->local_path[0])
		unlink(ctrl->local_path);
	free(ctrl);
}

int cn_wpa_request(cn_wpa_ctrl_t *ctrl, const char *cmd, char *reply,
		   size_t reply_cap, int timeout_ms)
{
	struct pollfd pfd;
	ssize_t n;
	size_t cmdlen;

	if (!ctrl || ctrl->fd < 0 || !cmd || !reply || reply_cap == 0)
		return -EINVAL;

	cmdlen = strlen(cmd);
	do {
		n = send(ctrl->fd, cmd, cmdlen, 0);
	} while (n < 0 && errno == EINTR);
	if (n < 0)
		return -errno;

	for (;;) {
		int pr;
		pfd.fd = ctrl->fd;
		pfd.events = POLLIN;
		pfd.revents = 0;

		do {
			pr = poll(&pfd, 1, timeout_ms > 0 ? timeout_ms : 2000);
		} while (pr < 0 && errno == EINTR);
		if (pr == 0)
			return -ETIMEDOUT;
		if (pr < 0)
			return -errno;

		do {
			n = recv(ctrl->fd, reply, reply_cap - 1U, 0);
		} while (n < 0 && errno == EINTR);
		if (n < 0)
			return -errno;
		reply[n] = '\0';

		/* Skip unsolicited event lines starting with '<' */
		if (n > 0 && reply[0] == '<')
			continue;
		return (int)n;
	}
}

int cn_wpa_signal_bars(int dbm)
{
	if (dbm >= -55) return 4;
	if (dbm >= -67) return 3;
	if (dbm >= -78) return 2;
	if (dbm >= -88) return 1;
	return 0;
}

void cn_wpa_classify_security(const char *flags, char *out, size_t cap)
{
	int has_sae = 0, has_wpa2 = 0, has_wpa = 0, has_eap = 0, has_wep = 0, has_owe = 0;
	if (!flags) {
		snprintf(out, cap, "Open");
		return;
	}
	if (strstr(flags, "SAE")) has_sae = 1;
	if (strstr(flags, "WPA2")) has_wpa2 = 1;
	if (strstr(flags, "WPA-")) has_wpa = 1;
	if (strstr(flags, "EAP")) has_eap = 1;
	if (strstr(flags, "WEP")) has_wep = 1;
	if (strstr(flags, "OWE")) has_owe = 1;

	if (has_eap && has_wpa2)      snprintf(out, cap, "WPA2-EAP");
	else if (has_sae && has_wpa2) snprintf(out, cap, "WPA2/WPA3");
	else if (has_sae)             snprintf(out, cap, "WPA3");
	else if (has_wpa2)            snprintf(out, cap, "WPA2");
	else if (has_wpa)             snprintf(out, cap, "WPA");
	else if (has_owe)             snprintf(out, cap, "OWE");
	else if (has_wep)             snprintf(out, cap, "WEP");
	else                          snprintf(out, cap, "Open");
}

int cn_wpa_status(cn_wpa_ctrl_t *ctrl, cn_wpa_status_t *st)
{
	char buf[4096];
	char *line, *save = NULL;
	int r;

	memset(st, 0, sizeof(*st));
	st->id = -1;
	r = cn_wpa_request(ctrl, "STATUS", buf, sizeof(buf), 2000);
	if (r < 0)
		return r;

	for (line = strtok_r(buf, "\n", &save); line;
	     line = strtok_r(NULL, "\n", &save)) {
		char *eq = strchr(line, '=');
		if (!eq)
			continue;
		*eq++ = '\0';
		if (strcmp(line, "wpa_state") == 0)
			snprintf(st->wpa_state, sizeof(st->wpa_state), "%s", eq);
		else if (strcmp(line, "ssid") == 0)
			snprintf(st->ssid, sizeof(st->ssid), "%s", eq);
		else if (strcmp(line, "bssid") == 0)
			snprintf(st->bssid, sizeof(st->bssid), "%s", eq);
		else if (strcmp(line, "key_mgmt") == 0)
			snprintf(st->key_mgmt, sizeof(st->key_mgmt), "%s", eq);
		else if (strcmp(line, "ip_address") == 0)
			snprintf(st->ip_address, sizeof(st->ip_address), "%s", eq);
		else if (strcmp(line, "freq") == 0)
			st->freq = atoi(eq);
		else if (strcmp(line, "id") == 0)
			st->id = atoi(eq);
	}
	return 0;
}

int cn_wpa_scan(cn_wpa_ctrl_t *ctrl)
{
	char buf[256];
	int r = cn_wpa_request(ctrl, "SCAN", buf, sizeof(buf), 3000);
	if (r < 0)
		return r;
	if (strncmp(buf, "OK", 2) == 0 || strstr(buf, "FAIL-BUSY") != NULL)
		return 0;
	return -EIO;
}

static int cmp_ap(const void *a, const void *b)
{
	const cn_wifi_ap_t *pa = a;
	const cn_wifi_ap_t *pb = b;
	if (pa->connected != pb->connected)
		return pb->connected - pa->connected;
	if (pa->signal_dbm != pb->signal_dbm)
		return pb->signal_dbm - pa->signal_dbm;
	return strcmp(pa->ssid, pb->ssid);
}

int cn_wpa_scan_results(cn_wpa_ctrl_t *ctrl, cn_wifi_ap_t *out, size_t max,
			size_t *count_out)
{
	char buf[32768];
	char *line, *save = NULL;
	cn_wpa_status_t st;
	cn_wifi_saved_t saved[CN_MAX_SAVED];
	size_t saved_n = 0, count = 0;
	int r, first = 1;

	if (count_out)
		*count_out = 0;
	r = cn_wpa_request(ctrl, "SCAN_RESULTS", buf, sizeof(buf), 3000);
	if (r < 0)
		return r;

	memset(&st, 0, sizeof(st));
	(void)cn_wpa_status(ctrl, &st);
	(void)cn_wpa_list_networks(ctrl, saved, CN_MAX_SAVED, &saved_n);

	for (line = strtok_r(buf, "\n", &save); line;
	     line = strtok_r(NULL, "\n", &save)) {
		char *t1, *t2, *t3, *t4;
		char *bssid, *freq_s, *sig_s, *flags, *ssid;
		int dbm, freq;
		size_t i;
		int dup = -1;

		if (first) {
			first = 0;
			if (strncmp(line, "bssid", 5) == 0)
				continue;
		}
		t1 = strchr(line, '\t');
		if (!t1) continue;
		*t1++ = '\0';
		t2 = strchr(t1, '\t');
		if (!t2) continue;
		*t2++ = '\0';
		t3 = strchr(t2, '\t');
		if (!t3) continue;
		*t3++ = '\0';
		t4 = strchr(t3, '\t');
		if (!t4) continue;
		*t4++ = '\0';

		bssid = line;
		freq_s = t1;
		sig_s = t2;
		flags = t3;
		ssid = t4;
		if (!*ssid)
			continue;

		freq = atoi(freq_s);
		dbm = atoi(sig_s);

		/* Deduplicate by SSID, keeping strongest signal */
		for (i = 0; i < count; i++) {
			if (strcmp(out[i].ssid, ssid) == 0) {
				dup = (int)i;
				break;
			}
		}
		if (dup >= 0) {
			if (dbm > out[dup].signal_dbm) {
				out[dup].signal_dbm = dbm;
				out[dup].bars = cn_wpa_signal_bars(dbm);
				out[dup].freq = freq;
				snprintf(out[dup].bssid, sizeof(out[dup].bssid), "%s", bssid);
				snprintf(out[dup].flags, sizeof(out[dup].flags), "%s", flags);
				cn_wpa_classify_security(flags, out[dup].security,
							 sizeof(out[dup].security));
			}
			continue;
		}
		if (count >= max)
			continue;

		memset(&out[count], 0, sizeof(out[count]));
		snprintf(out[count].bssid, sizeof(out[count].bssid), "%s", bssid);
		out[count].freq = freq;
		out[count].signal_dbm = dbm;
		out[count].bars = cn_wpa_signal_bars(dbm);
		snprintf(out[count].flags, sizeof(out[count].flags), "%s", flags);
		cn_wpa_classify_security(flags, out[count].security,
					 sizeof(out[count].security));
		snprintf(out[count].ssid, sizeof(out[count].ssid), "%s", ssid);

		if (strcmp(st.wpa_state, "COMPLETED") == 0 &&
		    strcmp(st.ssid, ssid) == 0)
			out[count].connected = 1;

		for (i = 0; i < saved_n; i++) {
			if (strcmp(saved[i].ssid, ssid) == 0) {
				out[count].saved = 1;
				break;
			}
		}
		count++;
	}

	if (count > 1)
		qsort(out, count, sizeof(out[0]), cmp_ap);
	if (count_out)
		*count_out = count;
	return 0;
}

int cn_wpa_list_networks(cn_wpa_ctrl_t *ctrl, cn_wifi_saved_t *out, size_t max,
			 size_t *count_out)
{
	char buf[16384];
	char *line, *save = NULL;
	size_t count = 0;
	int r, first = 1;

	if (count_out)
		*count_out = 0;
	r = cn_wpa_request(ctrl, "LIST_NETWORKS", buf, sizeof(buf), 2000);
	if (r < 0)
		return r;

	for (line = strtok_r(buf, "\n", &save); line;
	     line = strtok_r(NULL, "\n", &save)) {
		char *t1, *t2, *t3;
		if (first) {
			first = 0;
			if (strncmp(line, "network id", 10) == 0)
				continue;
		}
		if (count >= max)
			break;
		t1 = strchr(line, '\t');
		if (!t1) continue;
		*t1++ = '\0';
		t2 = strchr(t1, '\t');
		if (!t2) continue;
		*t2++ = '\0';
		t3 = strchr(t2, '\t');
		if (t3) *t3++ = '\0';

		memset(&out[count], 0, sizeof(out[count]));
		out[count].id = atoi(line);
		snprintf(out[count].ssid, sizeof(out[count].ssid), "%s", t1);
		snprintf(out[count].bssid, sizeof(out[count].bssid), "%s", t2);
		if (t3)
			snprintf(out[count].flags, sizeof(out[count].flags), "%s", t3);
		count++;
	}

	if (count_out)
		*count_out = count;
	return 0;
}

static int quote_escape(const char *src, char *dst, size_t cap)
{
	size_t o = 0;
	if (o + 1 >= cap) return -1;
	dst[o++] = '"';
	for (; *src; src++) {
		if (*src == '"' || *src == '\\') {
			if (o + 2 >= cap) return -1;
			dst[o++] = '\\';
		}
		if (o + 1 >= cap) return -1;
		dst[o++] = *src;
	}
	if (o + 2 > cap) return -1;
	dst[o++] = '"';
	dst[o] = '\0';
	return 0;
}

int cn_wpa_connect(cn_wpa_ctrl_t *ctrl, const char *ssid,
		   const char *passphrase, const char *security_hint,
		   char *errbuf, size_t errcap)
{
	cn_wifi_saved_t saved[CN_MAX_SAVED];
	size_t saved_n = 0, i;
	int net_id = -1;
	char cmd[512], rep[256], qbuf[300];

	if (!ctrl || !ssid || !*ssid) {
		snprintf(errbuf, errcap, "Invalid SSID");
		return -EINVAL;
	}

	if (cn_wpa_list_networks(ctrl, saved, CN_MAX_SAVED, &saved_n) == 0) {
		for (i = 0; i < saved_n; i++) {
			if (strcmp(saved[i].ssid, ssid) == 0) {
				net_id = saved[i].id;
				break;
			}
		}
	}

	if (net_id < 0) {
		if (cn_wpa_request(ctrl, "ADD_NETWORK", rep, sizeof(rep), 2000) < 0 ||
		    !isdigit((unsigned char)rep[0])) {
			snprintf(errbuf, errcap, "ADD_NETWORK failed: %s", rep);
			return -EIO;
		}
		net_id = atoi(rep);

		if (quote_escape(ssid, qbuf, sizeof(qbuf)) < 0) {
			snprintf(errbuf, errcap, "SSID too long");
			return -EINVAL;
		}
		snprintf(cmd, sizeof(cmd), "SET_NETWORK %d ssid %s", net_id, qbuf);
		if (cn_wpa_request(ctrl, cmd, rep, sizeof(rep), 2000) < 0 ||
		    strncmp(rep, "OK", 2) != 0) {
			snprintf(errbuf, errcap, "SET_NETWORK ssid failed");
			return -EIO;
		}
	}

	if (passphrase && *passphrase) {
		if (quote_escape(passphrase, qbuf, sizeof(qbuf)) < 0) {
			snprintf(errbuf, errcap, "Passphrase too long");
			return -EINVAL;
		}
		snprintf(cmd, sizeof(cmd), "SET_NETWORK %d psk %s", net_id, qbuf);
		if (cn_wpa_request(ctrl, cmd, rep, sizeof(rep), 2000) < 0 ||
		    strncmp(rep, "OK", 2) != 0) {
			snprintf(errbuf, errcap, "Invalid passphrase (min 8 chars for WPA2/WPA3)");
			return -EINVAL;
		}
		if (security_hint && strcmp(security_hint, "WPA3") == 0) {
			snprintf(cmd, sizeof(cmd), "SET_NETWORK %d key_mgmt SAE", net_id);
			(void)cn_wpa_request(ctrl, cmd, rep, sizeof(rep), 2000);
			snprintf(cmd, sizeof(cmd), "SET_NETWORK %d ieee80211w 2", net_id);
			(void)cn_wpa_request(ctrl, cmd, rep, sizeof(rep), 2000);
		} else if (security_hint && strcmp(security_hint, "WPA2/WPA3") == 0) {
			snprintf(cmd, sizeof(cmd), "SET_NETWORK %d key_mgmt WPA-PSK SAE", net_id);
			(void)cn_wpa_request(ctrl, cmd, rep, sizeof(rep), 2000);
			snprintf(cmd, sizeof(cmd), "SET_NETWORK %d ieee80211w 1", net_id);
			(void)cn_wpa_request(ctrl, cmd, rep, sizeof(rep), 2000);
		}
	} else if (!passphrase || !*passphrase) {
		if (!security_hint || strcmp(security_hint, "Open") == 0 ||
		    strcmp(security_hint, "OWE") == 0) {
			snprintf(cmd, sizeof(cmd), "SET_NETWORK %d key_mgmt NONE", net_id);
			(void)cn_wpa_request(ctrl, cmd, rep, sizeof(rep), 2000);
		}
	}

	snprintf(cmd, sizeof(cmd), "ENABLE_NETWORK %d", net_id);
	(void)cn_wpa_request(ctrl, cmd, rep, sizeof(rep), 2000);

	snprintf(cmd, sizeof(cmd), "SELECT_NETWORK %d", net_id);
	if (cn_wpa_request(ctrl, cmd, rep, sizeof(rep), 2000) < 0 ||
	    strncmp(rep, "OK", 2) != 0) {
		snprintf(errbuf, errcap, "SELECT_NETWORK %d failed", net_id);
		return -EIO;
	}

	(void)cn_wpa_request(ctrl, "SAVE_CONFIG", rep, sizeof(rep), 2000);
	return 0;
}

int cn_wpa_disconnect(cn_wpa_ctrl_t *ctrl)
{
	char rep[128];
	int r = cn_wpa_request(ctrl, "DISCONNECT", rep, sizeof(rep), 2000);
	if (r < 0)
		return r;
	return strncmp(rep, "OK", 2) == 0 ? 0 : -EIO;
}

int cn_wpa_forget(cn_wpa_ctrl_t *ctrl, const char *ssid, int *removed_out)
{
	cn_wifi_saved_t saved[CN_MAX_SAVED];
	size_t n = 0, i;
	int removed = 0;
	char cmd[128], rep[128];

	if (removed_out)
		*removed_out = 0;
	if (cn_wpa_list_networks(ctrl, saved, CN_MAX_SAVED, &n) < 0)
		return -EIO;

	for (i = 0; i < n; i++) {
		if (strcmp(saved[i].ssid, ssid) == 0) {
			snprintf(cmd, sizeof(cmd), "REMOVE_NETWORK %d", saved[i].id);
			if (cn_wpa_request(ctrl, cmd, rep, sizeof(rep), 2000) >= 0 &&
			    strncmp(rep, "OK", 2) == 0)
				removed++;
		}
	}
	if (removed > 0)
		(void)cn_wpa_request(ctrl, "SAVE_CONFIG", rep, sizeof(rep), 2000);
	if (removed_out)
		*removed_out = removed;
	return removed > 0 ? 0 : -ENOENT;
}
