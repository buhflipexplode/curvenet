/* SPDX-License-Identifier: 0BSD */
/*
 * Copyright (C) 2026 by buhflipexplode <buhflipexplode@proton.me>
 *
 * netui: nmtui-style ncursesw network manager TUI for Curve Linux.
 */

#define _POSIX_C_SOURCE 200809L

#include "firewall.h"
#include "net_sys.h"
#include "rfkill.h"
#include "tui_common.h"
#include "wpa_ctrl.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define NETUI_VERSION "0.2.0"

static volatile sig_atomic_t g_quit = 0;

static void on_sig(int sig)
{
	(void)sig;
	g_quit = 1;
}

static const char *fw_state_label(const cn_fw_status_t *fw)
{
	if (!fw->installed)
		return "N/A";
	return fw->active ? "ON" : "OFF";
}

static void format_header_with_fw(char *buf, size_t cap, const char *base,
				  const cn_fw_status_t *fw)
{
	if (fw->installed && fw->ssh_allowed)
		snprintf(buf, cap, "%s | Firewall: %s (SSH:ON)",
			 base, fw_state_label(fw));
	else
		snprintf(buf, cap, "%s | Firewall: %s",
			 base, fw_state_label(fw));
}

static void toggle_firewall_modal(void)
{
	cn_fw_status_t fw;
	char err[256] = "";

	cn_fw_get_status(&fw);
	if (!fw.installed) {
		tui_message_box("Firewall (N/A)",
				"nftables is not installed. Run: repoc-extra install nftables",
				1);
		return;
	}
	if (fw.active) {
		if (cn_fw_disable(err, sizeof(err)) == 0)
			tui_message_box("Firewall", "Firewall disabled (inet curve_firewall).", 0);
		else
			tui_message_box("Firewall Error", err[0] ? err : "Failed to disable firewall.", 1);
	} else {
		if (cn_fw_enable(err, sizeof(err)) == 0)
			tui_message_box("Firewall", "Firewall enabled (inet curve_firewall).", 0);
		else
			tui_message_box("Firewall Error", err[0] ? err : "Failed to enable firewall.", 1);
	}
}

static void toggle_ssh_modal(void)
{
	cn_fw_status_t fw;
	char err[256] = "";

	cn_fw_get_status(&fw);
	if (!fw.installed) {
		tui_message_box("Firewall (N/A)",
				"nftables is not installed. Run: repoc-extra install nftables",
				1);
		return;
	}
	if (fw.ssh_allowed) {
		if (cn_fw_deny_ssh(err, sizeof(err)) == 0)
			tui_message_box("Firewall SSH", "Inbound SSH (tcp/22) denied.", 0);
		else
			tui_message_box("Firewall Error", err[0] ? err : "Failed to deny SSH.", 1);
	} else {
		if (cn_fw_allow_ssh(err, sizeof(err)) == 0)
			tui_message_box("Firewall SSH", "Inbound SSH (tcp/22) allowed.", 0);
		else
			tui_message_box("Firewall Error", err[0] ? err : "Failed to allow SSH.", 1);
	}
}

static const char *bars_str(int bars)
{
	switch (bars) {
	case 4: return "####";
	case 3: return "### ";
	case 2: return "##  ";
	case 1: return "#   ";
	default: return "    ";
	}
}

