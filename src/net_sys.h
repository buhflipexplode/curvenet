/* SPDX-License-Identifier: 0BSD */
/*
 * Copyright (C) 2026 by buhflipexplode <buhflipexplode@proton.me>
 *
 * net_sys: interface enumeration, IP/gateway/DNS inspection, hostname, dhcpcd & wpa_supplicant activation.
 */

#ifndef CURVENET_NET_SYS_H
#define CURVENET_NET_SYS_H

#include <stddef.h>

#define CN_MAX_IFACES 32
#define CN_MAX_DNS    8

typedef struct {
	char name[64];
	int is_wifi;
	int is_loopback;
	char operstate[32];
	int carrier;
	int speed_mbps;
	char mac[32];
	char ipv4[64];
	char ipv6[128];
} cn_iface_t;

typedef struct {
	char gateway[64];
	char gw_iface[64];
	char dns[CN_MAX_DNS][64];
	size_t dns_count;
	char hostname[256];
} cn_sysinfo_t;

size_t cn_list_ifaces(cn_iface_t *out, size_t max);
int cn_default_wifi_iface(char *out, size_t cap);
void cn_get_sysinfo(cn_sysinfo_t *info);
int cn_set_hostname(const char *hostname, char *errbuf, size_t errcap);
int cn_trigger_dhcpcd(const char *iface, char *errbuf, size_t errcap);
int cn_ensure_wpa_supplicant(const char *iface, char *errbuf, size_t errcap);

#endif /* CURVENET_NET_SYS_H */
