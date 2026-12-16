/* SPDX-License-Identifier: 0BSD */
/*
 * Copyright (C) 2026 by buhflipexplode <buhflipexplode@proton.me>
 *
 * net_sys: Linux /sys/class/net, getifaddrs, /proc/net/route, /etc/resolv.conf,
 * hostname management, dhcpcd renew, and wpa_supplicant activation.
 */

#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include "net_sys.h"
#include "rfkill.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int read_sys_str(const char *path, char *buf, size_t cap)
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

static int path_exists(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0;
}

static int cmp_iface(const void *a, const void *b)
{
	const cn_iface_t *ia = a;
	const cn_iface_t *ib = b;
	if (ia->is_loopback != ib->is_loopback)
		return ia->is_loopback - ib->is_loopback;
	if (ia->is_wifi != ib->is_wifi)
		return ib->is_wifi - ia->is_wifi;
	return strcmp(ia->name, ib->name);
}

size_t cn_list_ifaces(cn_iface_t *out, size_t max)
{
	const char *sys_root = getenv("CURVENET_SYSFS_DIR");
	char dirpath[512];
	DIR *d;
	struct dirent *de;
	size_t count = 0;
	struct ifaddrs *ifa = NULL, *cur;

	if (!out || max == 0)
		return 0;
	if (!sys_root || !*sys_root)
		sys_root = "/sys";

	snprintf(dirpath, sizeof(dirpath), "%s/class/net", sys_root);
	d = opendir(dirpath);
	if (!d)
		return 0;

	while ((de = readdir(d)) != NULL && count < max) {
		char p[640], val[64];
		cn_iface_t *it;
		if (de->d_name[0] == '.')
			continue;
		it = &out[count];
		memset(it, 0, sizeof(*it));
		snprintf(it->name, sizeof(it->name), "%s", de->d_name);
		it->is_loopback = (strcmp(it->name, "lo") == 0);
		it->speed_mbps = -1;

		snprintf(p, sizeof(p), "%s/%s/wireless", dirpath, it->name);
		if (path_exists(p)) {
			it->is_wifi = 1;
		} else {
			snprintf(p, sizeof(p), "%s/%s/phy80211", dirpath, it->name);
			if (path_exists(p))
				it->is_wifi = 1;
		}

		snprintf(p, sizeof(p), "%s/%s/operstate", dirpath, it->name);
		if (read_sys_str(p, it->operstate, sizeof(it->operstate)) < 0)
			snprintf(it->operstate, sizeof(it->operstate), "unknown");

		snprintf(p, sizeof(p), "%s/%s/carrier", dirpath, it->name);
		if (read_sys_str(p, val, sizeof(val)) == 0)
			it->carrier = atoi(val) != 0;

		snprintf(p, sizeof(p), "%s/%s/speed", dirpath, it->name);
		if (read_sys_str(p, val, sizeof(val)) == 0)
			it->speed_mbps = atoi(val);

		snprintf(p, sizeof(p), "%s/%s/address", dirpath, it->name);
		if (read_sys_str(p, it->mac, sizeof(it->mac)) < 0)
			snprintf(it->mac, sizeof(it->mac), "00:00:00:00:00:00");

		count++;
	}
	closedir(d);

	if (getifaddrs(&ifa) == 0) {
		for (cur = ifa; cur != NULL; cur = cur->ifa_next) {
			size_t i;
			if (!cur->ifa_addr || !cur->ifa_name)
				continue;
			for (i = 0; i < count; i++) {
				if (strcmp(out[i].name, cur->ifa_name) != 0)
					continue;
				if (cur->ifa_addr->sa_family == AF_INET && !out[i].ipv4[0]) {
					const struct sockaddr_in *s4 =
						(const struct sockaddr_in *)cur->ifa_addr;
					inet_ntop(AF_INET, &s4->sin_addr,
						  out[i].ipv4, sizeof(out[i].ipv4));
				} else if (cur->ifa_addr->sa_family == AF_INET6 &&
					   !out[i].ipv6[0]) {
					const struct sockaddr_in6 *s6 =
						(const struct sockaddr_in6 *)cur->ifa_addr;
					inet_ntop(AF_INET6, &s6->sin6_addr,
						  out[i].ipv6, sizeof(out[i].ipv6));
				}
			}
		}
		freeifaddrs(ifa);
	}

	if (count > 1)
		qsort(out, count, sizeof(out[0]), cmp_iface);
	return count;
}

