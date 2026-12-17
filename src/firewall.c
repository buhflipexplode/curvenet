/* SPDX-License-Identifier: 0BSD */
/*
 * Copyright (C) 2026 by buhflipexplode <buhflipexplode@proton.me>
 *
 * firewall: nftables host firewall management (inet curve_firewall + rsv nftables).
 */

#define _POSIX_C_SOURCE 200809L

#include "firewall.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int is_exec_file(const char *path)
{
	struct stat st;
	if (!path || !*path)
		return 0;
	if (stat(path, &st) != 0)
		return 0;
	if (!S_ISREG(st.st_mode))
		return 0;
	return access(path, X_OK) == 0;
}

static int find_binary(const char *env_name, const char *const *fallbacks,
		       const char *progname, char *out, size_t cap)
{
	const char *env = getenv(env_name);
	const char *path_env;
	size_t i;

	if (env) {
		if (!*env)
			return 0;
		if (is_exec_file(env)) {
			snprintf(out, cap, "%s", env);
			return 1;
		}
		return 0;
	}

	for (i = 0; fallbacks[i] != NULL; i++) {
		if (is_exec_file(fallbacks[i])) {
			snprintf(out, cap, "%s", fallbacks[i]);
			return 1;
		}
	}

	path_env = getenv("PATH");
	if (path_env && *path_env) {
		const char *p = path_env;
		while (*p) {
			const char *colon = strchr(p, ':');
			size_t len = colon ? (size_t)(colon - p) : strlen(p);
			if (len > 0 && len + 1 + strlen(progname) < cap) {
				char cand[512];
				if (len + 2 + strlen(progname) < sizeof(cand)) {
					memcpy(cand, p, len);
					cand[len] = '/';
					strcpy(cand + len + 1, progname);
					if (is_exec_file(cand)) {
						snprintf(out, cap, "%s", cand);
						return 1;
					}
				}
			}
			if (!colon)
				break;
			p = colon + 1;
		}
	}
	return 0;
}

static int find_nft(char *out, size_t cap)
{
	static const char *const fb[] = {
		"/usr/sbin/nft",
		"/usr/bin/nft",
		"/sbin/nft",
		"/bin/nft",
		NULL
	};
	return find_binary("CURVENET_NFT_BIN", fb, "nft", out, cap);
}

static int find_rsv(char *out, size_t cap)
{
	static const char *const fb[] = {
		"/usr/bin/rsv",
		"/usr/sbin/rsv",
		NULL
	};
	return find_binary("CURVENET_RSV_BIN", fb, "rsv", out, cap);
}

static const char *get_nft_conf(void)
{
	const char *p = getenv("CURVENET_NFT_CONF");
	return (p && *p) ? p : "/etc/nftables.conf";
}

static const char *get_nft_dir(void)
{
	const char *p = getenv("CURVENET_NFT_DIR");
	return (p && *p) ? p : "/etc/nftables.d";
}

static const char *get_nft_sv_link(void)
{
	const char *p = getenv("CURVENET_NFT_SV");
	return (p && *p) ? p : "/var/service/nftables";
}

static int run_cmd_capture(char *const argv[], char *outbuf, size_t outcap)
{
	int pfd[2] = { -1, -1 };
	pid_t pid;
	int status = 0;

	if (outbuf && outcap > 0)
		outbuf[0] = '\0';

	if (outbuf && outcap > 1) {
		if (pipe(pfd) != 0)
			return -errno;
	}

	pid = fork();
	if (pid < 0) {
		int err = -errno;
		if (pfd[0] >= 0) {
			close(pfd[0]);
			close(pfd[1]);
		}
		return err;
	}

	if (pid == 0) {
		int nullfd = open("/dev/null", O_RDWR);
		if (nullfd >= 0) {
			dup2(nullfd, STDIN_FILENO);
			if (pfd[1] < 0) {
				dup2(nullfd, STDOUT_FILENO);
				dup2(nullfd, STDERR_FILENO);
			}
			if (nullfd > 2)
				close(nullfd);
		}
		if (pfd[1] >= 0) {
			close(pfd[0]);
			dup2(pfd[1], STDOUT_FILENO);
			dup2(pfd[1], STDERR_FILENO);
			close(pfd[1]);
		}
		execv(argv[0], argv);
		_exit(127);
	}

	if (pfd[0] >= 0) {
		size_t used = 0;
		ssize_t n;
		close(pfd[1]);
		while (used + 1 < outcap &&
		       (n = read(pfd[0], outbuf + used, outcap - 1 - used)) > 0) {
			used += (size_t)n;
		}
		outbuf[used] = '\0';
		close(pfd[0]);
		while (used > 0 && (outbuf[used - 1] == '\n' || outbuf[used - 1] == '\r'))
			outbuf[--used] = '\0';
	}

	while (waitpid(pid, &status, 0) < 0) {
		if (errno != EINTR)
			return -errno;
	}
	if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
		return 0;
	return -1;
}

