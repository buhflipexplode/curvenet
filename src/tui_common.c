/* SPDX-License-Identifier: 0BSD */
/*
 * Copyright (C) 2026 by buhflipexplode <buhflipexplode@proton.me>
 *
 * tui_common: nmtui-style ncursesw color boxes and modal dialogs.
 */

#define _POSIX_C_SOURCE 200809L

#include "tui_common.h"

#include <ctype.h>
#include <locale.h>
#include <string.h>

void tui_init(void)
{
	setlocale(LC_ALL, "");
	initscr();
	cbreak();
	noecho();
	keypad(stdscr, TRUE);
	curs_set(0);
	set_escdelay(25);

	if (has_colors()) {
		start_color();
		if (COLORS >= 256) {
			/* Curve Linux #EA8383 rose (xterm 210) + warm charcoal (233) */
			init_pair(CP_DESKTOP,   255, 233);
			init_pair(CP_DIALOG,    COLOR_BLACK, COLOR_WHITE);
			init_pair(CP_TITLE,     210, COLOR_WHITE);
			init_pair(CP_HIGHLIGHT, COLOR_BLACK, 210);
			init_pair(CP_GOOD,      COLOR_GREEN, COLOR_WHITE);
			init_pair(CP_WARN,      COLOR_RED,   COLOR_WHITE);
			init_pair(CP_FOOTER,    COLOR_BLACK, 210);
			init_pair(CP_INPUT,     COLOR_WHITE, 52);
		} else {
			/* 8-color Linux TTY fallback: warm red/rose + charcoal, zero blue */
			init_pair(CP_DESKTOP,   COLOR_WHITE, COLOR_BLACK);
			init_pair(CP_DIALOG,    COLOR_BLACK, COLOR_WHITE);
			init_pair(CP_TITLE,     COLOR_RED,   COLOR_WHITE);
			init_pair(CP_HIGHLIGHT, COLOR_WHITE, COLOR_RED);
			init_pair(CP_GOOD,      COLOR_GREEN, COLOR_WHITE);
			init_pair(CP_WARN,      COLOR_RED,   COLOR_WHITE);
			init_pair(CP_FOOTER,    COLOR_WHITE, COLOR_RED);
			init_pair(CP_INPUT,     COLOR_WHITE, COLOR_RED);
		}
	}
}

void tui_shutdown(void)
{
	if (!isendwin())
		endwin();
}

void tui_draw_backdrop(const char *app_title, const char *footer_help)
{
	int maxy, maxx;
	getmaxyx(stdscr, maxy, maxx);

	wbkgd(stdscr, COLOR_PAIR(CP_DESKTOP));
	erase();

	/* Top title bar */
	attron(COLOR_PAIR(CP_FOOTER) | A_BOLD);
	mvhline(0, 0, ' ', maxx);
	mvprintw(0, 2, "%.*s", maxx > 4 ? maxx - 4 : 0, app_title ? app_title : "");
	attroff(COLOR_PAIR(CP_FOOTER) | A_BOLD);

	/* Bottom keybinding bar */
	if (maxy > 1) {
		attron(COLOR_PAIR(CP_FOOTER));
		mvhline(maxy - 1, 0, ' ', maxx);
		mvprintw(maxy - 1, 2, "%.*s", maxx > 4 ? maxx - 4 : 0,
			 footer_help ? footer_help : "");
		attroff(COLOR_PAIR(CP_FOOTER));
	}
	wnoutrefresh(stdscr);
}

WINDOW *tui_make_box(int h, int w, int y, int x, const char *title)
{
	WINDOW *win = newwin(h, w, y, x);
	if (!win)
		return NULL;
	keypad(win, TRUE);
	wbkgd(win, COLOR_PAIR(CP_DIALOG));
	werase(win);
	box(win, 0, 0);
	if (title && *title && w > 6) {
		int tlen = (int)strlen(title);
		int tx = (w - tlen - 2) / 2;
		if (tx < 2) tx = 2;
		wattron(win, COLOR_PAIR(CP_TITLE) | A_BOLD);
		mvwprintw(win, 0, tx, " %.*s ", w - 6, title);
		wattroff(win, COLOR_PAIR(CP_TITLE) | A_BOLD);
	}
	return win;
}

