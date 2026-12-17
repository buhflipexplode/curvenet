/* SPDX-License-Identifier: 0BSD */
/*
 * Copyright (C) 2026 by buhflipexplode <buhflipexplode@proton.me>
 *
 * bttui: nmtui/blueman-style ncursesw Bluetooth manager TUI for Curve Linux.
 * Supports pure-core 0BSD kernel AF_BLUETOOTH MGMT + automatic BlueZ delegation.
 */

#define _POSIX_C_SOURCE 200809L

#include "bt_backend.h"
#include "rfkill.h"
#include "tui_common.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BTTUI_VERSION "0.2.0"

static volatile sig_atomic_t g_quit = 0;

static void on_sig(int sig)
{
	(void)sig;
	g_quit = 1;
}

static int tui_bt_prompt_cb(const cn_bt_prompt_t *pr, char *reply,
			    size_t reply_cap, void *userdata)
{
	char msg[256];
	(void)userdata;

	if (pr->kind == CN_BT_PROMPT_CONFIRM_PASSKEY) {
		snprintf(msg, sizeof(msg),
			 "Confirm passkey %06u for device %s?",
			 pr->passkey, pr->addr);
		return tui_confirm_box("Bluetooth Passkey", msg);
	} else if (pr->kind == CN_BT_PROMPT_PIN_CODE) {
		snprintf(msg, sizeof(msg), "Enter PIN code for %s:", pr->addr);
		reply[0] = '\0';
		return tui_input_box("Bluetooth PIN", msg, reply, reply_cap, 1);
	} else if (pr->kind == CN_BT_PROMPT_PASSKEY_NOTIFY) {
		snprintf(msg, sizeof(msg),
			 "Type passkey %06u on device %s and press Enter.",
			 pr->passkey, pr->addr);
		tui_message_box("Bluetooth Passkey", msg, 0);
		return 1;
	}
	return 1;
}

static int device_action_dialog(const cn_bt_device_t *dev)
{
	static const char *actions[6];
	int maxy, maxx, h = 13, w = 48, sel = 0, i, ch;
	WINDOW *win;
	char title[96];

	actions[0] = dev->connected ? "Disconnect" : "Connect";
	actions[1] = "Pair";
	actions[2] = dev->trusted ? "Untrust" : "Trust";
	actions[3] = "Remove / Unpair";
	actions[4] = "Cancel";

	getmaxyx(stdscr, maxy, maxx);
	if (w > maxx - 4) w = maxx - 4;
	if (h > maxy - 2) h = maxy - 2;

	snprintf(title, sizeof(title), "%.36s", dev->name);
	win = tui_make_box(h, w, (maxy - h) / 2, (maxx - w) / 2, title);
	if (!win)
		return -1;

	for (;;) {
		werase(win);
		box(win, 0, 0);
		wattron(win, COLOR_PAIR(CP_TITLE) | A_BOLD);
		mvwprintw(win, 0, 2, " %.*s ", w - 6, title);
		wattroff(win, COLOR_PAIR(CP_TITLE) | A_BOLD);

		mvwprintw(win, 2, 3, "MAC: %s  [%s]", dev->addr,
			  dev->type_tag[0] ? dev->type_tag : "Dev");
		mvwprintw(win, 3, 3, "Status: %s %s %s",
			  dev->paired ? "Paired" : "Unpaired",
			  dev->trusted ? "Trusted" : "",
			  dev->connected ? "Connected" : "");

		for (i = 0; i < 5; i++) {
			if (i == sel)
				wattron(win, COLOR_PAIR(CP_HIGHLIGHT) | A_BOLD);
			mvwhline(win, 5 + i, 3, ' ', w - 6);
			mvwprintw(win, 5 + i, 4, "%s", actions[i]);
			if (i == sel)
				wattroff(win, COLOR_PAIR(CP_HIGHLIGHT) | A_BOLD);
		}
		wrefresh(win);

		ch = wgetch(win);
		if (ch == 27 || ch == 'q' || ch == 'Q') {
			delwin(win);
			return -1;
		} else if (ch == KEY_UP || ch == 'k') {
			sel = (sel + 4) % 5;
		} else if (ch == KEY_DOWN || ch == 'j' || ch == '\t') {
			sel = (sel + 1) % 5;
		} else if (ch == '\n' || ch == '\r' || ch == KEY_ENTER) {
			delwin(win);
			return sel == 4 ? -1 : sel;
		}
	}
}

