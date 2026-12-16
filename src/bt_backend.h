/* SPDX-License-Identifier: 0BSD */
/*
 * Copyright (C) 2026 by buhflipexplode <buhflipexplode@proton.me>
 *
 * bt_backend: automatic dual-backend Bluetooth abstraction
 * (Backend 1: pure-core 0BSD kernel AF_BLUETOOTH MGMT;
 *  Backend 2: automatic BlueZ delegation when bluetoothd/bluetoothctl is active).
 */

#ifndef CURVENET_BT_BACKEND_H
#define CURVENET_BT_BACKEND_H

#include "bt_mgmt.h"

typedef enum {
	CN_BT_MODE_NONE = 0,
	CN_BT_MODE_KERNEL,
	CN_BT_MODE_BLUEZ
} cn_bt_mode_t;

typedef struct {
	cn_bt_mode_t mode;
	cn_bt_mgmt_t *mgmt;
	char btctl_path[256];
	uint16_t adapter_index;
	int scanning;
	cn_bt_device_t cached_devs[CN_BT_MAX_DEVICES];
	size_t cached_count;
} cn_bt_ctx_t;

int cn_bt_open(cn_bt_ctx_t *ctx);
void cn_bt_close(cn_bt_ctx_t *ctx);
const char *cn_bt_mode_name(const cn_bt_ctx_t *ctx);

int cn_bt_list_adapters(cn_bt_ctx_t *ctx, cn_bt_adapter_t *out, size_t max,
			size_t *count_out);
int cn_bt_set_power(cn_bt_ctx_t *ctx, int on, char *errbuf, size_t errcap);
int cn_bt_set_pairable(cn_bt_ctx_t *ctx, int on, char *errbuf, size_t errcap);
int cn_bt_set_discoverable(cn_bt_ctx_t *ctx, int on, char *errbuf, size_t errcap);
int cn_bt_scan_start(cn_bt_ctx_t *ctx, char *errbuf, size_t errcap);
int cn_bt_scan_stop(cn_bt_ctx_t *ctx, char *errbuf, size_t errcap);
int cn_bt_scan_for_seconds(cn_bt_ctx_t *ctx, int seconds,
			   cn_bt_device_t *out, size_t max, size_t *count_out,
			   char *errbuf, size_t errcap);
int cn_bt_list_devices(cn_bt_ctx_t *ctx, cn_bt_device_t *out, size_t max,
		       size_t *count_out);
int cn_bt_poll(cn_bt_ctx_t *ctx, int timeout_ms,
	       cn_bt_prompt_cb_t prompt_cb, void *userdata);
int cn_bt_pair(cn_bt_ctx_t *ctx, const char *mac, uint8_t addr_type,
	       cn_bt_prompt_cb_t prompt_cb, void *userdata,
	       char *errbuf, size_t errcap);
int cn_bt_trust(cn_bt_ctx_t *ctx, const char *mac, int on,
		char *errbuf, size_t errcap);
int cn_bt_connect(cn_bt_ctx_t *ctx, const char *mac,
		  char *errbuf, size_t errcap);
int cn_bt_disconnect(cn_bt_ctx_t *ctx, const char *mac,
		     char *errbuf, size_t errcap);
int cn_bt_remove(cn_bt_ctx_t *ctx, const char *mac, uint8_t addr_type,
		 char *errbuf, size_t errcap);

#endif /* CURVENET_BT_BACKEND_H */
