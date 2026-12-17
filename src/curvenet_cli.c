/* SPDX-License-Identifier: 0BSD */
/*
 * Copyright (C) 2026 by buhflipexplode <buhflipexplode@proton.me>
 *
 * curvenet: 0BSD CLI network manager for Curve Linux (wpa_supplicant + dhcpcd + rfkill).
 */

#define _POSIX_C_SOURCE 200809L

#include "firewall.h"
#include "net_sys.h"
#include "rfkill.h"
#include "wpa_ctrl.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CURVENET_VERSION "0.2.0"

static void usage(FILE *fp)
{
	fprintf(fp,
		"Usage:\n"
		"  curvenet status\n"
		"  curvenet wifi list [<iface>]\n"
		"  curvenet wifi connect <ssid> [passphrase] [--iface <iface>]\n"
		"  curvenet wifi disconnect [<iface>]\n"
		"  curvenet wifi forget <ssid> [<iface>]\n"
		"  curvenet radio [wifi|bt] [on|off]\n"
		"  curvenet firewall [status | enable | disable | allow-ssh | deny-ssh]\n"
		"  curvenet hostname [<new-hostname>]\n"
		"  curvenet -h | --help | -V | --version\n");
}

static const char *bars_ascii(int bars)
{
	switch (bars) {
	case 4: return "****";
	case 3: return "*** ";
	case 2: return "**  ";
	case 1: return "*   ";
	default: return "    ";
	}
}

static int cmd_status(void)
{
	cn_iface_t ifaces[CN_MAX_IFACES];
	cn_sysinfo_t sys;
	cn_fw_status_t fw;
	size_t n = cn_list_ifaces(ifaces, CN_MAX_IFACES);
	size_t i;
	int ws = 0, wh = 0, wf = 0, bs = 0, bh = 0, bf = 0;

	cn_get_sysinfo(&sys);
	cn_fw_get_status(&fw);
	(void)cn_rfkill_get(CN_RFKILL_WLAN, &ws, &wh, &wf);
	(void)cn_rfkill_get(CN_RFKILL_BLUETOOTH, &bs, &bh, &bf);

	printf("Hostname : %s\n", sys.hostname);
	printf("Gateway  : %s%s%s\n",
	       sys.gateway[0] ? sys.gateway : "(none)",
	       sys.gw_iface[0] ? " via " : "",
	       sys.gw_iface);
	printf("DNS      : ");
	if (sys.dns_count == 0) {
		printf("(none)\n");
	} else {
		for (i = 0; i < sys.dns_count; i++)
			printf("%s%s", i ? ", " : "", sys.dns[i]);
		printf("\n");
	}
	printf("Radio    : wifi=%s bt=%s\n",
	       !wf ? "n/a" : (wh ? "hard-blocked" : (ws ? "off" : "on")),
	       !bf ? "n/a" : (bh ? "hard-blocked" : (bs ? "off" : "on")));
	if (!fw.installed) {
		printf("Firewall : N/A (nftables not installed)\n\n");
	} else {
		printf("Firewall : %s (ssh=%s)\n\n",
		       fw.active ? "ON" : "OFF",
		       fw.ssh_allowed ? "allowed" : "denied");
	}

	printf("%-14s %-6s %-8s %-17s %-16s %s\n",
	       "INTERFACE", "TYPE", "STATE", "MAC", "IPV4", "INFO");
	for (i = 0; i < n; i++) {
		char extra[160] = "";
		if (ifaces[i].is_wifi) {
			cn_wpa_ctrl_t *ctrl = cn_wpa_open(ifaces[i].name);
			if (ctrl) {
				cn_wpa_status_t st;
				if (cn_wpa_status(ctrl, &st) == 0 && st.ssid[0]) {
					snprintf(extra, sizeof(extra), "SSID=%s (%s)",
						 st.ssid, st.wpa_state);
				} else if (st.wpa_state[0]) {
					snprintf(extra, sizeof(extra), "%s", st.wpa_state);
				}
				cn_wpa_close(ctrl);
			}
		} else if (ifaces[i].speed_mbps > 0) {
			snprintf(extra, sizeof(extra), "%dMb/s", ifaces[i].speed_mbps);
		}
		printf("%-14s %-6s %-8s %-17s %-16s %s\n",
		       ifaces[i].name,
		       ifaces[i].is_loopback ? "loop" : (ifaces[i].is_wifi ? "wifi" : "eth"),
		       ifaces[i].operstate,
		       ifaces[i].mac,
		       ifaces[i].ipv4[0] ? ifaces[i].ipv4 : "-",
		       extra);
	}
	return 0;
}

