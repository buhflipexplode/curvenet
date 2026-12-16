/* SPDX-License-Identifier: 0BSD */
/*
 * Copyright (C) 2026 by buhflipexplode <buhflipexplode@proton.me>
 *
 * bt_backend: automatic dual-backend Bluetooth dispatcher.
 */

#define _POSIX_C_SOURCE 200809L

#include "bt_backend.h"
#include "rfkill.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int run_btctl(const cn_bt_ctx_t *ctx, char *const extra_args[],
		     char *out, size_t out_cap, int timeout_ms)
{
	int pfd[2];
	pid_t pid;
	size_t used = 0;
	int status = 0;
	char *argv[16];
	int argc = 0, i;

	if (out && out_cap > 0)
		out[0] = '\0';
	if (!ctx->btctl_path[0])
		return -ENOENT;

	argv[argc++] = (char *)ctx->btctl_path;
	for (i = 0; extra_args && extra_args[i] && argc < 15; i++)
		argv[argc++] = extra_args[i];
	argv[argc] = NULL;

	if (pipe(pfd) < 0)
		return -errno;

	pid = fork();
	if (pid < 0) {
		int e = errno;
		close(pfd[0]);
		close(pfd[1]);
		return -e;
	}
	if (pid == 0) {
		int devnull = open("/dev/null", O_RDONLY);
		if (devnull >= 0) {
			dup2(devnull, STDIN_FILENO);
			if (devnull > 2) close(devnull);
		}
		dup2(pfd[1], STDOUT_FILENO);
		dup2(pfd[1], STDERR_FILENO);
		close(pfd[0]);
		close(pfd[1]);
		setenv("NO_COLOR", "1", 1);
		setenv("TERM", "dumb", 1);
		execvp(argv[0], argv);
		_exit(127);
	}

	close(pfd[1]);
	{
		struct pollfd pf;
		pf.fd = pfd[0];
		pf.events = POLLIN;
		for (;;) {
			int pr = poll(&pf, 1, timeout_ms > 0 ? timeout_ms : 4000);
			if (pr < 0) {
				if (errno == EINTR) continue;
				break;
			}
			if (pr == 0)
				break;
			if (pf.revents & (POLLIN | POLLHUP)) {
				char tmp[1024];
				ssize_t n = read(pfd[0], tmp, sizeof(tmp));
				if (n <= 0)
					break;
				if (out && used + 1U < out_cap) {
					size_t cp = (size_t)n;
					if (used + cp >= out_cap)
						cp = out_cap - 1U - used;
					memcpy(out + used, tmp, cp);
					used += cp;
					out[used] = '\0';
				}
			}
		}
	}
	close(pfd[0]);

	while (waitpid(pid, &status, 0) < 0) {
		if (errno != EINTR)
			return -errno;
	}
	if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
		return 0;
	return -EIO;
}

static void strip_ansi(char *s)
{
	char *r = s, *w = s;
	while (*r) {
		if (*r == '\033' && r[1] == '[') {
			r += 2;
			while (*r && !((*r >= '@' && *r <= '~')))
				r++;
			if (*r) r++;
		} else if (*r == '\r') {
			r++;
		} else {
			*w++ = *r++;
		}
	}
	*w = '\0';
}

static int find_bluetoothctl(char *out, size_t cap)
{
	const char *env = getenv("CURVEBT_BLUETOOTHCTL");
	if (env && *env && access(env, X_OK) == 0) {
		snprintf(out, cap, "%s", env);
		return 0;
	}
	if (access("/usr/bin/bluetoothctl", X_OK) == 0) {
		snprintf(out, cap, "/usr/bin/bluetoothctl");
		return 0;
	}
	return -ENOENT;
}

static int probe_bluez(cn_bt_ctx_t *ctx)
{
	char buf[2048];
	char *args[] = { "show", NULL };
	if (find_bluetoothctl(ctx->btctl_path, sizeof(ctx->btctl_path)) < 0)
		return 0;
	if (run_btctl(ctx, args, buf, sizeof(buf), 2000) == 0 &&
	    strstr(buf, "Controller ") != NULL)
		return 1;
	return 0;
}