static void screen_wifi(void)
{
	char iface[64] = "";
	char err[256] = "";
	cn_wpa_ctrl_t *ctrl = NULL;
	cn_wifi_ap_t aps[CN_MAX_APS];
	cn_wpa_status_t st;
	size_t count = 0;
	int sel = 0, scroll = 0;
	int ws = 0, wh = 0, wf = 0;
	int need_refresh = 1;

	if (cn_default_wifi_iface(iface, sizeof(iface)) < 0) {
		tui_draw_backdrop("Curve Linux Network TUI (netui)", "Esc/q: Back");
		doupdate();
		tui_message_box("Wi-Fi", "No wireless interface found under /sys/class/net/*/wireless.", 1);
		return;
	}

	ctrl = cn_wpa_open(iface);
	if (!ctrl) {
		if (cn_ensure_wpa_supplicant(iface, err, sizeof(err)) == 0)
			ctrl = cn_wpa_open(iface);
	}

	while (!g_quit) {
		int maxy, maxx, bh, bw, by, bx, list_h, i, ch;
		WINDOW *win;

		if (need_refresh) {
			memset(&st, 0, sizeof(st));
			count = 0;
			(void)cn_rfkill_get(CN_RFKILL_WLAN, &ws, &wh, &wf);
			if (!ctrl)
				ctrl = cn_wpa_open(iface);
			if (ctrl) {
				(void)cn_wpa_scan(ctrl);
				(void)cn_wpa_status(ctrl, &st);
				(void)cn_wpa_scan_results(ctrl, aps, CN_MAX_APS, &count);
			}
			if (sel >= (int)count) sel = count > 0 ? (int)count - 1 : 0;
			if (sel < 0) sel = 0;
			need_refresh = 0;
		}

		getmaxyx(stdscr, maxy, maxx);
		tui_draw_backdrop(
			"Curve Linux Network TUI - Wi-Fi Connections",
			"Up/Down: Select | Enter: Connect | d: Disconnect | f: Forget | r: Rescan | w: Radio | Esc/q: Back");

		bh = maxy - 4;
		bw = maxx - 6;
		if (bh < 12) bh = maxy - 2;
		if (bw < 50) bw = maxx - 2;
		by = (maxy - bh) / 2;
		bx = (maxx - bw) / 2;

		win = tui_make_box(bh, bw, by, bx, "Activate a Wi-Fi Connection");
		if (!win)
			break;

		mvwprintw(win, 1, 2, "Interface: %-12s Radio: %-6s Status: %s%s%s",
			  iface,
			  !wf ? "n/a" : (wh ? "HARD-OFF" : (ws ? "OFF" : "ON")),
			  st.wpa_state[0] ? st.wpa_state : (ctrl ? "IDLE" : "NO-DAEMON"),
			  st.ssid[0] ? " -> " : "",
			  st.ssid);

		wattron(win, A_BOLD);
		mvwprintw(win, 3, 2, "%-2s %-28s %-4s %-7s %-6s %s",
			  "ST", "SSID", "SIG", "DBM", "BAND", "SECURITY");
		wattroff(win, A_BOLD);
		mvwhline(win, 4, 2, ACS_HLINE, bw - 4);

		list_h = bh - 7;
		if (list_h < 1) list_h = 1;
		if (sel < scroll) scroll = sel;
		if (sel >= scroll + list_h) scroll = sel - list_h + 1;

		if (!ctrl) {
			wattron(win, COLOR_PAIR(CP_WARN) | A_BOLD);
			mvwprintw(win, 6, 3, "wpa_supplicant control socket not active for %s.", iface);
			mvwprintw(win, 7, 3, "Run netui as root or start: rsv enable --now wpa_supplicant");
			wattroff(win, COLOR_PAIR(CP_WARN) | A_BOLD);
		} else if (count == 0) {
			mvwprintw(win, 6, 3, "No Wi-Fi networks found. Press 'r' to rescan.");
		} else {
			for (i = 0; i < list_h && (size_t)(scroll + i) < count; i++) {
				const cn_wifi_ap_t *ap = &aps[scroll + i];
				char badge[4];
				const char *band = (ap->freq >= 5900) ? "6G" :
						   (ap->freq >= 4900) ? "5G" : "2.4G";
				badge[0] = ap->connected ? '*' : ' ';
				badge[1] = ap->saved ? 'S' : ' ';
				badge[2] = '\0';

				if (scroll + i == sel)
					wattron(win, COLOR_PAIR(CP_HIGHLIGHT) | A_BOLD);
				else if (ap->connected)
					wattron(win, COLOR_PAIR(CP_GOOD) | A_BOLD);

				mvwhline(win, 5 + i, 2, ' ', bw - 4);
				mvwprintw(win, 5 + i, 2, "%-2s %-28.28s %-4s %4ddBm %-6s %-10s",
					  badge, ap->ssid, bars_str(ap->bars),
					  ap->signal_dbm, band, ap->security);

				if (scroll + i == sel)
					wattroff(win, COLOR_PAIR(CP_HIGHLIGHT) | A_BOLD);
				else if (ap->connected)
					wattroff(win, COLOR_PAIR(CP_GOOD) | A_BOLD);
			}
		}

		mvwprintw(win, bh - 2, 2, "Legend: * Connected   S Saved profile   (%zu networks)", count);
		wnoutrefresh(win);
		doupdate();

		ch = wgetch(win);
		delwin(win);

		if (ch == 27 || ch == 'q' || ch == 'Q') {
			break;
		} else if (ch == KEY_RESIZE) {
			continue;
		} else if (ch == KEY_UP || ch == 'k') {
			if (sel > 0) sel--;
		} else if (ch == KEY_DOWN || ch == 'j') {
			if (sel + 1 < (int)count) sel++;
		} else if (ch == 'r' || ch == 'R') {
			need_refresh = 1;
		} else if (ch == 'w' || ch == 'W') {
			int next_block = ws ? 0 : 1;
			if (cn_rfkill_set(CN_RFKILL_WLAN, next_block) < 0)
				tui_message_box("Wi-Fi Radio", "Failed to toggle Wi-Fi rfkill (need wheel/root).", 1);
			need_refresh = 1;
		} else if ((ch == 'd' || ch == 'D') && ctrl) {
			if (cn_wpa_disconnect(ctrl) == 0)
				tui_message_box("Wi-Fi", "Disconnected from wireless network.", 0);
			else
				tui_message_box("Wi-Fi", "Disconnect failed.", 1);
			need_refresh = 1;
		} else if ((ch == 'f' || ch == 'F') && ctrl && count > 0) {
			const cn_wifi_ap_t *ap = &aps[sel];
			char q[200];
			snprintf(q, sizeof(q), "Forget saved profile for '%s'?", ap->ssid);
			if (tui_confirm_box("Forget Network", q)) {
				int rem = 0;
				if (cn_wpa_forget(ctrl, ap->ssid, &rem) == 0)
					tui_message_box("Wi-Fi", "Saved network removed.", 0);
				else
					tui_message_box("Wi-Fi", "No saved profile found for that SSID.", 1);
				need_refresh = 1;
			}
		} else if ((ch == '\n' || ch == '\r' || ch == KEY_ENTER) && ctrl && count > 0) {
			const cn_wifi_ap_t *ap = &aps[sel];
			char pass[128] = "";
			int proceed = 1;

			if (!ap->saved && strcmp(ap->security, "Open") != 0 &&
			    strcmp(ap->security, "OWE") != 0) {
				char prompt[192];
				snprintf(prompt, sizeof(prompt), "Passphrase for %s (%s):",
					 ap->ssid, ap->security);
				proceed = tui_input_box("Wi-Fi Authentication", prompt,
							pass, sizeof(pass), 1);
			}
			if (proceed) {
				err[0] = '\0';
				if (cn_wpa_connect(ctrl, ap->ssid,
						   pass[0] ? pass : NULL,
						   ap->security, err, sizeof(err)) == 0) {
					char okmsg[200];
					if (geteuid() == 0)
						(void)cn_trigger_dhcpcd(iface, err, sizeof(err));
					snprintf(okmsg, sizeof(okmsg),
						 "Association requested for '%s' (%s).",
						 ap->ssid, ap->security);
					tui_message_box("Wi-Fi Connected", okmsg, 0);
				} else {
					tui_message_box("Connection Failed",
							err[0] ? err : "Failed to connect.", 1);
				}
				need_refresh = 1;
			}
		}
	}

	if (ctrl)
		cn_wpa_close(ctrl);
}

