/* SPDX-License-Identifier: 0BSD */
/*
 * Copyright (C) 2026 by buhflipexplode <buhflipexplode@proton.me>
 *
 * bt_mgmt: clean-room 0BSD Linux AF_BLUETOOTH HCI Management & L2CAP/HIDP backend.
 * Zero GPL BlueZ headers or libraries.
 */

#ifndef CURVENET_BT_MGMT_H
#define CURVENET_BT_MGMT_H

#include <stddef.h>
#include <stdint.h>

/* Linux kernel AF_BLUETOOTH socket constants */
#ifndef AF_BLUETOOTH
#define AF_BLUETOOTH 31
#endif

#define CN_BTPROTO_L2CAP       0
#define CN_BTPROTO_HCI         1
#define CN_BTPROTO_HIDP        6
#define CN_HCI_DEV_NONE        0xffffU
#define CN_HCI_CHANNEL_CONTROL 3U

/* Linux kernel Bluetooth Management API opcodes */
#define CN_MGMT_OP_READ_VERSION          0x0001U
#define CN_MGMT_OP_READ_INDEX_LIST       0x0003U
#define CN_MGMT_OP_READ_INFO             0x0004U
#define CN_MGMT_OP_SET_POWERED           0x0005U
#define CN_MGMT_OP_SET_DISCOVERABLE      0x0006U
#define CN_MGMT_OP_SET_CONNECTABLE       0x0007U
#define CN_MGMT_OP_SET_BONDABLE          0x0009U
#define CN_MGMT_OP_SET_SSP               0x000BU
#define CN_MGMT_OP_SET_LE                0x000DU
#define CN_MGMT_OP_PIN_CODE_REPLY        0x0016U
#define CN_MGMT_OP_PIN_CODE_NEG_REPLY    0x0017U
#define CN_MGMT_OP_PAIR_DEVICE           0x0019U
#define CN_MGMT_OP_UNPAIR_DEVICE         0x001BU
#define CN_MGMT_OP_USER_CONFIRM_REPLY    0x001CU
#define CN_MGMT_OP_USER_CONFIRM_NEG_REPLY 0x001DU
#define CN_MGMT_OP_START_DISCOVERY       0x0023U
#define CN_MGMT_OP_STOP_DISCOVERY        0x0024U

/* Linux kernel Bluetooth Management API events */
#define CN_MGMT_EV_CMD_COMPLETE          0x0001U
#define CN_MGMT_EV_CMD_STATUS            0x0002U
#define CN_MGMT_EV_PIN_CODE_REQUEST      0x000DU
#define CN_MGMT_EV_USER_CONFIRM_REQUEST  0x000FU
#define CN_MGMT_EV_DEVICE_FOUND          0x0012U
#define CN_MGMT_EV_DISCOVERING           0x0013U
#define CN_MGMT_EV_PASSKEY_NOTIFY        0x0017U

/* Current/supported controller settings bitmask */
#define CN_MGMT_SETTING_POWERED          (1U << 0)
#define CN_MGMT_SETTING_CONNECTABLE      (1U << 1)
#define CN_MGMT_SETTING_DISCOVERABLE     (1U << 3)
#define CN_MGMT_SETTING_BONDABLE         (1U << 4)
#define CN_MGMT_SETTING_SSP              (1U << 6)
#define CN_MGMT_SETTING_BREDR            (1U << 7)
#define CN_MGMT_SETTING_LE               (1U << 9)

/* Address types */
#define CN_BDADDR_BREDR     0U
#define CN_BDADDR_LE_PUBLIC 1U
#define CN_BDADDR_LE_RANDOM 2U

#define CN_BT_MAX_ADAPTERS  8
#define CN_BT_MAX_DEVICES   128

typedef struct {
	uint16_t index;
	char hci_name[16];
	char addr[18];
	char name[256];
	uint32_t supported_settings;
	uint32_t current_settings;
	int powered;
	int pairable;
	int discoverable;
	int discovering;
} cn_bt_adapter_t;

typedef struct {
	char addr[18];
	uint8_t addr_type;
	char name[128];
	char type_tag[16]; /* Audio, Input, Phone, BLE, Dev */
	int rssi;
	int has_rssi;
	int paired;
	int trusted;
	int connected;
} cn_bt_device_t;

typedef enum {
	CN_BT_PROMPT_NONE = 0,
	CN_BT_PROMPT_CONFIRM_PASSKEY,
	CN_BT_PROMPT_PIN_CODE,
	CN_BT_PROMPT_PASSKEY_NOTIFY
} cn_bt_prompt_kind_t;

typedef struct {
	cn_bt_prompt_kind_t kind;
	char addr[18];
	uint8_t addr_type;
	uint32_t passkey;
	int secure_pin;
} cn_bt_prompt_t;

typedef int (*cn_bt_prompt_cb_t)(const cn_bt_prompt_t *prompt, char *reply_buf,
				 size_t reply_cap, void *userdata);

typedef struct cn_bt_mgmt cn_bt_mgmt_t;

cn_bt_mgmt_t *cn_bt_mgmt_open(void);
void cn_bt_mgmt_close(cn_bt_mgmt_t *m);
int cn_bt_mgmt_list_adapters(cn_bt_mgmt_t *m, cn_bt_adapter_t *out, size_t max,
			     size_t *count_out);
int cn_bt_mgmt_read_info(cn_bt_mgmt_t *m, uint16_t index, cn_bt_adapter_t *out);
int cn_bt_mgmt_set_powered(cn_bt_mgmt_t *m, uint16_t index, int on);
int cn_bt_mgmt_set_pairable(cn_bt_mgmt_t *m, uint16_t index, int on);
int cn_bt_mgmt_set_discoverable(cn_bt_mgmt_t *m, uint16_t index, int on);
int cn_bt_mgmt_start_discovery(cn_bt_mgmt_t *m, uint16_t index);
int cn_bt_mgmt_stop_discovery(cn_bt_mgmt_t *m, uint16_t index);
int cn_bt_mgmt_poll_events(cn_bt_mgmt_t *m, int timeout_ms,
			   cn_bt_device_t *devs, size_t max_devs, size_t *dev_count,
			   cn_bt_prompt_cb_t prompt_cb, void *userdata);
int cn_bt_mgmt_pair(cn_bt_mgmt_t *m, uint16_t index, const char *mac,
		    uint8_t addr_type, cn_bt_prompt_cb_t prompt_cb, void *userdata,
		    char *errbuf, size_t errcap);
int cn_bt_mgmt_unpair(cn_bt_mgmt_t *m, uint16_t index, const char *mac,
		      uint8_t addr_type);
int cn_bt_mgmt_hidp_connect(const char *mac, char *errbuf, size_t errcap);

int cn_bt_parse_mac(const char *mac, uint8_t bdaddr[6]);
void cn_bt_format_mac(const uint8_t bdaddr[6], char out[18]);
void cn_bt_classify_cod(uint32_t cod, uint8_t addr_type, char *out, size_t cap);

#endif /* CURVENET_BT_MGMT_H */