static void usage(FILE *fp)
{
	fprintf(fp,
		"Usage: bttui\n"
		"       bttui -h | --help | -V | --version\n");
}

int main(int argc, char **argv)
{
	cn_bt_ctx_t ctx;
	cn_bt_adapter_t adapters[CN_BT_MAX_ADAPTERS];
	cn_bt_device_t devs[CN_BT_MAX_DEVICES];
	size_t ad_count = 0, dev_count = 0;
	int ad_sel = 0, sel = 0, scroll = 0;
	int need_refresh = 1;
	char status_msg[160] = "Ready";

	if (argc >= 2) {
		if (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
			usage(stdout);
			return 0;
		}
		if (strcmp(argv[1], "-V") == 0 || strcmp(argv[1], "--version") == 0) {
			printf("bttui %s\n", BTTUI_VERSION);
			return 0;
		}
	}

	signal(SIGINT, on_sig);
	signal(SIGTERM, on_sig);

	(void)cn_bt_open(&ctx);
	tui_init();

	while (!g_quit) {
		int maxy, maxx, bh, bw, by, bx, list_h, i, ch;
		WINDOW *win;
		char err[256] = "";
		const cn_bt_adapter_t *cur_ad = NULL;

		if (need_refresh && ctx.mode != CN_BT_MODE_NONE) {
			ad_count = 0;
			dev_count = 0;
			(void)cn_bt_list_adapters(&ctx, adapters, CN_BT_MAX_ADAPTERS, &ad_count);
			if (ad_sel >= (int)ad_count) ad_sel = 0;
			if (ad_count > 0)
				ctx.adapter_index = adapters[ad_sel].index;
			(void)cn_bt_list_devices(&ctx, devs, CN_BT_MAX_DEVICES, &dev_count);
			if (sel >= (int)dev_count) sel = dev_count > 0 ? (int)dev_count - 1 : 0;
			if (sel < 0) sel = 0;
			need_refresh = 0;
		}

		if (ad_count > 0)
			cur_ad = &adapters[ad_sel];

		getmaxyx(stdscr, maxy, maxx);
		tui_draw_backdrop(
			"Curve Linux Bluetooth TUI (bttui)",
			"p: Power | b: Pairable | v: Discov | s: Scan | Enter: Actions | r: Refresh | Esc/q: Quit");

		bh = maxy - 4;
		bw = maxx - 6;
		if (bh < 14) bh = maxy - 2;
		if (bw < 60) bw = maxx - 2;
		by = (maxy - bh) / 2;
		bx = (maxx - bw) / 2;

		win = tui_make_box(bh, bw, by, bx, "Bluetooth Manager");
		if (!win)
			break;

		/* Adapter header bar */
		if (ctx.mode == CN_BT_MODE_NONE) {
			wattron(win, COLOR_PAIR(CP_WARN) | A_BOLD);
			mvwprintw(win, 1, 2, "Backend: Unavailable (no Bluetooth adapter or kernel AF_BLUETOOTH)");
			wattroff(win, COLOR_PAIR(CP_WARN) | A_BOLD);
		} else if (!cur_ad) {
			mvwprintw(win, 1, 2, "Backend: [%s]  No Bluetooth adapters detected.",
				  cn_bt_mode_name(&ctx));
		} else {
			mvwprintw(win, 1, 2, "Adapter: %s (%s)  Backend: [%s]",
				  cur_ad->hci_name, cur_ad->addr, cn_bt_mode_name(&ctx));
			mvwprintw(win, 2, 2, "Power: [%s]  Pairable: [%s]  Discoverable: [%s]  Scan: [%s]",
				  cur_ad->powered ? "ON " : "OFF",
				  cur_ad->pairable ? "ON " : "OFF",
				  cur_ad->discoverable ? "ON " : "OFF",
				  (ctx.scanning || cur_ad->discovering) ? "ACTIVE" : "IDLE  ");
		}

		mvwhline(win, 3, 2, ACS_HLINE, bw - 4);
		wattron(win, A_BOLD);
		mvwprintw(win, 4, 2, "%-24s %-18s %-7s %-6s %s",
			  "NAME", "MAC", "TYPE", "RSSI", "BADGES");
		wattroff(win, A_BOLD);
		mvwhline(win, 5, 2, ACS_HLINE, bw - 4);

		list_h = bh - 8;
		if (list_h < 1) list_h = 1;
		if (sel < scroll) scroll = sel;
		if (sel >= scroll + list_h) scroll = sel - list_h + 1;

		if (dev_count == 0) {
			mvwprintw(win, 7, 3, "No devices yet. Press 'p' to power on and 's' to scan.");
		} else {
			for (i = 0; i < list_h && (size_t)(scroll + i) < dev_count; i++) {
				const cn_bt_device_t *d = &devs[scroll + i];
				char rssi_s[16] = "-";
				char badges[64] = "";
				if (d->has_rssi)
					snprintf(rssi_s, sizeof(rssi_s), "%4d", d->rssi);
				snprintf(badges, sizeof(badges), "%s%s%s",
					 d->paired ? "[Paired]" : "",
					 d->trusted ? "[Trusted]" : "",
					 d->connected ? "[Connected]" : "");

				if (scroll + i == sel)
					wattron(win, COLOR_PAIR(CP_HIGHLIGHT) | A_BOLD);
				else if (d->connected)
					wattron(win, COLOR_PAIR(CP_GOOD) | A_BOLD);

				mvwhline(win, 6 + i, 2, ' ', bw - 4);
				mvwprintw(win, 6 + i, 2, "%-24.24s %-18.18s [%-5.5s] %-6s %s",
					  d->name, d->addr,
					  d->type_tag[0] ? d->type_tag : "Dev",
					  rssi_s, badges);

				if (scroll + i == sel)
					wattroff(win, COLOR_PAIR(CP_HIGHLIGHT) | A_BOLD);
				else if (d->connected)
					wattroff(win, COLOR_PAIR(CP_GOOD) | A_BOLD);
			}
		}

		mvwprintw(win, bh - 2, 2, "Status: %.*s", bw - 12, status_msg);
		wnoutrefresh(win);
		doupdate();

		/* Non-blocking event poll in kernel scanning mode */
		wtimeout(win, (ctx.mode == CN_BT_MODE_KERNEL && ctx.scanning) ? 250 : -1);
		ch = wgetch(win);
		delwin(win);

		if (ch == ERR) {
			if (cn_bt_poll(&ctx, 50, tui_bt_prompt_cb, NULL) > 0)
				need_refresh = 1;
			continue;
		}
		if (ch == 27 || ch == 'q' || ch == 'Q') {
			break;
		} else if (ch == KEY_RESIZE) {
			continue;
		} else if (ch == KEY_UP || ch == 'k') {
			if (sel > 0) sel--;
		} else if (ch == KEY_DOWN || ch == 'j') {
			if (sel + 1 < (int)dev_count) sel++;
		} else if (ch == 'a' || ch == 'A') {
			if (ad_count > 1) {
				ad_sel = (ad_sel + 1) % (int)ad_count;
				snprintf(status_msg, sizeof(status_msg),
					 "Selected adapter %s", adapters[ad_sel].hci_name);
				need_refresh = 1;
			}
		} else if (ch == 'r' || ch == 'R') {
			snprintf(status_msg, sizeof(status_msg), "Refreshed");
			need_refresh = 1;
		} else if ((ch == 'p' || ch == 'P') && cur_ad) {
			int next_on = !cur_ad->powered;
			if (cn_bt_set_power(&ctx, next_on, err, sizeof(err)) == 0)
				snprintf(status_msg, sizeof(status_msg),
					 "Power set %s", next_on ? "ON" : "OFF");
			else
				tui_message_box("Bluetooth Power", err, 1);
			need_refresh = 1;
		} else if ((ch == 'b' || ch == 'B') && cur_ad) {
			int next_on = !cur_ad->pairable;
			if (cn_bt_set_pairable(&ctx, next_on, err, sizeof(err)) == 0)
				snprintf(status_msg, sizeof(status_msg),
					 "Pairable set %s", next_on ? "ON" : "OFF");
			else
				tui_message_box("Bluetooth Pairable", err, 1);
			need_refresh = 1;
		} else if ((ch == 'v' || ch == 'V') && cur_ad) {
			int next_on = !cur_ad->discoverable;
			if (cn_bt_set_discoverable(&ctx, next_on, err, sizeof(err)) == 0)
				snprintf(status_msg, sizeof(status_msg),
					 "Discoverable set %s", next_on ? "ON" : "OFF");
			else
				tui_message_box("Bluetooth Discoverable", err, 1);
			need_refresh = 1;
		} else if ((ch == 's' || ch == 'S') && ctx.mode != CN_BT_MODE_NONE) {
			if (ctx.scanning) {
				(void)cn_bt_scan_stop(&ctx, err, sizeof(err));
				snprintf(status_msg, sizeof(status_msg), "Scan stopped");
			} else {
				if (cn_bt_scan_start(&ctx, err, sizeof(err)) == 0) {
					if (ctx.mode == CN_BT_MODE_KERNEL) {
						(void)cn_bt_poll(&ctx, 300, tui_bt_prompt_cb, NULL);
						snprintf(status_msg, sizeof(status_msg),
							 "Scanning for devices (press s to stop)...");
					} else {
						snprintf(status_msg, sizeof(status_msg),
							 "Scan pass completed");
					}
				} else {
					tui_message_box("Bluetooth Scan", err, 1);
				}
			}
			need_refresh = 1;
		} else if ((ch == '\n' || ch == '\r' || ch == KEY_ENTER) && dev_count > 0) {
			const cn_bt_device_t *d = &devs[sel];
			int act = device_action_dialog(d);
			int r = 0;
			err[0] = '\0';
			if (act == 0) {
				if (d->connected)
					r = cn_bt_disconnect(&ctx, d->addr, err, sizeof(err));
				else
					r = cn_bt_connect(&ctx, d->addr, err, sizeof(err));
				if (r == 0)
					snprintf(status_msg, sizeof(status_msg), "%s %s",
						 d->connected ? "Disconnected" : "Connected",
						 d->name);
				else
					tui_message_box("Bluetooth", err[0] ? err : "Action failed", 1);
				need_refresh = 1;
			} else if (act == 1) {
				r = cn_bt_pair(&ctx, d->addr, d->addr_type,
					       tui_bt_prompt_cb, NULL, err, sizeof(err));
				if (r == 0)
					snprintf(status_msg, sizeof(status_msg), "Paired %s", d->name);
				else
					tui_message_box("Bluetooth Pair", err[0] ? err : "Pair failed", 1);
				need_refresh = 1;
			} else if (act == 2) {
				r = cn_bt_trust(&ctx, d->addr, !d->trusted, err, sizeof(err));
				if (r == 0)
					snprintf(status_msg, sizeof(status_msg), "%s %s",
						 d->trusted ? "Untrusted" : "Trusted", d->name);
				else
					tui_message_box("Bluetooth Trust", err[0] ? err : "Trust failed", 1);
				need_refresh = 1;
			} else if (act == 3) {
				char q[200];
				snprintf(q, sizeof(q), "Remove/unpair %s (%s)?", d->name, d->addr);
				if (tui_confirm_box("Remove Device", q)) {
					r = cn_bt_remove(&ctx, d->addr, d->addr_type, err, sizeof(err));
					if (r == 0)
						snprintf(status_msg, sizeof(status_msg),
							 "Removed %s", d->name);
					else
						tui_message_box("Remove Failed", err, 1);
					need_refresh = 1;
				}
			}
		}
	}

	if (ctx.scanning) {
		char err[128] = "";
		(void)cn_bt_scan_stop(&ctx, err, sizeof(err));
	}
	cn_bt_close(&ctx);
	tui_shutdown();
	return 0;
}