static int resolve_wifi_iface(const char *opt_iface, char *out, size_t cap)
{
	if (opt_iface && *opt_iface) {
		snprintf(out, cap, "%s", opt_iface);
		return 0;
	}
	if (cn_default_wifi_iface(out, cap) == 0)
		return 0;
	fprintf(stderr, "curvenet: no wireless interface found\n");
	return 1;
}

static int cmd_wifi_list(const char *opt_iface)
{
	char iface[64], err[256] = "";
	cn_wpa_ctrl_t *ctrl;
	cn_wifi_ap_t aps[CN_MAX_APS];
	size_t n = 0, i;

	if (resolve_wifi_iface(opt_iface, iface, sizeof(iface)) != 0)
		return 1;

	ctrl = cn_wpa_open(iface);
	if (!ctrl) {
		if (cn_ensure_wpa_supplicant(iface, err, sizeof(err)) < 0) {
			fprintf(stderr, "curvenet: %s\n", err);
			return 1;
		}
		ctrl = cn_wpa_open(iface);
	}
	if (!ctrl) {
		fprintf(stderr, "curvenet: failed to open wpa_supplicant control socket for %s\n",
			iface);
		return 1;
	}

	(void)cn_wpa_scan(ctrl);
	if (cn_wpa_scan_results(ctrl, aps, CN_MAX_APS, &n) < 0) {
		fprintf(stderr, "curvenet: SCAN_RESULTS failed\n");
		cn_wpa_close(ctrl);
		return 1;
	}
	cn_wpa_close(ctrl);

	printf("%-2s %-32s %-4s %-7s %-6s %-10s %s\n",
	       "ST", "SSID", "SIG", "DBM", "FREQ", "SECURITY", "BSSID");
	for (i = 0; i < n; i++) {
		char st[4];
		st[0] = aps[i].connected ? '*' : ' ';
		st[1] = aps[i].saved ? 'S' : ' ';
		st[2] = '\0';
		printf("%-2s %-32s %-4s %4ddBm %4dMHz %-10s %s\n",
		       st, aps[i].ssid, bars_ascii(aps[i].bars),
		       aps[i].signal_dbm, aps[i].freq, aps[i].security, aps[i].bssid);
	}
	return 0;
}

static int cmd_wifi_connect(int argc, char **argv)
{
	const char *ssid = NULL;
	const char *pass = NULL;
	const char *opt_iface = NULL;
	char iface[64], err[256] = "";
	cn_wpa_ctrl_t *ctrl;
	cn_wifi_ap_t aps[CN_MAX_APS];
	size_t n = 0, i;
	const char *sec_hint = NULL;

	for (i = 0; i < (size_t)argc; i++) {
		if (strcmp(argv[i], "--iface") == 0 && i + 1 < (size_t)argc) {
			opt_iface = argv[++i];
		} else if (!ssid) {
			ssid = argv[i];
		} else if (!pass) {
			pass = argv[i];
		}
	}

	if (!ssid) {
		fprintf(stderr, "Usage: curvenet wifi connect <ssid> [passphrase] [--iface <iface>]\n");
		return 2;
	}
	if (resolve_wifi_iface(opt_iface, iface, sizeof(iface)) != 0)
		return 1;

	ctrl = cn_wpa_open(iface);
	if (!ctrl) {
		if (cn_ensure_wpa_supplicant(iface, err, sizeof(err)) < 0) {
			fprintf(stderr, "curvenet: %s\n", err);
			return 1;
		}
		ctrl = cn_wpa_open(iface);
	}
	if (!ctrl) {
		fprintf(stderr, "curvenet: cannot connect to wpa_supplicant on %s\n", iface);
		return 1;
	}

	if (cn_wpa_scan_results(ctrl, aps, CN_MAX_APS, &n) == 0) {
		for (i = 0; i < n; i++) {
			if (strcmp(aps[i].ssid, ssid) == 0) {
				sec_hint = aps[i].security;
				break;
			}
		}
	}

	if (cn_wpa_connect(ctrl, ssid, pass, sec_hint, err, sizeof(err)) < 0) {
		fprintf(stderr, "curvenet: %s\n", err);
		cn_wpa_close(ctrl);
		return 1;
	}
	cn_wpa_close(ctrl);

	if (geteuid() == 0)
		(void)cn_trigger_dhcpcd(iface, err, sizeof(err));

	printf("Connected to '%s' on %s\n", ssid, iface);
	return 0;
}

