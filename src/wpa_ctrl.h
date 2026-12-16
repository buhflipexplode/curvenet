/* SPDX-License-Identifier: 0BSD */
/*
 * Copyright (C) 2026 by buhflipexplode <buhflipexplode@proton.me>
 *
 * wpa_ctrl: clean-room 0BSD UNIX datagram control client for wpa_supplicant.
 */

#ifndef CURVENET_WPA_CTRL_H
#define CURVENET_WPA_CTRL_H

#include <stddef.h>

#define CN_MAX_APS     128
#define CN_MAX_SAVED   64

typedef struct cn_wpa_ctrl cn_wpa_ctrl_t;

typedef struct {
	char wpa_state[64];
	char ssid[128];
	char bssid[32];
	char key_mgmt[64];
	char ip_address[64];
	int freq;
	int id;
} cn_wpa_status_t;

typedef struct {
	char bssid[32];
	int freq;
	int signal_dbm;
	int bars;
	char security[32];
	char flags[128];
	char ssid[128];
	int connected;
	int saved;
} cn_wifi_ap_t;

typedef struct {
	int id;
	char ssid[128];
	char bssid[32];
	char flags[64];
} cn_wifi_saved_t;

cn_wpa_ctrl_t *cn_wpa_open(const char *iface);
void cn_wpa_close(cn_wpa_ctrl_t *ctrl);
int cn_wpa_request(cn_wpa_ctrl_t *ctrl, const char *cmd, char *reply,
		   size_t reply_cap, int timeout_ms);

int cn_wpa_status(cn_wpa_ctrl_t *ctrl, cn_wpa_status_t *st);
int cn_wpa_scan(cn_wpa_ctrl_t *ctrl);
int cn_wpa_scan_results(cn_wpa_ctrl_t *ctrl, cn_wifi_ap_t *out, size_t max,
			size_t *count_out);
int cn_wpa_list_networks(cn_wpa_ctrl_t *ctrl, cn_wifi_saved_t *out, size_t max,
			 size_t *count_out);
int cn_wpa_connect(cn_wpa_ctrl_t *ctrl, const char *ssid,
		   const char *passphrase, const char *security_hint,
		   char *errbuf, size_t errcap);
int cn_wpa_disconnect(cn_wpa_ctrl_t *ctrl);
int cn_wpa_forget(cn_wpa_ctrl_t *ctrl, const char *ssid, int *removed_out);
int cn_wpa_signal_bars(int dbm);
void cn_wpa_classify_security(const char *flags, char *out, size_t cap);

#endif /* CURVENET_WPA_CTRL_H */