static void screen_interfaces(void)
{
	cn_iface_t ifaces[CN_MAX_IFACES];
	cn_sysinfo_t sys;
	cn_fw_status_t fw;
	size_t count = 0;
	int sel = 0;
	int ws = 0, wh = 0, wf = 0;
	int need_refresh = 1;

	while (!g_quit) {
		int maxy, maxx, bh, bw, by, bx, ch;
		char hdr[128];
		size_t i;
		WINDOW *win;

		if (need_refresh) {
			count = cn_list_ifaces(ifaces, CN_MAX_IFACES);
			cn_get_sysinfo(&sys);
			cn_fw_get_status(&fw);
			(void)cn_rfkill_get(CN_RFKILL_WLAN, &ws, &wh, &wf);
			if (sel >= (int)count) sel = count > 0 ? (int)count - 1 : 0;
			need_refresh = 0;
		}

		getmaxyx(stdscr, maxy, maxx);
		format_header_with_fw(hdr, sizeof(hdr), "netui - Interfaces & Status", &fw);
		tui_draw_backdrop(
			hdr,
			"d: DHCP | t: Radio | f: Firewall | S: SSH | r: Refresh | Esc/q: Back");

		bh = maxy - 4;
		bw = maxx - 6;
		if (bh < 14) bh = maxy - 2;
		if (bw < 56) bw = maxx - 2;
		by = (maxy - bh) / 2;
		bx = (maxx - bw) / 2;

		win = tui_make_box(bh, bw, by, bx, "Network Interfaces & System Status");
		if (!win)
			break;

		mvwprintw(win, 1, 2, "Hostname: %-16.16s  Wi-Fi: %-5s  Firewall: %-3s (SSH:%s)",
			  sys.hostname,
			  !wf ? "n/a" : (wh ? "HARD" : (ws ? "OFF" : "ON")),
			  fw_state_label(&fw),
			  !fw.installed ? "n/a" : (fw.ssh_allowed ? "ON" : "OFF"));
		mvwprintw(win, 2, 2, "Gateway : %-20s  DNS: %s%s%s",
			  sys.gateway[0] ? sys.gateway : "(none)",
			  sys.dns_count > 0 ? sys.dns[0] : "(none)",
			  sys.dns_count > 1 ? ", " : "",
			  sys.dns_count > 1 ? sys.dns[1] : "");

		wattron(win, A_BOLD);
		mvwprintw(win, 4, 2, "%-12s %-5s %-8s %-17s %-16s %s",
			  "IFACE", "TYPE", "STATE", "MAC", "IPV4", "IPV6");
		wattroff(win, A_BOLD);
		mvwhline(win, 5, 2, ACS_HLINE, bw - 4);

		for (i = 0; i < count && (int)i < bh - 8; i++) {
			const cn_iface_t *it = &ifaces[i];
			if ((int)i == sel)
				wattron(win, COLOR_PAIR(CP_HIGHLIGHT) | A_BOLD);
			else if (strcmp(it->operstate, "up") == 0)
				wattron(win, COLOR_PAIR(CP_GOOD));

			mvwhline(win, 6 + (int)i, 2, ' ', bw - 4);
			mvwprintw(win, 6 + (int)i, 2, "%-12.12s %-5s %-8.8s %-17.17s %-16.16s %.20s",
				  it->name,
				  it->is_loopback ? "loop" : (it->is_wifi ? "wifi" : "eth"),
				  it->operstate,
				  it->mac,
				  it->ipv4[0] ? it->ipv4 : "-",
				  it->ipv6[0] ? it->ipv6 : "-");

			if ((int)i == sel)
				wattroff(win, COLOR_PAIR(CP_HIGHLIGHT) | A_BOLD);
			else if (strcmp(it->operstate, "up") == 0)
				wattroff(win, COLOR_PAIR(CP_GOOD));
		}

		wnoutrefresh(win);
		doupdate();

		ch = wgetch(win);
		delwin(win);

		if (ch == 27 || ch == 'q' || ch == 'Q') {
			break;
		} else if (ch == KEY_UP || ch == 'k') {
			if (sel > 0) sel--;
		} else if (ch == KEY_DOWN || ch == 'j') {
			if (sel + 1 < (int)count) sel++;
		} else if (ch == 'r' || ch == 'R') {
			need_refresh = 1;
		} else if (ch == 't' || ch == 'T') {
			if (cn_rfkill_set(CN_RFKILL_WLAN, ws ? 0 : 1) < 0)
				tui_message_box("Wi-Fi Radio", "Failed to toggle rfkill.", 1);
			need_refresh = 1;
		} else if (ch == 'f' || ch == 'F') {
			toggle_firewall_modal();
			need_refresh = 1;
		} else if (ch == 'S') {
			toggle_ssh_modal();
			need_refresh = 1;
		} else if ((ch == 'd' || ch == 'D') && count > 0) {
			char err[256] = "";
			if (cn_trigger_dhcpcd(ifaces[sel].name, err, sizeof(err)) == 0)
				tui_message_box("DHCP Renew", "Triggered dhcpcd renew/rebind.", 0);
			else
				tui_message_box("DHCP Renew", err, 1);
			need_refresh = 1;
		}
	}
}