static int cmd_wifi_disconnect(const char *opt_iface)
{
	char iface[64];
	cn_wpa_ctrl_t *ctrl;

	if (resolve_wifi_iface(opt_iface, iface, sizeof(iface)) != 0)
		return 1;
	ctrl = cn_wpa_open(iface);
	if (!ctrl) {
		fprintf(stderr, "curvenet: wpa_supplicant socket not active for %s\n", iface);
		return 1;
	}
	if (cn_wpa_disconnect(ctrl) < 0) {
		fprintf(stderr, "curvenet: DISCONNECT failed on %s\n", iface);
		cn_wpa_close(ctrl);
		return 1;
	}
	cn_wpa_close(ctrl);
	printf("Disconnected %s\n", iface);
	return 0;
}

static int cmd_wifi_forget(const char *ssid, const char *opt_iface)
{
	char iface[64];
	cn_wpa_ctrl_t *ctrl;
	int removed = 0;

	if (!ssid) {
		fprintf(stderr, "Usage: curvenet wifi forget <ssid> [<iface>]\n");
		return 2;
	}
	if (resolve_wifi_iface(opt_iface, iface, sizeof(iface)) != 0)
		return 1;
	ctrl = cn_wpa_open(iface);
	if (!ctrl) {
		fprintf(stderr, "curvenet: wpa_supplicant socket not active for %s\n", iface);
		return 1;
	}
	if (cn_wpa_forget(ctrl, ssid, &removed) < 0) {
		fprintf(stderr, "curvenet: network '%s' not found\n", ssid);
		cn_wpa_close(ctrl);
		return 1;
	}
	cn_wpa_close(ctrl);
	printf("Forgot '%s' (%d profile%s removed)\n", ssid, removed, removed == 1 ? "" : "s");
	return 0;
}

static int cmd_radio(int argc, char **argv)
{
	int ws = 0, wh = 0, wf = 0, bs = 0, bh = 0, bf = 0;

	if (argc == 0) {
		(void)cn_rfkill_get(CN_RFKILL_WLAN, &ws, &wh, &wf);
		(void)cn_rfkill_get(CN_RFKILL_BLUETOOTH, &bs, &bh, &bf);
		printf("wifi : %s\n", !wf ? "unavailable" : (wh ? "hard-blocked" : (ws ? "off" : "on")));
		printf("bt   : %s\n", !bf ? "unavailable" : (bh ? "hard-blocked" : (bs ? "off" : "on")));
		return 0;
	}

	{
		int type = 0;
		if (strcmp(argv[0], "wifi") == 0 || strcmp(argv[0], "wlan") == 0)
			type = CN_RFKILL_WLAN;
		else if (strcmp(argv[0], "bt") == 0 || strcmp(argv[0], "bluetooth") == 0)
			type = CN_RFKILL_BLUETOOTH;
		else {
			fprintf(stderr, "Usage: curvenet radio [wifi|bt] [on|off]\n");
			return 2;
		}

		if (argc == 1) {
			(void)cn_rfkill_get(type, &ws, &wh, &wf);
			printf("%s\n", !wf ? "unavailable" : (wh ? "hard-blocked" : (ws ? "off" : "on")));
			return 0;
		}

		if (strcmp(argv[1], "on") == 0) {
			if (cn_rfkill_set(type, 0) < 0) {
				fprintf(stderr, "curvenet: failed to enable %s radio\n", argv[0]);
				return 1;
			}
			printf("%s radio: on\n", argv[0]);
			return 0;
		} else if (strcmp(argv[1], "off") == 0) {
			if (cn_rfkill_set(type, 1) < 0) {
				fprintf(stderr, "curvenet: failed to disable %s radio\n", argv[0]);
				return 1;
			}
			printf("%s radio: off\n", argv[0]);
			return 0;
		}
		fprintf(stderr, "Usage: curvenet radio [wifi|bt] [on|off]\n");
		return 2;
	}
}