int cn_bt_open(cn_bt_ctx_t *ctx)
{
	const char *force = getenv("CURVEBT_BACKEND");

	memset(ctx, 0, sizeof(*ctx));
	ctx->mode = CN_BT_MODE_NONE;

	if (force && strcmp(force, "bluez") == 0) {
		if (find_bluetoothctl(ctx->btctl_path, sizeof(ctx->btctl_path)) == 0) {
			ctx->mode = CN_BT_MODE_BLUEZ;
			return 0;
		}
		return -ENOENT;
	}

	if (force && strcmp(force, "kernel") == 0) {
		ctx->mgmt = cn_bt_mgmt_open();
		if (ctx->mgmt) {
			ctx->mode = CN_BT_MODE_KERNEL;
			return 0;
		}
		return -ENODEV;
	}

	/* Auto mode: prefer active BlueZ if bluetoothctl + bluetoothd respond, else kernel MGMT */
	if (probe_bluez(ctx)) {
		ctx->mode = CN_BT_MODE_BLUEZ;
		return 0;
	}

	ctx->mgmt = cn_bt_mgmt_open();
	if (ctx->mgmt) {
		ctx->mode = CN_BT_MODE_KERNEL;
		return 0;
	}
	return -ENODEV;
}

void cn_bt_close(cn_bt_ctx_t *ctx)
{
	if (!ctx)
		return;
	if (ctx->mgmt) {
		cn_bt_mgmt_close(ctx->mgmt);
		ctx->mgmt = NULL;
	}
	ctx->mode = CN_BT_MODE_NONE;
}

const char *cn_bt_mode_name(const cn_bt_ctx_t *ctx)
{
	if (!ctx)
		return "None";
	switch (ctx->mode) {
	case CN_BT_MODE_BLUEZ:  return "BlueZ";
	case CN_BT_MODE_KERNEL: return "Core-MGMT";
	default:                return "Unavailable";
	}
}

static void bluez_classify_icon_or_uuid(const char *info_text, char *tag, size_t cap)
{
	if (strstr(info_text, "Icon: audio") ||
	    strstr(info_text, "Audio Sink") ||
	    strstr(info_text, "Headset") ||
	    strstr(info_text, "Handsfree") ||
	    strstr(info_text, "0000110b")) {
		snprintf(tag, cap, "Audio");
	} else if (strstr(info_text, "Icon: input") ||
		   strstr(info_text, "Human Interface") ||
		   strstr(info_text, "00001124") ||
		   strstr(info_text, "00001812")) {
		snprintf(tag, cap, "Input");
	} else if (strstr(info_text, "Icon: phone")) {
		snprintf(tag, cap, "Phone");
	} else if (strstr(info_text, "AddressType: random") ||
		   strstr(info_text, "Generic Attribute")) {
		snprintf(tag, cap, "BLE");
	} else {
		snprintf(tag, cap, "Dev");
	}
}

int cn_bt_list_adapters(cn_bt_ctx_t *ctx, cn_bt_adapter_t *out, size_t max,
			size_t *count_out)
{
	if (count_out)
		*count_out = 0;
	if (!ctx || !out || max == 0)
		return -EINVAL;

	if (ctx->mode == CN_BT_MODE_KERNEL)
		return cn_bt_mgmt_list_adapters(ctx->mgmt, out, max, count_out);

	if (ctx->mode == CN_BT_MODE_BLUEZ) {
		char buf[4096];
		char *args[] = { "show", NULL };
		char *line, *save = NULL;
		cn_bt_adapter_t *a = &out[0];

		if (run_btctl(ctx, args, buf, sizeof(buf), 2000) < 0)
			return -EIO;
		strip_ansi(buf);
		memset(a, 0, sizeof(*a));
		snprintf(a->hci_name, sizeof(a->hci_name), "hci0");

		for (line = strtok_r(buf, "\n", &save); line;
		     line = strtok_r(NULL, "\n", &save)) {
			while (*line == ' ' || *line == '\t') line++;
			if (strncmp(line, "Controller ", 11) == 0) {
				sscanf(line + 11, "%17s", a->addr);
			} else if (strncmp(line, "Alias: ", 7) == 0) {
				snprintf(a->name, sizeof(a->name), "%s", line + 7);
			} else if (strncmp(line, "Name: ", 6) == 0 && !a->name[0]) {
				snprintf(a->name, sizeof(a->name), "%s", line + 6);
			} else if (strncmp(line, "Powered: ", 9) == 0) {
				a->powered = (strstr(line + 9, "yes") != NULL);
			} else if (strncmp(line, "Pairable: ", 10) == 0) {
				a->pairable = (strstr(line + 10, "yes") != NULL);
			} else if (strncmp(line, "Discoverable: ", 14) == 0) {
				a->discoverable = (strstr(line + 14, "yes") != NULL);
			} else if (strncmp(line, "Discovering: ", 13) == 0) {
				a->discovering = (strstr(line + 13, "yes") != NULL);
			}
		}
		if (a->addr[0]) {
			if (!a->name[0])
				snprintf(a->name, sizeof(a->name), "Bluetooth Adapter");
			if (count_out)
				*count_out = 1;
			return 0;
		}
		return 0;
	}
	return -ENODEV;
}