static int path_exists_any(const char *path)
{
	struct stat st;
	return lstat(path, &st) == 0;
}

static int require_root_or_test(char *errbuf, size_t errcap)
{
	if (getenv("CURVENET_NFT_BIN") != NULL)
		return 0;
	if (geteuid() != 0) {
		snprintf(errbuf, errcap,
			 "Root privileges required (run with doas curvenet firewall ...)");
		return -EPERM;
	}
	return 0;
}

void cn_fw_get_status(cn_fw_status_t *st)
{
	char ssh_path[512];
	char rsv_bin[256];
	struct stat sb;

	memset(st, 0, sizeof(*st));
	snprintf(st->conf_path, sizeof(st->conf_path), "%s", get_nft_conf());

	st->installed = find_nft(st->nft_path, sizeof(st->nft_path));

	snprintf(ssh_path, sizeof(ssh_path), "%s/20-ssh.nft", get_nft_dir());
	if (stat(ssh_path, &sb) == 0 && S_ISREG(sb.st_mode))
		st->ssh_allowed = 1;

	if (path_exists_any(get_nft_sv_link())) {
		st->service_enabled = 1;
	} else if (find_rsv(rsv_bin, sizeof(rsv_bin))) {
		char out[512] = "";
		char *rsv_argv[] = { rsv_bin, "status", "nftables", NULL };
		if (run_cmd_capture(rsv_argv, out, sizeof(out)) == 0 &&
		    (strstr(out, "run") != NULL || strstr(out, "up") != NULL)) {
			st->service_enabled = 1;
		}
	}

	if (st->installed) {
		char *nft_argv[] = {
			st->nft_path, "list", "table", "inet", "curve_firewall", NULL
		};
		if (run_cmd_capture(nft_argv, NULL, 0) == 0)
			st->table_loaded = 1;
	}

	st->active = (st->table_loaded || st->service_enabled) ? 1 : 0;
}

static int can_manage_rsv_service(void)
{
	if (getenv("CURVENET_RSV_BIN") != NULL)
		return 1;
	return path_exists_any("/etc/sv/nftables");
}

int cn_fw_enable(char *errbuf, size_t errcap)
{
	cn_fw_status_t st;
	char out[256] = "";
	char rsv_bin[256];
	struct stat sb;

	cn_fw_get_status(&st);
	if (!st.installed) {
		snprintf(errbuf, errcap, "nftables is not installed (%s)", CN_FW_INSTALL_HINT);
		return -ENOENT;
	}
	if (require_root_or_test(errbuf, errcap) != 0)
		return -EPERM;

	if (stat(st.conf_path, &sb) != 0) {
		snprintf(errbuf, errcap, "Firewall config not found: %s (%s)",
			 st.conf_path, CN_FW_INSTALL_HINT);
		return -ENOENT;
	}

	{
		char *nft_argv[] = { st.nft_path, "-f", st.conf_path, NULL };
		if (run_cmd_capture(nft_argv, out, sizeof(out)) != 0) {
			snprintf(errbuf, errcap, "nft -f %s failed%s%s",
				 st.conf_path, out[0] ? ": " : "", out);
			return -1;
		}
	}

	if (can_manage_rsv_service() && find_rsv(rsv_bin, sizeof(rsv_bin))) {
		char *rsv_argv[] = { rsv_bin, "enable", "nftables", NULL };
		(void)run_cmd_capture(rsv_argv, NULL, 0);
	}
	return 0;
}