static int cmd_firewall(int argc, char **argv)
{
	const char *sub = (argc > 0) ? argv[0] : "status";
	char err[256] = "";

	if (strcmp(sub, "status") == 0) {
		cn_fw_status_t st;
		cn_fw_get_status(&st);
		if (!st.installed) {
			printf("Firewall : N/A (nftables not installed)\n");
			printf("Hint     : %s\n", CN_FW_INSTALL_HINT);
			return 0;
		}
		printf("Firewall : %s\n", st.active ? "ON" : "OFF");
		printf("Table    : %s (inet curve_firewall)\n",
		       st.table_loaded ? "loaded" : "not loaded");
		printf("Service  : %s (nftables)\n",
		       st.service_enabled ? "enabled" : "disabled");
		printf("SSH (22) : %s\n",
		       st.ssh_allowed ? "allowed" : "denied");
		printf("Config   : %s\n", st.conf_path);
		return 0;
	}
	if (strcmp(sub, "enable") == 0) {
		if (cn_fw_enable(err, sizeof(err)) != 0) {
			fprintf(stderr, "curvenet: %s\n", err);
			return 1;
		}
		printf("Firewall enabled (inet curve_firewall)\n");
		return 0;
	}
	if (strcmp(sub, "disable") == 0) {
		if (cn_fw_disable(err, sizeof(err)) != 0) {
			fprintf(stderr, "curvenet: %s\n", err);
			return 1;
		}
		printf("Firewall disabled\n");
		return 0;
	}
	if (strcmp(sub, "allow-ssh") == 0) {
		if (cn_fw_allow_ssh(err, sizeof(err)) != 0) {
			fprintf(stderr, "curvenet: %s\n", err);
			return 1;
		}
		printf("Firewall SSH (tcp/22): allowed\n");
		return 0;
	}
	if (strcmp(sub, "deny-ssh") == 0) {
		if (cn_fw_deny_ssh(err, sizeof(err)) != 0) {
			fprintf(stderr, "curvenet: %s\n", err);
			return 1;
		}
		printf("Firewall SSH (tcp/22): denied\n");
		return 0;
	}

	fprintf(stderr,
		"Usage: curvenet firewall [status | enable | disable | allow-ssh | deny-ssh]\n");
	return 2;
}

static int cmd_hostname(int argc, char **argv)
{
	cn_sysinfo_t sys;
	char err[256] = "";
	if (argc == 0) {
		cn_get_sysinfo(&sys);
		printf("%s\n", sys.hostname);
		return 0;
	}
	if (cn_set_hostname(argv[0], err, sizeof(err)) < 0) {
		fprintf(stderr, "curvenet: %s\n", err);
		return 1;
	}
	printf("Hostname set to %s\n", argv[0]);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc < 2)
		return cmd_status();

	if (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
		usage(stdout);
		return 0;
	}
	if (strcmp(argv[1], "-V") == 0 || strcmp(argv[1], "--version") == 0) {
		printf("curvenet %s\n", CURVENET_VERSION);
		return 0;
	}
	if (strcmp(argv[1], "status") == 0)
		return cmd_status();
	if (strcmp(argv[1], "radio") == 0)
		return cmd_radio(argc - 2, argv + 2);
	if (strcmp(argv[1], "firewall") == 0)
		return cmd_firewall(argc - 2, argv + 2);
	if (strcmp(argv[1], "hostname") == 0)
		return cmd_hostname(argc - 2, argv + 2);
	if (strcmp(argv[1], "wifi") == 0) {
		if (argc < 3) {
			usage(stderr);
			return 2;
		}
		if (strcmp(argv[2], "list") == 0)
			return cmd_wifi_list(argc >= 4 ? argv[3] : NULL);
		if (strcmp(argv[2], "connect") == 0)
			return cmd_wifi_connect(argc - 3, argv + 3);
		if (strcmp(argv[2], "disconnect") == 0)
			return cmd_wifi_disconnect(argc >= 4 ? argv[3] : NULL);
		if (strcmp(argv[2], "forget") == 0)
			return cmd_wifi_forget(argc >= 4 ? argv[3] : NULL,
					       argc >= 5 ? argv[4] : NULL);
	}

	usage(stderr);
	return 2;
}