int cn_bt_set_power(cn_bt_ctx_t *ctx, int on, char *errbuf, size_t errcap)
{
	if (on)
		(void)cn_rfkill_set(CN_RFKILL_BLUETOOTH, 0);

	if (ctx->mode == CN_BT_MODE_KERNEL) {
		int r = cn_bt_mgmt_set_powered(ctx->mgmt, ctx->adapter_index, on);
		if (r < 0)
			snprintf(errbuf, errcap, "Kernel MGMT power %s failed (%d)",
				 on ? "on" : "off", -r);
		return r;
	}
	if (ctx->mode == CN_BT_MODE_BLUEZ) {
		char buf[512];
		char *args[] = { "power", on ? "on" : "off", NULL };
		if (run_btctl(ctx, args, buf, sizeof(buf), 3000) < 0) {
			snprintf(errbuf, errcap, "bluetoothctl power %s failed",
				 on ? "on" : "off");
			return -EIO;
		}
		return 0;
	}
	snprintf(errbuf, errcap, "No Bluetooth backend available");
	return -ENODEV;
}

int cn_bt_set_pairable(cn_bt_ctx_t *ctx, int on, char *errbuf, size_t errcap)
{
	if (ctx->mode == CN_BT_MODE_KERNEL) {
		int r = cn_bt_mgmt_set_pairable(ctx->mgmt, ctx->adapter_index, on);
		if (r < 0)
			snprintf(errbuf, errcap, "MGMT set pairable failed (%d)", -r);
		return r;
	}
	if (ctx->mode == CN_BT_MODE_BLUEZ) {
		char buf[512];
		char *args[] = { "pairable", on ? "on" : "off", NULL };
		if (run_btctl(ctx, args, buf, sizeof(buf), 2000) < 0) {
			snprintf(errbuf, errcap, "bluetoothctl pairable failed");
			return -EIO;
		}
		return 0;
	}
	return -ENODEV;
}

int cn_bt_set_discoverable(cn_bt_ctx_t *ctx, int on, char *errbuf, size_t errcap)
{
	if (ctx->mode == CN_BT_MODE_KERNEL) {
		int r = cn_bt_mgmt_set_discoverable(ctx->mgmt, ctx->adapter_index, on);
		if (r < 0)
			snprintf(errbuf, errcap, "MGMT set discoverable failed (%d)", -r);
		return r;
	}
	if (ctx->mode == CN_BT_MODE_BLUEZ) {
		char buf[512];
		char *args[] = { "discoverable", on ? "on" : "off", NULL };
		if (run_btctl(ctx, args, buf, sizeof(buf), 2000) < 0) {
			snprintf(errbuf, errcap, "bluetoothctl discoverable failed");
			return -EIO;
		}
		return 0;
	}
	return -ENODEV;
}

