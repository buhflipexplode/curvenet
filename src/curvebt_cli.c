/* SPDX-License-Identifier: 0BSD */
/*
 * Copyright (C) 2026 by buhflipexplode <buhflipexplode@proton.me>
 *
 * curvebt: 0BSD dual-backend Bluetooth CLI (pure-core kernel MGMT + automatic BlueZ).
 */

#define _POSIX_C_SOURCE 200809L

#include "bt_backend.h"
#include "rfkill.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CURVEBT_VERSION "0.1.0"

static void usage(FILE *fp)
{
	fprintf(fp,
		"Usage:\n"
		"  curvebt status\n"
		"  curvebt power on|off\n"
		"  curvebt scan [<sec>]\n"
		"  curvebt devices\n"
		"  curvebt pair <mac>\n"
		"  curvebt trust <mac>\n"
		"  curvebt connect <mac>\n"
		"  curvebt disconnect <mac>\n"
		"  curvebt remove <mac>\n"
		"  curvebt -h | --help | -V | --version\n");
}

static void print_devices(const cn_bt_device_t *devs, size_t n)
{
	size_t i;
	printf("%-18s %-7s %-6s %-22s %s\n",
	       "MAC", "TYPE", "RSSI", "FLAGS", "NAME");
	for (i = 0; i < n; i++) {
		char rssi_s[16] = "-";
		char flags[64] = "";
		if (devs[i].has_rssi)
			snprintf(rssi_s, sizeof(rssi_s), "%ddBm", devs[i].rssi);
		snprintf(flags, sizeof(flags), "%s%s%s",
			 devs[i].paired ? "[Paired]" : "",
			 devs[i].trusted ? "[Trusted]" : "",
			 devs[i].connected ? "[Conn]" : "");
		printf("%-18s %-7s %-6s %-22s %s\n",
		       devs[i].addr,
		       devs[i].type_tag[0] ? devs[i].type_tag : "Dev",
		       rssi_s,
		       flags[0] ? flags : "-",
		       devs[i].name);
	}
}

static int cli_prompt_cb(const cn_bt_prompt_t *pr, char *reply,
			 size_t reply_cap, void *userdata)
{
	char line[64];
	(void)userdata;

	if (pr->kind == CN_BT_PROMPT_CONFIRM_PASSKEY) {
		printf("Confirm passkey %06u for %s [y/N]: ", pr->passkey, pr->addr);
		fflush(stdout);
		if (fgets(line, sizeof(line), stdin) &&
		    (line[0] == 'y' || line[0] == 'Y'))
			return 1;
		return 0;
	} else if (pr->kind == CN_BT_PROMPT_PIN_CODE) {
		printf("Enter PIN code for %s: ", pr->addr);
		fflush(stdout);
		if (fgets(line, sizeof(line), stdin)) {
			size_t l = strlen(line);
			while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r'))
				line[--l] = '\0';
			snprintf(reply, reply_cap, "%s", line);
			return l > 0;
		}
		return 0;
	} else if (pr->kind == CN_BT_PROMPT_PASSKEY_NOTIFY) {
		printf("Passkey for %s: %06u\n", pr->addr, pr->passkey);
		fflush(stdout);
	}
	return 1;
}

