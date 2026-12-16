/* SPDX-License-Identifier: 0BSD */
/*
 * Copyright (C) 2026 by buhflipexplode <buhflipexplode@proton.me>
 *
 * rfkill: Linux /dev/rfkill ioctl/event and /sys/class/rfkill radio control.
 */

#define _POSIX_C_SOURCE 200809L

#include "rfkill.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/rfkill.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *rfkill_type_str(int type)
{
	switch (type) {
	case CN_RFKILL_WLAN:      return "wlan";
	case CN_RFKILL_BLUETOOTH: return "bluetooth";
	default:                  return "";
	}
}

static unsigned char rfkill_kernel_type(int type)
{
	switch (type) {
	case CN_RFKILL_WLAN:      return RFKILL_TYPE_WLAN;
	case CN_RFKILL_BLUETOOTH: return RFKILL_TYPE_BLUETOOTH;
	default:                  return RFKILL_TYPE_ALL;
	}
}

static int read_small_file(const char *path, char *buf, size_t cap)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	ssize_t n;
	if (fd < 0)
		return -1;
	n = read(fd, buf, cap - 1U);
	close(fd);
	if (n < 0)
		return -1;
	buf[n] = '\0';
	while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r'))
		buf[--n] = '\0';
	return 0;
}

int cn_rfkill_get(int type, int *soft_blocked, int *hard_blocked, int *found)
{
	const char *sys_root = getenv("CURVENET_SYSFS_DIR");
	char dirpath[512];
	DIR *d;
	struct dirent *de;
	const char *want = rfkill_type_str(type);
	int any = 0, soft = 0, hard = 0;

	if (!sys_root || !*sys_root)
		sys_root = "/sys";

	if (soft_blocked) *soft_blocked = 0;
	if (hard_blocked) *hard_blocked = 0;
	if (found) *found = 0;

	snprintf(dirpath, sizeof(dirpath), "%s/class/rfkill", sys_root);
	d = opendir(dirpath);
	if (d) {
		while ((de = readdir(d)) != NULL) {
			char p[640], val[64];
			if (strncmp(de->d_name, "rfkill", 6) != 0)
				continue;
			snprintf(p, sizeof(p), "%s/%s/type", dirpath, de->d_name);
			if (read_small_file(p, val, sizeof(val)) < 0)
				continue;
			if (strcmp(val, want) != 0)
				continue;
			any = 1;
			snprintf(p, sizeof(p), "%s/%s/soft", dirpath, de->d_name);
			if (read_small_file(p, val, sizeof(val)) == 0 && atoi(val) != 0)
				soft = 1;
			snprintf(p, sizeof(p), "%s/%s/hard", dirpath, de->d_name);
			if (read_small_file(p, val, sizeof(val)) == 0 && atoi(val) != 0)
				hard = 1;
		}
		closedir(d);
		if (any) {
			if (soft_blocked) *soft_blocked = soft;
			if (hard_blocked) *hard_blocked = hard;
			if (found) *found = 1;
			return 0;
		}
	}

	/* Fallback: read current state snapshot from /dev/rfkill */
	{
		const char *dev = getenv("CURVENET_RFKILL_DEV");
		int fd;
		struct rfkill_event ev;
		unsigned char kt = rfkill_kernel_type(type);

		if (!dev || !*dev)
			dev = "/dev/rfkill";
		fd = open(dev, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0)
			return -errno;
		while (read(fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
			if (ev.type == kt) {
				any = 1;
				if (ev.soft) soft = 1;
				if (ev.hard) hard = 1;
			}
		}
		close(fd);
		if (soft_blocked) *soft_blocked = soft;
		if (hard_blocked) *hard_blocked = hard;
		if (found) *found = any;
	}
	return 0;
}

int cn_rfkill_set(int type, int block)
{
	const char *dev = getenv("CURVENET_RFKILL_DEV");
	const char *sys_root = getenv("CURVENET_SYSFS_DIR");
	struct rfkill_event ev;
	int fd;
	ssize_t n;

	if (!dev || !*dev)
		dev = "/dev/rfkill";

	fd = open(dev, O_RDWR | O_NONBLOCK | O_CLOEXEC);
	if (fd >= 0) {
		memset(&ev, 0, sizeof(ev));
		ev.type = rfkill_kernel_type(type);
		ev.op = RFKILL_OP_CHANGE_ALL;
		ev.soft = block ? 1 : 0;
		n = write(fd, &ev, sizeof(ev));
		if (n < 0) {
			int err = errno;
			close(fd);
			return -err;
		}
		close(fd);
		return 0;
	}

	/* Fallback for sysfs mock or sysfs soft write */
	if (sys_root && *sys_root) {
		char dirpath[512];
		DIR *d;
		struct dirent *de;
		const char *want = rfkill_type_str(type);
		int wrote = 0;

		snprintf(dirpath, sizeof(dirpath), "%s/class/rfkill", sys_root);
		d = opendir(dirpath);
		if (d) {
			while ((de = readdir(d)) != NULL) {
				char p[640], val[64];
				if (strncmp(de->d_name, "rfkill", 6) != 0)
					continue;
				snprintf(p, sizeof(p), "%s/%s/type", dirpath, de->d_name);
				if (read_small_file(p, val, sizeof(val)) < 0 ||
				    strcmp(val, want) != 0)
					continue;
				snprintf(p, sizeof(p), "%s/%s/soft", dirpath, de->d_name);
				fd = open(p, O_WRONLY | O_TRUNC | O_CLOEXEC);
				if (fd >= 0) {
					const char *s = block ? "1\n" : "0\n";
					if (write(fd, s, 2) == 2)
						wrote = 1;
					close(fd);
				}
			}
			closedir(d);
		}
		if (wrote)
			return 0;
	}

	return -errno;
}