int cn_bt_scan_start(cn_bt_ctx_t *ctx, char *errbuf, size_t errcap)
{
	if (ctx->mode == CN_BT_MODE_KERNEL) {
		int r = cn_bt_mgmt_start_discovery(ctx->mgmt, ctx->adapter_index);
		if (r < 0) {
			snprintf(errbuf, errcap, "MGMT start discovery failed (%d)", -r);
			return r;
		}
		ctx->scanning = 1;
		return 0;
	}
	if (ctx->mode == CN_BT_MODE_BLUEZ) {
		char buf[512];
		char *args[] = { "--timeout", "4", "scan", "on", NULL };
		(void)run_btctl(ctx, args, buf, sizeof(buf), 5000);
		ctx->scanning = 0;
		return 0;
	}
	snprintf(errbuf, errcap, "No Bluetooth backend available");
	return -ENODEV;
}

int cn_bt_scan_stop(cn_bt_ctx_t *ctx, char *errbuf, size_t errcap)
{
	if (ctx->mode == CN_BT_MODE_KERNEL) {
		int r = cn_bt_mgmt_stop_discovery(ctx->mgmt, ctx->adapter_index);
		ctx->scanning = 0;
		if (r < 0)
			snprintf(errbuf, errcap, "MGMT stop discovery failed (%d)", -r);
		return r;
	}
	if (ctx->mode == CN_BT_MODE_BLUEZ) {
		char buf[256];
		char *args[] = { "scan", "off", NULL };
		(void)run_btctl(ctx, args, buf, sizeof(buf), 2000);
		ctx->scanning = 0;
		return 0;
	}
	return -ENODEV;
}

int cn_bt_poll(cn_bt_ctx_t *ctx, int timeout_ms,
	       cn_bt_prompt_cb_t prompt_cb, void *userdata)
{
	if (!ctx || ctx->mode != CN_BT_MODE_KERNEL)
		return 0;
	return cn_bt_mgmt_poll_events(ctx->mgmt, timeout_ms,
				      ctx->cached_devs, CN_BT_MAX_DEVICES,
				      &ctx->cached_count, prompt_cb, userdata);
}

int cn_bt_scan_for_seconds(cn_bt_ctx_t *ctx, int seconds,
			   cn_bt_device_t *out, size_t max, size_t *count_out,
			   char *errbuf, size_t errcap)
{
	if (seconds < 1) seconds = 5;
	if (seconds > 60) seconds = 60;

	if (ctx->mode == CN_BT_MODE_KERNEL) {
		time_t end = time(NULL) + seconds;
		int r = cn_bt_scan_start(ctx, errbuf, errcap);
		if (r < 0)
			return r;
		while (time(NULL) < end) {
			(void)cn_bt_poll(ctx, 200, NULL, NULL);
		}
		(void)cn_bt_scan_stop(ctx, errbuf, errcap);
		return cn_bt_list_devices(ctx, out, max, count_out);
	}
	if (ctx->mode == CN_BT_MODE_BLUEZ) {
		char tbuf[16], buf[4096];
		char *args[5];
		snprintf(tbuf, sizeof(tbuf), "%d", seconds);
		args[0] = "--timeout";
		args[1] = tbuf;
		args[2] = "scan";
		args[3] = "on";
		args[4] = NULL;
		(void)run_btctl(ctx, args, buf, sizeof(buf), (seconds + 2) * 1000);
		return cn_bt_list_devices(ctx, out, max, count_out);
	}
	snprintf(errbuf, errcap, "No Bluetooth backend available");
	return -ENODEV;
}

static int cmp_bt_dev(const void *a, const void *b)
{
	const cn_bt_device_t *da = a;
	const cn_bt_device_t *db = b;
	if (da->connected != db->connected)
		return db->connected - da->connected;
	if (da->paired != db->paired)
		return db->paired - da->paired;
	if (da->has_rssi != db->has_rssi)
		return db->has_rssi - da->has_rssi;
	if (da->has_rssi && da->rssi != db->rssi)
		return db->rssi - da->rssi;
	return strcmp(da->name, db->name);
}