void tui_message_box(const char *title, const char *msg, int is_error)
{
	int maxy, maxx, h = 9, w = 62;
	WINDOW *win;
	int ch;

	getmaxyx(stdscr, maxy, maxx);
	if (w > maxx - 4) w = maxx - 4;
	if (w < 30) w = 30;
	if (h > maxy - 2) h = maxy - 2;

	win = tui_make_box(h, w, (maxy - h) / 2, (maxx - w) / 2, title);
	if (!win)
		return;

	wattron(win, COLOR_PAIR(is_error ? CP_WARN : CP_DIALOG) | (is_error ? A_BOLD : 0));
	mvwprintw(win, 2, 3, "%.*s", w - 6, msg ? msg : "");
	if (msg && (int)strlen(msg) > w - 6 && h > 6)
		mvwprintw(win, 3, 3, "%.*s", w - 6, msg + (w - 6));
	wattroff(win, COLOR_PAIR(is_error ? CP_WARN : CP_DIALOG) | (is_error ? A_BOLD : 0));

	wattron(win, COLOR_PAIR(CP_HIGHLIGHT) | A_BOLD);
	mvwprintw(win, h - 3, (w - 8) / 2, " < OK > ");
	wattroff(win, COLOR_PAIR(CP_HIGHLIGHT) | A_BOLD);
	wrefresh(win);

	for (;;) {
		ch = wgetch(win);
		if (ch == '\n' || ch == '\r' || ch == KEY_ENTER ||
		    ch == ' ' || ch == 27 || ch == 'q' || ch == 'Q')
			break;
	}
	delwin(win);
}

int tui_confirm_box(const char *title, const char *msg)
{
	int maxy, maxx, h = 9, w = 62;
	WINDOW *win;
	int sel = 0; /* 0 = Yes, 1 = No */

	getmaxyx(stdscr, maxy, maxx);
	if (w > maxx - 4) w = maxx - 4;
	if (w < 34) w = 34;
	if (h > maxy - 2) h = maxy - 2;

	win = tui_make_box(h, w, (maxy - h) / 2, (maxx - w) / 2, title);
	if (!win)
		return 0;

	for (;;) {
		int ch;
		werase(win);
		box(win, 0, 0);
		if (title && *title) {
			wattron(win, COLOR_PAIR(CP_TITLE) | A_BOLD);
			mvwprintw(win, 0, 2, " %.*s ", w - 6, title);
			wattroff(win, COLOR_PAIR(CP_TITLE) | A_BOLD);
		}
		mvwprintw(win, 2, 3, "%.*s", w - 6, msg ? msg : "");
		if (msg && (int)strlen(msg) > w - 6 && h > 6)
			mvwprintw(win, 3, 3, "%.*s", w - 6, msg + (w - 6));

		if (sel == 0) wattron(win, COLOR_PAIR(CP_HIGHLIGHT) | A_BOLD);
		mvwprintw(win, h - 3, w / 2 - 12, " < Yes > ");
		if (sel == 0) wattroff(win, COLOR_PAIR(CP_HIGHLIGHT) | A_BOLD);

		if (sel == 1) wattron(win, COLOR_PAIR(CP_HIGHLIGHT) | A_BOLD);
		mvwprintw(win, h - 3, w / 2 + 3, " < No > ");
		if (sel == 1) wattroff(win, COLOR_PAIR(CP_HIGHLIGHT) | A_BOLD);

		wrefresh(win);
		ch = wgetch(win);
		if (ch == KEY_LEFT || ch == KEY_RIGHT || ch == '\t' || ch == 'h' || ch == 'l') {
			sel = 1 - sel;
		} else if (ch == 'y' || ch == 'Y') {
			delwin(win);
			return 1;
		} else if (ch == 'n' || ch == 'N' || ch == 27 || ch == 'q') {
			delwin(win);
			return 0;
		} else if (ch == '\n' || ch == '\r' || ch == KEY_ENTER) {
			delwin(win);
			return sel == 0 ? 1 : 0;
		}
	}
}

