/* SPDX-License-Identifier: 0BSD */
/*
 * Copyright (C) 2026 by buhflipexplode <buhflipexplode@proton.me>
 *
 * tui_common: nmtui-style ncursesw dialog, box, menu, and modal widgets.
 */

#ifndef CURVENET_TUI_COMMON_H
#define CURVENET_TUI_COMMON_H

#include <ncurses.h>
#include <stddef.h>

/* Color pairs modeled after classic nmtui */
#define CP_DESKTOP   1 /* white on blue */
#define CP_DIALOG    2 /* black on white */
#define CP_TITLE     3 /* red/cyan bold on white */
#define CP_HIGHLIGHT 4 /* white on blue/cyan */
#define CP_GOOD      5 /* green on white */
#define CP_WARN      6 /* yellow/red on white */
#define CP_FOOTER    7 /* black on cyan */
#define CP_INPUT     8 /* white on blue */

void tui_init(void);
void tui_shutdown(void);
void tui_draw_backdrop(const char *app_title, const char *footer_help);
WINDOW *tui_make_box(int h, int w, int y, int x, const char *title);
void tui_message_box(const char *title, const char *msg, int is_error);
int tui_confirm_box(const char *title, const char *msg);
int tui_input_box(const char *title, const char *prompt, char *buf,
		  size_t cap, int allow_mask_toggle);

#endif /* CURVENET_TUI_COMMON_H */