int cn_bt_list_devices(cn_bt_ctx_t *ctx, cn_bt_device_t *out, size_t max,
		       size_t *count_out)
{
	if (count_out)
		*count_out = 0;
	if (!ctx || !out || max == 0)
		return -EINVAL;

	if (ctx->mode == CN_BT_MODE_KERNEL) {
		size_t n = ctx->cached_count < max ? ctx->cached_count : max;
		if (n > 0)
			memcpy(out, ctx->cached_devs, n * sizeof(*out));
		if (n > 1)
			qsort(out, n, sizeof(out[0]), cmp_bt_dev);
		if (count_out)
			*count_out = n;
		return 0;
	}

	if (ctx->mode == CN_BT_MODE_BLUEZ) {
		char buf[16384];
		char *args[] = { "devices", NULL };
		char *line, *save = NULL;
		size_t count = 0;

		if (run_btctl(ctx, args, buf, sizeof(buf), 3000) < 0)
			return -EIO;
		strip_ansi(buf);

		for (line = strtok_r(buf, "\n", &save); line && count < max;
		     line = strtok_r(NULL, "\n", &save)) {
			char mac[32];
			char *name_start;
			char info_buf[4096];
			char *iargs[3];
			cn_bt_device_t *d;

			if (strncmp(line, "Device ", 7) != 0)
				continue;
			if (sscanf(line + 7, "%17s", mac) != 1)
				continue;
			name_start = strchr(line + 7, ' ');
			if (name_start) {
				while (*name_start == ' ') name_start++;
			}

			d = &out[count];
			memset(d, 0, sizeof(*d));
			snprintf(d->addr, sizeof(d->addr), "%s", mac);
			snprintf(d->name, sizeof(d->name), "%s",
				 (name_start && *name_start) ? name_start : mac);
			snprintf(d->type_tag, sizeof(d->type_tag), "Dev");

			iargs[0] = "info";
			iargs[1] = mac;
			iargs[2] = NULL;
			if (run_btctl(ctx, iargs, info_buf, sizeof(info_buf), 1500) == 0) {
				char *p;
				strip_ansi(info_buf);
				bluez_classify_icon_or_uuid(info_buf, d->type_tag,
							    sizeof(d->type_tag));
				if (strstr(info_buf, "Paired: yes")) d->paired = 1;
				if (strstr(info_buf, "Trusted: yes")) d->trusted = 1;
				if (strstr(info_buf, "Connected: yes")) d->connected = 1;
				p = strstr(info_buf, "RSSI:");
				if (p) {
					int rssi_val = 0;
					/* Format can be "RSSI: 0xffffffc4 (-60)" or "RSSI: -60" */
					char *paren = strchr(p, '(');
					if (paren && sscanf(paren + 1, "%d", &rssi_val) == 1) {
						d->rssi = rssi_val;
						d->has_rssi = 1;
					} else if (sscanf(p + 5, "%d", &rssi_val) == 1) {
						d->rssi = rssi_val;
						d->has_rssi = 1;
					}
				}
			}
			count++;
		}

		if (count > 1)
			qsort(out, count, sizeof(out[0]), cmp_bt_dev);
		if (count_out)
			*count_out = count;
		return 0;
	}
	return -ENODEV;
}

int cn_bt_pair(cn_bt_ctx_t *ctx, const char *mac, uint8_t addr_type,
	       cn_bt_prompt_cb_t prompt_cb, void *userdata,
	       char *errbuf, size_t errcap)
{
	if (ctx->mode == CN_BT_MODE_KERNEL) {
		int r = cn_bt_mgmt_pair(ctx->mgmt, ctx->adapter_index, mac,
					addr_type, prompt_cb, userdata,
					errbuf, errcap);
		if (r == 0) {
			size_t i;
			for (i = 0; i < ctx->cached_count; i++) {
				if (strcmp(ctx->cached_devs[i].addr, mac) == 0)
					ctx->cached_devs[i].paired = 1;
			}
		}
		return r;
	}
	if (ctx->mode == CN_BT_MODE_BLUEZ) {
		char buf[1024];
		char *args[] = { "pair", (char *)mac, NULL };
		if (run_btctl(ctx, args, buf, sizeof(buf), 15000) < 0 &&
		    !strstr(buf, "Pairing successful")) {
			strip_ansi(buf);
			snprintf(errbuf, errcap, "Pair failed: %.120s", buf);
			return -EIO;
		}
		return 0;
	}
	snprintf(errbuf, errcap, "No Bluetooth backend available");
	return -ENODEV;
}