static void screen_hostname(void)
{
	cn_sysinfo_t sys;
	char host[128];
	char err[256] = "";

	cn_get_sysinfo(&sys);
	snprintf(host, sizeof(host), "%s", sys.hostname);

	tui_draw_backdrop("Curve Linux Network TUI - System Hostname",
			  "Enter: Save | Tab: Move | Esc: Cancel");
	doupdate();

	if (tui_input_box("Set System Hostname", "Hostname:", host, sizeof(host), 0)) {
		if (cn_set_hostname(host, err, sizeof(err)) == 0) {
			char msg[192];
			snprintf(msg, sizeof(msg), "Hostname updated to '%s'.", host);
			tui_message_box("Hostname", msg, 0);
		} else {
			tui_message_box("Hostname Error", err, 1);
		}
	}
}

static void screen_firewall(void)
{
	int sel = 0;

	while (!g_quit) {
		cn_fw_status_t fw;
		int maxy, maxx, h = 15, w = 62, ch;
		char hdr[128];
		const char *items[3];
		WINDOW *win;
		int i;

		cn_fw_get_status(&fw);
		items[0] = fw.active ? "Disable firewall (nftables)" : "Enable firewall (nftables)";
		items[1] = fw.ssh_allowed ? "Deny inbound SSH (tcp/22)" : "Allow inbound SSH (tcp/22)";
		items[2] = "Back";

		getmaxyx(stdscr, maxy, maxx);
		if (w > maxx - 4) w = maxx - 4;
		if (h > maxy - 2) h = maxy - 2;

		format_header_with_fw(hdr, sizeof(hdr), "netui - Host Firewall", &fw);
		tui_draw_backdrop(
			hdr,
			"Up/Down: Select | Enter: Run | f: Toggle Firewall | S: Toggle SSH | Esc/q: Back");

		win = tui_make_box(h, w, (maxy - h) / 2, (maxx - w) / 2, "Firewall & SSH (nftables)");
		if (!win)
			break;

		if (!fw.installed) {
			wattron(win, COLOR_PAIR(CP_WARN) | A_BOLD);
			mvwprintw(win, 2, 3, "Status : N/A (nftables not installed)");
			wattroff(win, COLOR_PAIR(CP_WARN) | A_BOLD);
			mvwprintw(win, 3, 3, "Hint   : repoc-extra install nftables");
		} else {
			mvwprintw(win, 2, 3, "Status : %-4s  (table=%s, rsv=%s)",
				  fw.active ? "ON" : "OFF",
				  fw.table_loaded ? "loaded" : "unloaded",
				  fw.service_enabled ? "enabled" : "disabled");
			mvwprintw(win, 3, 3, "SSH 22 : %-7s  Config: %.*s",
				  fw.ssh_allowed ? "allowed" : "denied",
				  w > 36 ? w - 34 : 10, fw.conf_path);
		}
		mvwhline(win, 5, 2, ACS_HLINE, w - 4);

		for (i = 0; i < 3; i++) {
			if (i == sel)
				wattron(win, COLOR_PAIR(CP_HIGHLIGHT) | A_BOLD);
			mvwhline(win, 7 + i, 3, ' ', w - 6);
			mvwprintw(win, 7 + i, 4, "%s", items[i]);
			if (i == sel)
				wattroff(win, COLOR_PAIR(CP_HIGHLIGHT) | A_BOLD);
		}

		wnoutrefresh(win);
		doupdate();

		ch = wgetch(win);
		delwin(win);

		if (ch == 27 || ch == 'q' || ch == 'Q') {
			break;
		} else if (ch == KEY_UP || ch == 'k') {
			sel = (sel + 2) % 3;
		} else if (ch == KEY_DOWN || ch == 'j' || ch == '\t') {
			sel = (sel + 1) % 3;
		} else if (ch == 'f' || ch == 'F') {
			toggle_firewall_modal();
		} else if (ch == 'S') {
			toggle_ssh_modal();
		} else if (ch == '\n' || ch == '\r' || ch == KEY_ENTER) {
			if (sel == 0)
				toggle_firewall_modal();
			else if (sel == 1)
				toggle_ssh_modal();
			else
				break;
		}
	}
}