int cn_fw_disable(char *errbuf, size_t errcap)
{
	cn_fw_status_t st;
	char out[256] = "";
	char rsv_bin[256];

	cn_fw_get_status(&st);
	if (!st.installed) {
		snprintf(errbuf, errcap, "nftables is not installed (%s)", CN_FW_INSTALL_HINT);
		return -ENOENT;
	}
	if (require_root_or_test(errbuf, errcap) != 0)
		return -EPERM;

	if (st.table_loaded) {
		char *nft_argv[] = {
			st.nft_path, "delete", "table", "inet", "curve_firewall", NULL
		};
		if (run_cmd_capture(nft_argv, out, sizeof(out)) != 0) {
			snprintf(errbuf, errcap, "nft delete table inet curve_firewall failed%s%s",
				 out[0] ? ": " : "", out);
			return -1;
		}
	}

	if (can_manage_rsv_service() && find_rsv(rsv_bin, sizeof(rsv_bin))) {
		char *rsv_argv[] = { rsv_bin, "disable", "nftables", NULL };
		(void)run_cmd_capture(rsv_argv, NULL, 0);
	}
	return 0;
}

static int reload_if_active(const cn_fw_status_t *st, char *errbuf, size_t errcap)
{
	char out[256] = "";
	struct stat sb;

	if (!st->active)
		return 0;
	if (stat(st->conf_path, &sb) != 0)
		return 0;
	{
		char *nft_argv[] = { (char *)st->nft_path, "-f", (char *)st->conf_path, NULL };
		if (run_cmd_capture(nft_argv, out, sizeof(out)) != 0) {
			snprintf(errbuf, errcap, "nft reload %s failed%s%s",
				 st->conf_path, out[0] ? ": " : "", out);
			return -1;
		}
	}
	return 0;
}

int cn_fw_allow_ssh(char *errbuf, size_t errcap)
{
	cn_fw_status_t st;
	const char *dir = get_nft_dir();
	char path[512];
	FILE *fp;

	cn_fw_get_status(&st);
	if (!st.installed) {
		snprintf(errbuf, errcap, "nftables is not installed (%s)", CN_FW_INSTALL_HINT);
		return -ENOENT;
	}
	if (require_root_or_test(errbuf, errcap) != 0)
		return -EPERM;

	if (mkdir(dir, 0755) != 0 && errno != EEXIST) {
		snprintf(errbuf, errcap, "Cannot create %s: %s", dir, strerror(errno));
		return -errno;
	}

	snprintf(path, sizeof(path), "%s/20-ssh.nft", dir);
	fp = fopen(path, "w");
	if (!fp) {
		snprintf(errbuf, errcap, "Cannot write %s: %s", path, strerror(errno));
		return -errno;
	}
	fprintf(fp, "# Managed by curvenet firewall allow-ssh\ntcp dport 22 accept\n");
	if (fclose(fp) != 0) {
		snprintf(errbuf, errcap, "Failed to save %s: %s", path, strerror(errno));
		return -errno;
	}
	(void)chmod(path, 0644);

	return reload_if_active(&st, errbuf, errcap);
}

int cn_fw_deny_ssh(char *errbuf, size_t errcap)
{
	cn_fw_status_t st;
	const char *dir = get_nft_dir();
	char path[512];

	cn_fw_get_status(&st);
	if (!st.installed) {
		snprintf(errbuf, errcap, "nftables is not installed (%s)", CN_FW_INSTALL_HINT);
		return -ENOENT;
	}
	if (require_root_or_test(errbuf, errcap) != 0)
		return -EPERM;

	snprintf(path, sizeof(path), "%s/20-ssh.nft", dir);
	if (unlink(path) != 0 && errno != ENOENT) {
		snprintf(errbuf, errcap, "Cannot remove %s: %s", path, strerror(errno));
		return -errno;
	}

	return reload_if_active(&st, errbuf, errcap);
}