int main(int argc, char **argv)
{
	cn_bt_ctx_t ctx;
	char err[256] = "";
	const char *cmd = (argc >= 2) ? argv[1] : "status";

	if (strcmp(cmd, "-h") == 0 || strcmp(cmd, "--help") == 0) {
		usage(stdout);
		return 0;
	}
	if (strcmp(cmd, "-V") == 0 || strcmp(cmd, "--version") == 0) {
		printf("curvebt %s\n", CURVEBT_VERSION);
		return 0;
	}

	if (cn_bt_open(&ctx) < 0) {
		fprintf(stderr, "curvebt: no Bluetooth adapter/backend available (kernel AF_BLUETOOTH or BlueZ)\n");
		return 1;
	}

	if (strcmp(cmd, "status") == 0) {
		cn_bt_adapter_t ad[CN_BT_MAX_ADAPTERS];
		size_t n = 0, i;
		int bs = 0, bh = 0, bf = 0;

		(void)cn_rfkill_get(CN_RFKILL_BLUETOOTH, &bs, &bh, &bf);
		(void)cn_bt_list_adapters(&ctx, ad, CN_BT_MAX_ADAPTERS, &n);
		printf("Backend  : %s\n", cn_bt_mode_name(&ctx));
		printf("RFKill   : %s\n", !bf ? "n/a" : (bh ? "hard-blocked" : (bs ? "soft-blocked" : "unblocked")));
		printf("Adapters : %zu\n", n);
		for (i = 0; i < n; i++) {
			printf("  %s  %s  %-20s  power=%s pairable=%s discoverable=%s\n",
			       ad[i].hci_name, ad[i].addr, ad[i].name,
			       ad[i].powered ? "on" : "off",
			       ad[i].pairable ? "on" : "off",
			       ad[i].discoverable ? "on" : "off");
		}
		cn_bt_close(&ctx);
		return 0;
	}

	if (strcmp(cmd, "power") == 0) {
		int on;
		if (argc < 3 || (strcmp(argv[2], "on") != 0 && strcmp(argv[2], "off") != 0)) {
			fprintf(stderr, "Usage: curvebt power on|off\n");
			cn_bt_close(&ctx);
			return 2;
		}
		on = (strcmp(argv[2], "on") == 0);
		if (cn_bt_set_power(&ctx, on, err, sizeof(err)) < 0) {
			fprintf(stderr, "curvebt: %s\n", err);
			cn_bt_close(&ctx);
			return 1;
		}
		printf("Bluetooth power: %s (%s)\n", on ? "on" : "off", cn_bt_mode_name(&ctx));
		cn_bt_close(&ctx);
		return 0;
	}

	if (strcmp(cmd, "scan") == 0) {
		cn_bt_device_t devs[CN_BT_MAX_DEVICES];
		size_t n = 0;
		int secs = (argc >= 3) ? atoi(argv[2]) : 5;
		if (secs <= 0) secs = 5;
		if (cn_bt_scan_for_seconds(&ctx, secs, devs, CN_BT_MAX_DEVICES,
					   &n, err, sizeof(err)) < 0) {
			fprintf(stderr, "curvebt: %s\n", err);
			cn_bt_close(&ctx);
			return 1;
		}
		print_devices(devs, n);
		cn_bt_close(&ctx);
		return 0;
	}

	if (strcmp(cmd, "devices") == 0) {
		cn_bt_device_t devs[CN_BT_MAX_DEVICES];
		size_t n = 0;
		if (cn_bt_list_devices(&ctx, devs, CN_BT_MAX_DEVICES, &n) < 0) {
			fprintf(stderr, "curvebt: failed to list devices\n");
			cn_bt_close(&ctx);
			return 1;
		}
		print_devices(devs, n);
		cn_bt_close(&ctx);
		return 0;
	}

	if (strcmp(cmd, "pair") == 0 || strcmp(cmd, "trust") == 0 ||
	    strcmp(cmd, "connect") == 0 || strcmp(cmd, "disconnect") == 0 ||
	    strcmp(cmd, "remove") == 0) {
		int r = 0;
		if (argc < 3) {
			fprintf(stderr, "Usage: curvebt %s <mac>\n", cmd);
			cn_bt_close(&ctx);
			return 2;
		}
		if (strcmp(cmd, "pair") == 0)
			r = cn_bt_pair(&ctx, argv[2], CN_BDADDR_BREDR,
				       cli_prompt_cb, NULL, err, sizeof(err));
		else if (strcmp(cmd, "trust") == 0)
			r = cn_bt_trust(&ctx, argv[2], 1, err, sizeof(err));
		else if (strcmp(cmd, "connect") == 0)
			r = cn_bt_connect(&ctx, argv[2], err, sizeof(err));
		else if (strcmp(cmd, "disconnect") == 0)
			r = cn_bt_disconnect(&ctx, argv[2], err, sizeof(err));
		else if (strcmp(cmd, "remove") == 0)
			r = cn_bt_remove(&ctx, argv[2], CN_BDADDR_BREDR, err, sizeof(err));

		if (r < 0) {
			fprintf(stderr, "curvebt: %s\n", err[0] ? err : "operation failed");
			cn_bt_close(&ctx);
			return 1;
		}
		printf("%s %s: ok\n", cmd, argv[2]);
		cn_bt_close(&ctx);
		return 0;
	}

	cn_bt_close(&ctx);
	usage(stderr);
	return 2;
}
