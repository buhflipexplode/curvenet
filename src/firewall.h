/* SPDX-License-Identifier: 0BSD */
/*
 * Copyright (C) 2026 by buhflipexplode <buhflipexplode@proton.me>
 *
 * firewall: nftables host firewall and runit service management for Curve Linux.
 */

#ifndef CURVENET_FIREWALL_H
#define CURVENET_FIREWALL_H

#include <stddef.h>

#define CN_FW_INSTALL_HINT "install nftables via 'repoc-extra install nftables'"

typedef struct {
	int installed;       /* 1 if nft binary is available */
	int active;          /* 1 if curve_firewall table or nftables service is active */
	int table_loaded;    /* 1 if inet curve_firewall table exists in kernel */
	int service_enabled; /* 1 if nftables runit service is enabled/active */
	int ssh_allowed;     /* 1 if 20-ssh.nft drop-in rule exists */
	char nft_path[256];
	char conf_path[256];
} cn_fw_status_t;

void cn_fw_get_status(cn_fw_status_t *st);
int cn_fw_enable(char *errbuf, size_t errcap);
int cn_fw_disable(char *errbuf, size_t errcap);
int cn_fw_allow_ssh(char *errbuf, size_t errcap);
int cn_fw_deny_ssh(char *errbuf, size_t errcap);

#endif /* CURVENET_FIREWALL_H */