int cn_default_wifi_iface(char *out, size_t cap)
{
	cn_iface_t ifaces[CN_MAX_IFACES];
	size_t n = cn_list_ifaces(ifaces, CN_MAX_IFACES);
	size_t i;

	for (i = 0; i < n; i++) {
		if (ifaces[i].is_wifi) {
			snprintf(out, cap, "%s", ifaces[i].name);
			return 0;
		}
	}

	/* Fallback: check existing socket under WPA ctrl dir */
	{
		const char *cdir = getenv("CURVENET_WPA_CTRL_DIR");
		DIR *d;
		struct dirent *de;
		if (!cdir || !*cdir)
			cdir = "/run/wpa_supplicant";
		d = opendir(cdir);
		if (d) {
			while ((de = readdir(d)) != NULL) {
				if (de->d_name[0] == '.')
					continue;
				snprintf(out, cap, "%s", de->d_name);
				closedir(d);
				return 0;
			}
			closedir(d);
		}
	}
	return -ENOENT;
}

void cn_get_sysinfo(cn_sysinfo_t *info)
{
	const char *route_path = getenv("CURVENET_ROUTE_FILE");
	const char *resolv_path = getenv("CURVENET_RESOLV_CONF");
	const char *host_path = getenv("CURVENET_HOSTNAME_FILE");
	FILE *fp;
	char line[512];

	memset(info, 0, sizeof(*info));

	if (host_path && *host_path) {
		if (read_sys_str(host_path, info->hostname, sizeof(info->hostname)) < 0)
			snprintf(info->hostname, sizeof(info->hostname), "curve");
	} else if (gethostname(info->hostname, sizeof(info->hostname) - 1U) != 0) {
		snprintf(info->hostname, sizeof(info->hostname), "curve");
	}
	info->hostname[sizeof(info->hostname) - 1U] = '\0';

	if (!route_path || !*route_path)
		route_path = "/proc/net/route";
	fp = fopen(route_path, "r");
	if (fp) {
		if (fgets(line, sizeof(line), fp) != NULL) {
			while (fgets(line, sizeof(line), fp) != NULL) {
				char ifn[64];
				unsigned long dest = 0, gw = 0, flags = 0;
				if (sscanf(line, "%63s %lx %lx %lx",
					   ifn, &dest, &gw, &flags) == 4 &&
				    dest == 0 && (flags & 0x2UL)) {
					struct in_addr a;
					a.s_addr = (in_addr_t)gw;
					inet_ntop(AF_INET, &a, info->gateway,
						  sizeof(info->gateway));
					snprintf(info->gw_iface, sizeof(info->gw_iface),
						 "%s", ifn);
					break;
				}
			}
		}
		fclose(fp);
	}

	if (!resolv_path || !*resolv_path)
		resolv_path = "/etc/resolv.conf";
	fp = fopen(resolv_path, "r");
	if (fp) {
		while (fgets(line, sizeof(line), fp) != NULL &&
		       info->dns_count < CN_MAX_DNS) {
			char *p = line;
			while (*p == ' ' || *p == '\t')
				p++;
			if (strncmp(p, "nameserver", 10) == 0 &&
			    (p[10] == ' ' || p[10] == '\t')) {
				char addr[64];
				if (sscanf(p + 10, "%63s", addr) == 1) {
					snprintf(info->dns[info->dns_count],
						 sizeof(info->dns[0]), "%s", addr);
					info->dns_count++;
				}
			}
		}
		fclose(fp);
	}
}

int cn_set_hostname(const char *hostname, char *errbuf, size_t errcap)
{
	const char *host_path = getenv("CURVENET_HOSTNAME_FILE");
	size_t len, i;
	FILE *fp;

	if (!hostname || !*hostname) {
		snprintf(errbuf, errcap, "Hostname cannot be empty");
		return -EINVAL;
	}
	len = strlen(hostname);
	if (len > 63U) {
		snprintf(errbuf, errcap, "Hostname too long (max 63 chars)");
		return -EINVAL;
	}
	for (i = 0; i < len; i++) {
		unsigned char c = (unsigned char)hostname[i];
		if (!(isalnum(c) || c == '-' || c == '.')) {
			snprintf(errbuf, errcap, "Invalid character in hostname");
			return -EINVAL;
		}
	}

	if (!host_path || !*host_path) {
		host_path = "/etc/hostname";
		if (sethostname(hostname, len) != 0) {
			snprintf(errbuf, errcap, "sethostname failed: %s",
				 strerror(errno));
			return -errno;
		}
	}

	fp = fopen(host_path, "w");
	if (!fp) {
		snprintf(errbuf, errcap, "Cannot write %s: %s",
			 host_path, strerror(errno));
		return -errno;
	}
	fprintf(fp, "%s\n", hostname);
	fclose(fp);
	return 0;
}