int tui_input_box(const char *title, const char *prompt, char *buf,
		  size_t cap, int allow_mask_toggle)
{
	int maxy, maxx, h = allow_mask_toggle ? 12 : 10, w = 64;
	WINDOW *win;
	size_t len = strlen(buf);
	int show_plain = !allow_mask_toggle;
	int focus = 0; /* 0=input, 1=toggle(if allow_mask_toggle), 2=OK, 3=Cancel */

	getmaxyx(stdscr, maxy, maxx);
	if (w > maxx - 4) w = maxx - 4;
	if (w < 38) w = 38;
	if (h > maxy - 2) h = maxy - 2;

	win = tui_make_box(h, w, (maxy - h) / 2, (maxx - w) / 2, title);
	if (!win)
		return 0;

	for (;;) {
		int ch;
		int field_w = w - 8;
		int y_btn = h - 3;
		size_t start = 0, i;

		werase(win);
		box(win, 0, 0);
		if (title && *title) {
			wattron(win, COLOR_PAIR(CP_TITLE) | A_BOLD);
			mvwprintw(win, 0, 2, " %.*s ", w - 6, title);
			wattroff(win, COLOR_PAIR(CP_TITLE) | A_BOLD);
		}
		mvwprintw(win, 2, 3, "%.*s", w - 6, prompt ? prompt : "");

		/* Input field */
		wattron(win, COLOR_PAIR(CP_INPUT) | (focus == 0 ? A_BOLD : 0));
		mvwhline(win, 4, 4, ' ', field_w);
		if ((int)len >= field_w)
			start = len - (size_t)field_w + 1U;
		for (i = start; i < len && (int)(i - start) < field_w; i++) {
			mvwaddch(win, 4, 4 + (int)(i - start),
				 show_plain ? (unsigned char)buf[i] : '*');
		}
		wattroff(win, COLOR_PAIR(CP_INPUT) | (focus == 0 ? A_BOLD : 0));

		if (allow_mask_toggle) {
			if (focus == 1) wattron(win, COLOR_PAIR(CP_HIGHLIGHT) | A_BOLD);
			mvwprintw(win, 6, 4, "[%c] Show password", show_plain ? 'X' : ' ');
			if (focus == 1) wattroff(win, COLOR_PAIR(CP_HIGHLIGHT) | A_BOLD);
		}

		if (focus == 2) wattron(win, COLOR_PAIR(CP_HIGHLIGHT) | A_BOLD);
		mvwprintw(win, y_btn, w / 2 - 13, " < OK > ");
		if (focus == 2) wattroff(win, COLOR_PAIR(CP_HIGHLIGHT) | A_BOLD);

		if (focus == 3) wattron(win, COLOR_PAIR(CP_HIGHLIGHT) | A_BOLD);
		mvwprintw(win, y_btn, w / 2 + 3, " < Cancel > ");
		if (focus == 3) wattroff(win, COLOR_PAIR(CP_HIGHLIGHT) | A_BOLD);

		curs_set(focus == 0 ? 1 : 0);
		if (focus == 0)
			wmove(win, 4, 4 + (int)(len - start));
		wrefresh(win);

		ch = wgetch(win);
		if (ch == 27) {
			curs_set(0);
			delwin(win);
			return 0;
		} else if (ch == '\t' || ch == KEY_DOWN) {
			focus++;
			if (!allow_mask_toggle && focus == 1) focus = 2;
			if (focus > 3) focus = 0;
		} else if (ch == KEY_BTAB || ch == KEY_UP) {
			focus--;
			if (!allow_mask_toggle && focus == 1) focus = 0;
			if (focus < 0) focus = 3;
		} else if (ch == KEY_LEFT && focus >= 2) {
			focus = (focus == 2) ? 3 : 2;
		} else if (ch == KEY_RIGHT && focus >= 2) {
			focus = (focus == 2) ? 3 : 2;
		} else if (ch == '\n' || ch == '\r' || ch == KEY_ENTER) {
			if (focus == 1 && allow_mask_toggle) {
				show_plain = !show_plain;
			} else if (focus == 3) {
				curs_set(0);
				delwin(win);
				return 0;
			} else {
				curs_set(0);
				delwin(win);
				return 1;
			}
		} else if (focus == 1 && allow_mask_toggle && ch == ' ') {
			show_plain = !show_plain;
		} else if (focus == 0) {
			if (ch == KEY_BACKSPACE || ch == 127 || ch == 8) {
				if (len > 0)
					buf[--len] = '\0';
			} else if (ch == 21) { /* Ctrl-U clear */
				len = 0;
				buf[0] = '\0';
			} else if (ch >= 32 && ch < 127 && len + 1U < cap) {
				buf[len++] = (char)ch;
				buf[len] = '\0';
			}
		}
	}
}