int cn_bt_trust(cn_bt_ctx_t *ctx, const char *mac, int on,
		char *errbuf, size_t errcap)
{
	if (ctx->mode == CN_BT_MODE_KERNEL) {
		size_t i;
		for (i = 0; i < ctx->cached_count; i++) {
			if (strcmp(ctx->cached_devs[i].addr, mac) == 0)
				ctx->cached_devs[i].trusted = on ? 1 : 0;
		}
		return 0;
	}
	if (ctx->mode == CN_BT_MODE_BLUEZ) {
		char buf[512];
		char *args[] = { on ? "trust" : "untrust", (char *)mac, NULL };
		if (run_btctl(ctx, args, buf, sizeof(buf), 3000) < 0) {
			snprintf(errbuf, errcap, "bluetoothctl %s %s failed",
				 on ? "trust" : "untrust", mac);
			return -EIO;
		}
		return 0;
	}
	return -ENODEV;
}

int cn_bt_connect(cn_bt_ctx_t *ctx, const char *mac,
		  char *errbuf, size_t errcap)
{
	if (ctx->mode == CN_BT_MODE_KERNEL) {
		int r = cn_bt_mgmt_hidp_connect(mac, errbuf, errcap);
		if (r == 0) {
			size_t i;
			for (i = 0; i < ctx->cached_count; i++) {
				if (strcmp(ctx->cached_devs[i].addr, mac) == 0)
					ctx->cached_devs[i].connected = 1;
			}
		}
		return r;
	}
	if (ctx->mode == CN_BT_MODE_BLUEZ) {
		char buf[1024];
		char *args[] = { "connect", (char *)mac, NULL };
		if (run_btctl(ctx, args, buf, sizeof(buf), 12000) < 0 &&
		    !strstr(buf, "Connection successful")) {
			strip_ansi(buf);
			snprintf(errbuf, errcap, "Connect failed: %.120s", buf);
			return -EIO;
		}
		return 0;
	}
	snprintf(errbuf, errcap, "No Bluetooth backend available");
	return -ENODEV;
}

int cn_bt_disconnect(cn_bt_ctx_t *ctx, const char *mac,
		     char *errbuf, size_t errcap)
{
	if (ctx->mode == CN_BT_MODE_KERNEL) {
		size_t i;
		for (i = 0; i < ctx->cached_count; i++) {
			if (strcmp(ctx->cached_devs[i].addr, mac) == 0)
				ctx->cached_devs[i].connected = 0;
		}
		return 0;
	}
	if (ctx->mode == CN_BT_MODE_BLUEZ) {
		char buf[512];
		char *args[] = { "disconnect", (char *)mac, NULL };
		if (run_btctl(ctx, args, buf, sizeof(buf), 5000) < 0) {
			snprintf(errbuf, errcap, "Disconnect %s failed", mac);
			return -EIO;
		}
		return 0;
	}
	return -ENODEV;
}

int cn_bt_remove(cn_bt_ctx_t *ctx, const char *mac, uint8_t addr_type,
		 char *errbuf, size_t errcap)
{
	if (ctx->mode == CN_BT_MODE_KERNEL) {
		int r = cn_bt_mgmt_unpair(ctx->mgmt, ctx->adapter_index, mac, addr_type);
		size_t i;
		for (i = 0; i < ctx->cached_count; i++) {
			if (strcmp(ctx->cached_devs[i].addr, mac) == 0) {
				memmove(&ctx->cached_devs[i], &ctx->cached_devs[i + 1],
					(ctx->cached_count - 1U - i) * sizeof(ctx->cached_devs[0]));
				ctx->cached_count--;
				break;
			}
		}
		if (r < 0)
			snprintf(errbuf, errcap, "MGMT unpair returned %d", -r);
		return r;
	}
	if (ctx->mode == CN_BT_MODE_BLUEZ) {
		char buf[512];
		char *args[] = { "remove", (char *)mac, NULL };
		if (run_btctl(ctx, args, buf, sizeof(buf), 5000) < 0) {
			snprintf(errbuf, errcap, "Remove %s failed", mac);
			return -EIO;
		}
		return 0;
	}
	return -ENODEV;
}