static int run_cmd_quiet(char *const argv[])
{
	pid_t pid = fork();
	int status = 0;

	if (pid < 0)
		return -errno;
	if (pid == 0) {
		int nullfd = open("/dev/null", O_RDWR);
		if (nullfd >= 0) {
			dup2(nullfd, STDIN_FILENO);
			dup2(nullfd, STDOUT_FILENO);
			dup2(nullfd, STDERR_FILENO);
			if (nullfd > 2)
				close(nullfd);
		}
		execvp(argv[0], argv);
		_exit(127);
	}
	while (waitpid(pid, &status, 0) < 0) {
		if (errno != EINTR)
			return -errno;
	}
	if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
		return 0;
	return -1;
}

int cn_trigger_dhcpcd(const char *iface, char *errbuf, size_t errcap)
{
	char *args_renew[4];
	char *args_start[4];

	if (geteuid() != 0) {
		snprintf(errbuf, errcap, "Root privileges required for dhcpcd renew");
		return -EPERM;
	}

	args_renew[0] = "dhcpcd";
	args_renew[1] = "-n";
	args_renew[2] = (char *)(iface && *iface ? iface : NULL);
	args_renew[3] = NULL;
	if (run_cmd_quiet(args_renew) == 0)
		return 0;

	args_start[0] = "dhcpcd";
	args_start[1] = "-b";
	args_start[2] = (char *)(iface && *iface ? iface : NULL);
	args_start[3] = NULL;
	if (run_cmd_quiet(args_start) == 0)
		return 0;

	snprintf(errbuf, errcap, "Failed to renew/start dhcpcd%s%s",
		 (iface && *iface) ? " on " : "",
		 (iface && *iface) ? iface : "");
	return -1;
}

int cn_ensure_wpa_supplicant(const char *iface, char *errbuf, size_t errcap)
{
	const char *cdir = getenv("CURVENET_WPA_CTRL_DIR");
	const char *conf = getenv("CURVENET_WPA_CONF");
	char sockpath[512];
	struct stat st;
	int i;

	if (!iface || !*iface) {
		snprintf(errbuf, errcap, "No wireless interface available");
		return -ENODEV;
	}
	if (!cdir || !*cdir)
		cdir = "/run/wpa_supplicant";
	if (!conf || !*conf)
		conf = "/etc/wpa_supplicant/wpa_supplicant.conf";

	snprintf(sockpath, sizeof(sockpath), "%s/%s", cdir, iface);
	if (stat(sockpath, &st) == 0 && S_ISSOCK(st.st_mode))
		return 0;

	if (geteuid() != 0) {
		snprintf(errbuf, errcap,
			 "wpa_supplicant socket %s not found (run as root or start wpa_supplicant service)",
			 sockpath);
		return -EPERM;
	}

	(void)cn_rfkill_set(CN_RFKILL_WLAN, 0);
	mkdir(cdir, 0750);

	/* Prefer supervised runit service if enabled */
	if (path_exists("/var/service/wpa_supplicant")) {
		char *sv_args[] = { "sv", "start", "wpa_supplicant", NULL };
		(void)run_cmd_quiet(sv_args);
	} else {
		char *wpa_args[] = {
			"/usr/sbin/wpa_supplicant", "-B",
			"-D", "nl80211,wext",
			"-i", (char *)iface,
			"-c", (char *)conf,
			NULL
		};
		(void)run_cmd_quiet(wpa_args);
	}

	for (i = 0; i < 20; i++) {
		struct timespec ts = { 0, 100000000L };
		if (stat(sockpath, &st) == 0 && S_ISSOCK(st.st_mode))
			return 0;
		nanosleep(&ts, NULL);
	}

	snprintf(errbuf, errcap, "Timed out waiting for %s", sockpath);
	return -ETIMEDOUT;
}