static void usage(FILE *fp)
{
	fprintf(fp,
		"Usage: netui [connect | status | hostname | firewall]\n"
		"       netui -h | --help | -V | --version\n");
}

int main(int argc, char **argv)
{
	static const char *const menu_items[] = {
		"Activate a Wi-Fi connection",
		"Interfaces & IP status",
		"Set system hostname",
		"Firewall & SSH settings",
		"Quit"
	};
	int sel = 0;

	if (argc >= 2) {
		if (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
			usage(stdout);
			return 0;
		}
		if (strcmp(argv[1], "-V") == 0 || strcmp(argv[1], "--version") == 0) {
			printf("netui %s\n", NETUI_VERSION);
			return 0;
		}
	}

	signal(SIGINT, on_sig);
	signal(SIGTERM, on_sig);
	tui_init();

	if (argc >= 2) {
		if (strcmp(argv[1], "connect") == 0) {
			screen_wifi();
			tui_shutdown();
			return 0;
		} else if (strcmp(argv[1], "status") == 0) {
			screen_interfaces();
			tui_shutdown();
			return 0;
		} else if (strcmp(argv[1], "hostname") == 0) {
			screen_hostname();
			tui_shutdown();
			return 0;
		} else if (strcmp(argv[1], "firewall") == 0) {
			screen_firewall();
			tui_shutdown();
			return 0;
		}
	}

	while (!g_quit) {
		cn_fw_status_t fw;
		char hdr[128];
		int maxy, maxx, h = 14, w = 54, i, ch;
		WINDOW *win;

		cn_fw_get_status(&fw);
		getmaxyx(stdscr, maxy, maxx);
		if (w > maxx - 4) w = maxx - 4;
		if (h > maxy - 2) h = maxy - 2;

		format_header_with_fw(hdr, sizeof(hdr),
				      "Curve Linux Network TUI (netui)", &fw);
		tui_draw_backdrop(
			hdr,
			"Enter: Select | f: Firewall | S: SSH | Esc/q: Quit");

		win = tui_make_box(h, w, (maxy - h) / 2, (maxx - w) / 2, "netui");
		if (!win)
			break;

		mvwprintw(win, 2, 3, "Please select an option:");
		for (i = 0; i < 5; i++) {
			if (i == sel)
				wattron(win, COLOR_PAIR(CP_HIGHLIGHT) | A_BOLD);
			mvwhline(win, 4 + i, 3, ' ', w - 6);
			mvwprintw(win, 4 + i, 4, "%s", menu_items[i]);
			if (i == sel)
				wattroff(win, COLOR_PAIR(CP_HIGHLIGHT) | A_BOLD);
		}
		mvwprintw(win, h - 2, 3, "Firewall: %-3s  SSH: %-3s  (f/S to toggle)",
			  fw_state_label(&fw),
			  !fw.installed ? "n/a" : (fw.ssh_allowed ? "ON" : "OFF"));
		wnoutrefresh(win);
		doupdate();

		ch = wgetch(win);
		delwin(win);

		if (ch == 27 || ch == 'q' || ch == 'Q') {
			break;
		} else if (ch == KEY_UP || ch == 'k') {
			sel = (sel + 4) % 5;
		} else if (ch == KEY_DOWN || ch == 'j' || ch == '\t') {
			sel = (sel + 1) % 5;
		} else if (ch == 'f' || ch == 'F') {
			toggle_firewall_modal();
		} else if (ch == 'S') {
			toggle_ssh_modal();
		} else if (ch == '\n' || ch == '\r' || ch == KEY_ENTER) {
			if (sel == 0)
				screen_wifi();
			else if (sel == 1)
				screen_interfaces();
			else if (sel == 2)
				screen_hostname();
			else if (sel == 3)
				screen_firewall();
			else
				break;
		}
	}

	tui_shutdown();
	return 0;
}
