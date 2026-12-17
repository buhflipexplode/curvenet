#!/usr/bin/env python3
# SPDX-License-Identifier: 0BSD
# Copyright (C) 2026 by buhflipexplode <buhflipexplode@proton.me>
#
# Automated test suite for curvenet, netui, curvebt, and bttui:
#   1. Mock wpa_supplicant UNIX datagram server + curvenet CLI tests
#   2. Mock Linux kernel AF_BLUETOOTH HCI Management SEQPACKET server + curvebt tests
#   3. Mock BlueZ bluetoothctl backend + curvebt tests
#   4. Real PTY rendering & interactive keystroke navigation tests for netui & bttui

import fcntl
import os
import pty
import select
import shutil
import socket
import stat
import struct
import subprocess
import sys
import tempfile
import termios
import threading
import time


ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
CURVENET = os.path.join(ROOT, "curvenet")
NETUI = os.path.join(ROOT, "netui")
CURVEBT = os.path.join(ROOT, "curvebt")
BTTUI = os.path.join(ROOT, "bttui")


class MockWpaServer:
    def __init__(self, ctrl_dir, iface="wlan0"):
        self.path = os.path.join(ctrl_dir, iface)
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        if os.path.exists(self.path):
            os.unlink(self.path)
        self.sock.bind(self.path)
        self.sock.settimeout(0.2)
        self.stop_ev = threading.Event()
        self.networks = {0: {"ssid": "HomeLegacy", "psk": "oldpass123"}}
        self.next_id = 1
        self.connected_ssid = "HomeLegacy"
        self.state = "COMPLETED"
        self.commands = []
        self.thread = threading.Thread(target=self._serve, daemon=True)
        self.thread.start()

    def _serve(self):
        while not self.stop_ev.is_set():
            try:
                data, addr = self.sock.recvfrom(4096)
            except socket.timeout:
                continue
            except OSError:
                break
            cmd = data.decode("utf-8", errors="replace").strip()
            self.commands.append(cmd)
            rep = self._handle(cmd)
            try:
                self.sock.sendto(rep.encode("utf-8"), addr)
            except OSError:
                pass

    def _handle(self, cmd):
        if cmd == "STATUS":
            lines = [f"wpa_state={self.state}"]
            if self.connected_ssid:
                lines.append(f"ssid={self.connected_ssid}")
                lines.append("bssid=aa:bb:cc:dd:ee:01")
                lines.append("freq=5180")
                lines.append("key_mgmt=SAE")
                lines.append("ip_address=192.168.1.42")
            return "\n".join(lines) + "\n"
        if cmd == "SCAN":
            return "OK\n"
        if cmd == "SCAN_RESULTS":
            return (
                "bssid / frequency / signal level / flags / ssid\n"
                "aa:bb:cc:dd:ee:01\t5180\t-48\t[WPA2-PSK+SAE-CCMP][ESS]\tCurveWiFi-5G\n"
                "aa:bb:cc:dd:ee:02\t2437\t-63\t[WPA2-PSK-CCMP][ESS]\tHomeLegacy\n"
                "aa:bb:cc:dd:ee:03\t2412\t-75\t[ESS]\tGuestOpen\n"
            )
        if cmd == "LIST_NETWORKS":
            out = ["network id / ssid / bssid / flags"]
            for nid, info in sorted(self.networks.items()):
                fl = "[CURRENT]" if info["ssid"] == self.connected_ssid else ""
                out.append(f"{nid}\t{info['ssid']}\tany\t{fl}")
            return "\n".join(out) + "\n"
        if cmd == "ADD_NETWORK":
            nid = self.next_id
            self.next_id += 1
            self.networks[nid] = {"ssid": ""}
            return f"{nid}\n"
        if cmd.startswith("SET_NETWORK "):
            parts = cmd.split(" ", 3)
            if len(parts) == 4:
                nid = int(parts[1])
                key, val = parts[2], parts[3].strip('"')
                if nid in self.networks:
                    self.networks[nid][key] = val
                    return "OK\n"
            return "FAIL\n"
        if cmd.startswith("ENABLE_NETWORK "):
            return "OK\n"
        if cmd.startswith("SELECT_NETWORK "):
            nid = int(cmd.split()[1])
            if nid in self.networks:
                self.connected_ssid = self.networks[nid]["ssid"]
                self.state = "COMPLETED"
                return "OK\n"
            return "FAIL\n"
        if cmd == "DISCONNECT":
            self.connected_ssid = ""
            self.state = "DISCONNECTED"
            return "OK\n"
        if cmd.startswith("REMOVE_NETWORK "):
            nid = int(cmd.split()[1])
            if nid in self.networks:
                if self.networks[nid]["ssid"] == self.connected_ssid:
                    self.connected_ssid = ""
                    self.state = "DISCONNECTED"
                del self.networks[nid]
                return "OK\n"
            return "FAIL\n"
        if cmd == "SAVE_CONFIG":
            return "OK\n"
        return "UNKNOWN COMMAND\n"

    def close(self):
        self.stop_ev.set()
        self.sock.close()
        self.thread.join(timeout=1.0)


class MockMgmtServer:
    """Mock Linux kernel AF_BLUETOOTH HCI Management binary protocol over UNIX SEQPACKET."""

    def __init__(self, sock_path):
        self.path = sock_path
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        if os.path.exists(self.path):
            os.unlink(self.path)
        self.sock.bind(self.path)
        self.sock.listen(8)
        self.sock.settimeout(0.2)
        self.stop_ev = threading.Event()
        self.powered = True
        self.pairable = True
        self.discoverable = False
        self.paired_macs = set()
        self.thread = threading.Thread(target=self._serve, daemon=True)
        self.thread.start()

    def _settings_mask(self):
        m = (1 << 1) | (1 << 6) | (1 << 7) | (1 << 9)
        if self.powered:
            m |= (1 << 0)
        if self.discoverable:
            m |= (1 << 3)
        if self.pairable:
            m |= (1 << 4)
        return m

    def _pkt(self, ev, idx, payload):
        return struct.pack("<HHH", ev, idx, len(payload)) + payload

    def _cmd_complete(self, idx, op, status=0, body=b""):
        return self._pkt(0x0001, idx, struct.pack("<HB", op, status) + body)

    def _serve(self):
        while not self.stop_ev.is_set():
            try:
                conn, _ = self.sock.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            conn.settimeout(0.2)
            threading.Thread(target=self._handle_conn, args=(conn,), daemon=True).start()

    def _handle_conn(self, conn):
        try:
            while not self.stop_ev.is_set():
                try:
                    data = conn.recv(1024)
                except socket.timeout:
                    continue
                if not data or len(data) < 6:
                    break
                op, idx, plen = struct.unpack("<HHH", data[:6])
                param = data[6:6 + plen]

                if op == 0x0003:  # READ_INDEX_LIST
                    body = struct.pack("<HH", 1, 0)
                    conn.send(self._cmd_complete(0xFFFF, op, 0, body))
                elif op == 0x0004:  # READ_INFO
                    bdaddr = bytes([0x11, 0x22, 0x33, 0x44, 0x55, 0x66])
                    sup = 0x03FF
                    cur = self._settings_mask()
                    name = b"Curve-BT-Core".ljust(249, b"\x00")
                    short = b"CurveBT".ljust(11, b"\x00")
                    body = bdaddr + struct.pack("<BHHII", 0x0B, 0x005D, 0x0000, sup, cur)
                    body += bytes([0x00, 0x01, 0x0C]) + name + short
                    conn.send(self._cmd_complete(idx, op, 0, body))
                elif op == 0x0005:  # SET_POWERED
                    self.powered = bool(param[0])
                    conn.send(self._cmd_complete(idx, op, 0, struct.pack("<I", self._settings_mask())))
                elif op == 0x0006:  # SET_DISCOVERABLE
                    self.discoverable = bool(param[0])
                    conn.send(self._cmd_complete(idx, op, 0, struct.pack("<I", self._settings_mask())))
                elif op == 0x0009:  # SET_BONDABLE
                    self.pairable = bool(param[0])
                    conn.send(self._cmd_complete(idx, op, 0, struct.pack("<I", self._settings_mask())))
                elif op in (0x0007, 0x000B, 0x000D):  # CONNECTABLE / SSP / LE
                    conn.send(self._cmd_complete(idx, op, 0, struct.pack("<I", self._settings_mask())))
                elif op == 0x0023:  # START_DISCOVERY
                    conn.send(self._cmd_complete(idx, op, 0, bytes([0x07])))
                    # Emit two discovered devices: Audio headset + HID keyboard
                    # Audio CoD major=4 -> 0x240404 (LE: 04 04 24)
                    eir1 = bytes([16, 0x09]) + b"CurveHeadphones" + bytes([4, 0x0D, 0x04, 0x04, 0x24])
                    dev1 = bytes([0x01, 0xEE, 0xDD, 0xCC, 0xBB, 0xAA, 0x00, (-52) & 0xFF])
                    dev1 += struct.pack("<IH", 0, len(eir1)) + eir1
                    conn.send(self._pkt(0x0012, idx, dev1))

                    eir2 = bytes([14, 0x09]) + b"CurveKeyboard" + bytes([4, 0x0D, 0x40, 0x05, 0x00])
                    dev2 = bytes([0x02, 0xEE, 0xDD, 0xCC, 0xBB, 0xAA, 0x00, (-64) & 0xFF])
                    dev2 += struct.pack("<IH", 0, len(eir2)) + eir2
                    conn.send(self._pkt(0x0012, idx, dev2))
                elif op == 0x0024:  # STOP_DISCOVERY
                    conn.send(self._cmd_complete(idx, op, 0, bytes([0x07])))
                elif op == 0x0019:  # PAIR_DEVICE
                    # Send USER_CONFIRM_REQUEST (passkey 424242) and wait for reply
                    req = param[:7] + bytes([0]) + struct.pack("<I", 424242)
                    conn.send(self._pkt(0x000F, idx, req))
                elif op == 0x001C:  # USER_CONFIRM_REPLY
                    self.paired_macs.add(param[:6])
                    conn.send(self._cmd_complete(idx, 0x0019, 0, param[:7]))
                elif op == 0x001D:  # USER_CONFIRM_NEG_REPLY
                    conn.send(self._cmd_complete(idx, 0x0019, 0x0B, param[:7]))
                elif op == 0x001B:  # UNPAIR_DEVICE
                    self.paired_macs.discard(param[:6])
                    conn.send(self._cmd_complete(idx, op, 0, param[:7]))
                else:
                    conn.send(self._cmd_complete(idx, op, 0, b""))
        except OSError:
            pass
        finally:
            conn.close()

    def close(self):
        self.stop_ev.set()
        self.sock.close()
        self.thread.join(timeout=1.0)


def make_mock_sysfs(tmpdir):
    sys_dir = os.path.join(tmpdir, "sys")
    os.makedirs(os.path.join(sys_dir, "class/net/wlan0/wireless"), exist_ok=True)
    os.makedirs(os.path.join(sys_dir, "class/net/eth0"), exist_ok=True)
    os.makedirs(os.path.join(sys_dir, "class/rfkill/rfkill0"), exist_ok=True)
    os.makedirs(os.path.join(sys_dir, "class/rfkill/rfkill1"), exist_ok=True)

    for rel, val in [
        ("class/net/wlan0/operstate", "up\n"),
        ("class/net/wlan0/carrier", "1\n"),
        ("class/net/wlan0/address", "aa:bb:cc:11:22:33\n"),
        ("class/net/eth0/operstate", "up\n"),
        ("class/net/eth0/carrier", "1\n"),
        ("class/net/eth0/speed", "1000\n"),
        ("class/net/eth0/address", "aa:bb:cc:44:55:66\n"),
        ("class/rfkill/rfkill0/type", "wlan\n"),
        ("class/rfkill/rfkill0/soft", "0\n"),
        ("class/rfkill/rfkill0/hard", "0\n"),
        ("class/rfkill/rfkill1/type", "bluetooth\n"),
        ("class/rfkill/rfkill1/soft", "0\n"),
        ("class/rfkill/rfkill1/hard", "0\n"),
    ]:
        with open(os.path.join(sys_dir, rel), "w") as f:
            f.write(val)

    resolv = os.path.join(tmpdir, "resolv.conf")
    with open(resolv, "w") as f:
        f.write("nameserver 1.1.1.1\nnameserver 9.9.9.9\n")

    route = os.path.join(tmpdir, "route")
    with open(route, "w") as f:
        f.write("Iface\tDestination\tGateway\tFlags\tRefCnt\tUse\tMetric\tMask\n")
        f.write("wlan0\t00000000\t0101A8C0\t0003\t0\t0\t100\t00000000\n")

    hostfile = os.path.join(tmpdir, "hostname")
    with open(hostfile, "w") as f:
        f.write("curve-test\n")

    return {
        "CURVENET_SYSFS_DIR": sys_dir,
        "CURVENET_RFKILL_DEV": os.path.join(tmpdir, "no-dev-rfkill"),
        "CURVENET_RESOLV_CONF": resolv,
        "CURVENET_ROUTE_FILE": route,
        "CURVENET_HOSTNAME_FILE": hostfile,
    }


def make_mock_bluetoothctl(tmpdir):
    state_file = os.path.join(tmpdir, "bt_state")
    with open(state_file, "w") as f:
        f.write("power=yes\npairable=yes\ndiscoverable=no\nconn=no\ntrust=no\npaired=yes\n")
    script = os.path.join(tmpdir, "mock_bluetoothctl")
    with open(script, "w") as f:
        f.write(f"""#!/bin/sh
STATE="{state_file}"
. "$STATE"
save() {{
    cat >"$STATE" <<EOF
power=$power
pairable=$pairable
discoverable=$discoverable
conn=$conn
trust=$trust
paired=$paired
EOF
}}
if [ "$1" = "--timeout" ]; then
    shift 2
fi
case "$1" in
show)
    echo "Controller 66:55:44:33:22:11 (public)"
    echo "    Name: CurveBlueZ"
    echo "    Alias: CurveBlueZ"
    echo "    Powered: $power"
    echo "    Discoverable: $discoverable"
    echo "    Pairable: $pairable"
    echo "    Discovering: no"
    ;;
power)
    [ "$2" = "on" ] && power=yes || power=no
    save
    echo "Changing power $2 succeeded"
    ;;
pairable)
    [ "$2" = "on" ] && pairable=yes || pairable=no
    save
    ;;
discoverable)
    [ "$2" = "on" ] && discoverable=yes || discoverable=no
    save
    ;;
scan)
    echo "Discovery started"
    ;;
devices)
    echo "Device AA:BB:CC:DD:EE:10 Sony-WH1000XM5"
    echo "Device AA:BB:CC:DD:EE:20 ThinkPad-Mouse"
    ;;
info)
    if [ "$2" = "AA:BB:CC:DD:EE:10" ]; then
        echo "Device AA:BB:CC:DD:EE:10 (public)"
        echo "    Name: Sony-WH1000XM5"
        echo "    Icon: audio-headphones"
        echo "    Paired: $paired"
        echo "    Trusted: $trust"
        echo "    Connected: $conn"
        echo "    RSSI: 0xffffffc8 (-56)"
    else
        echo "Device AA:BB:CC:DD:EE:20 (random)"
        echo "    Name: ThinkPad-Mouse"
        echo "    Icon: input-mouse"
        echo "    Paired: no"
        echo "    Trusted: no"
        echo "    Connected: no"
        echo "    RSSI: 0xffffffba (-70)"
    fi
    ;;
pair)
    paired=yes; save; echo "Pairing successful"
    ;;
trust)
    trust=yes; save; echo "Changing $2 trust succeeded"
    ;;
untrust)
    trust=no; save
    ;;
connect)
    conn=yes; save; echo "Connection successful"
    ;;
disconnect)
    conn=no; save; echo "Successful disconnected"
    ;;
remove)
    paired=no; conn=no; save; echo "Device has been removed"
    ;;
esac
""")
    os.chmod(script, 0o755)
    return script


def run_pty_session(cmd, env, steps):
    """Run an ncursesw TUI in a real 80x24 PTY, send keystrokes, capture output."""
    master, slave = pty.openpty()
    winsize = struct.pack("HHHH", 24, 80, 0, 0)
    fcntl.ioctl(slave, termios.TIOCSWINSZ, winsize)

    full_env = os.environ.copy()
    full_env.update(env)
    full_env["TERM"] = "xterm-256color"

    proc = subprocess.Popen(
        cmd,
        stdin=slave,
        stdout=slave,
        stderr=slave,
        env=full_env,
        close_fds=True,
    )
    os.close(slave)

    captured = bytearray()

    def drain(dur):
        deadline = time.time() + dur
        while time.time() < deadline:
            r, _, _ = select.select([master], [], [], 0.05)
            if r:
                try:
                    chunk = os.read(master, 4096)
                    if not chunk:
                        break
                    captured.extend(chunk)
                except OSError:
                    break

    drain(0.30)
    for keys, wait_s in steps:
        os.write(master, keys)
        drain(wait_s)

    try:
        rc = proc.wait(timeout=3.0)
    except subprocess.TimeoutExpired:
        proc.kill()
        rc = proc.wait()
    finally:
        os.close(master)

    return rc, captured.decode("utf-8", errors="replace")


def make_mock_firewall(tmpdir):
    state_file = os.path.join(tmpdir, "fw_state")
    with open(state_file, "w") as f:
        f.write("loaded=0\nsvc=0\nreloads=0\n")
    conf_file = os.path.join(tmpdir, "nftables.conf")
    with open(conf_file, "w") as f:
        f.write("# mock nftables.conf\n")
    nft_dir = os.path.join(tmpdir, "nftables.d")
    os.makedirs(nft_dir, exist_ok=True)
    sv_link = os.path.join(tmpdir, "sv_nftables")

    mock_nft = os.path.join(tmpdir, "mock_nft")
    with open(mock_nft, "w") as f:
        f.write(f"""#!/bin/sh
STATE="{state_file}"
. "$STATE"
save() {{
    cat >"$STATE" <<EOF
loaded=$loaded
svc=$svc
reloads=$reloads
EOF
}}
case "$1" in
-f)
    loaded=1
    reloads=$((reloads + 1))
    save
    exit 0
    ;;
list)
    [ "$loaded" = "1" ] && exit 0 || exit 1
    ;;
delete)
    loaded=0
    save
    exit 0
    ;;
esac
exit 1
""")
    os.chmod(mock_nft, 0o755)

    mock_rsv = os.path.join(tmpdir, "mock_rsv")
    with open(mock_rsv, "w") as f:
        f.write(f"""#!/bin/sh
STATE="{state_file}"
SV="{sv_link}"
. "$STATE"
save() {{
    cat >"$STATE" <<EOF
loaded=$loaded
svc=$svc
reloads=$reloads
EOF
}}
case "$1" in
enable)
    svc=1
    : >"$SV"
    save
    exit 0
    ;;
disable)
    svc=0
    rm -f "$SV"
    save
    exit 0
    ;;
status)
    if [ "$svc" = "1" ]; then
        echo "nftables run"
        exit 0
    fi
    exit 3
    ;;
esac
exit 0
""")
    os.chmod(mock_rsv, 0o755)

    return {
        "CURVENET_NFT_BIN": mock_nft,
        "CURVENET_RSV_BIN": mock_rsv,
        "CURVENET_NFT_CONF": conf_file,
        "CURVENET_NFT_DIR": nft_dir,
        "CURVENET_NFT_SV": sv_link,
    }, state_file, nft_dir


def test_firewall_cli(base_env, tmpdir):
    # 1. Missing nft binary -> clear hint
    no_fw_env = base_env.copy()
    no_fw_env["CURVENET_NFT_BIN"] = ""
    no_fw_env["CURVENET_NFT_SV"] = os.path.join(tmpdir, "no_sv")
    r = subprocess.run([CURVENET, "firewall", "status"], env=no_fw_env,
                       capture_output=True, text=True, check=True)
    assert "N/A" in r.stdout
    assert "repoc-extra install nftables" in r.stdout
    r = subprocess.run([CURVENET, "firewall", "enable"], env=no_fw_env,
                       capture_output=True, text=True)
    assert r.returncode != 0
    assert "repoc-extra install nftables" in r.stderr

    # 2. Mock nft + rsv lifecycle
    fw_vars, state_file, nft_dir = make_mock_firewall(tmpdir)
    fw_env = base_env.copy()
    fw_env.update(fw_vars)

    r = subprocess.run([CURVENET, "firewall", "status"], env=fw_env,
                       capture_output=True, text=True, check=True)
    assert "Firewall : OFF" in r.stdout
    assert "SSH (22) : denied" in r.stdout

    r = subprocess.run([CURVENET, "firewall", "enable"], env=fw_env,
                       capture_output=True, text=True, check=True)
    assert "Firewall enabled" in r.stdout

    r = subprocess.run([CURVENET, "firewall", "status"], env=fw_env,
                       capture_output=True, text=True, check=True)
    assert "Firewall : ON" in r.stdout
    assert "Table    : loaded" in r.stdout
    assert "Service  : enabled" in r.stdout

    r = subprocess.run([CURVENET, "firewall", "allow-ssh"], env=fw_env,
                       capture_output=True, text=True, check=True)
    assert "allowed" in r.stdout
    ssh_file = os.path.join(nft_dir, "20-ssh.nft")
    assert os.path.isfile(ssh_file)
    with open(ssh_file) as f:
        assert "tcp dport 22 accept" in f.read()
    with open(state_file) as f:
        assert "reloads=2" in f.read()

    r = subprocess.run([CURVENET, "firewall", "deny-ssh"], env=fw_env,
                       capture_output=True, text=True, check=True)
    assert "denied" in r.stdout
    assert not os.path.exists(ssh_file)
    with open(state_file) as f:
        assert "reloads=3" in f.read()

    r = subprocess.run([CURVENET, "firewall", "disable"], env=fw_env,
                       capture_output=True, text=True, check=True)
    assert "Firewall disabled" in r.stdout
    r = subprocess.run([CURVENET, "firewall", "status"], env=fw_env,
                       capture_output=True, text=True, check=True)
    assert "Firewall : OFF" in r.stdout
    print("PASS: curvenet firewall CLI (N/A hint, enable, disable, allow-ssh, deny-ssh)")
    return fw_env


def test_netui_firewall_pty(fw_env):
    rc, out = run_pty_session(
        [NETUI],
        fw_env,
        [
            (b"f", 0.25),   # Enable firewall
            (b"\r", 0.20),  # Dismiss OK modal
            (b"S", 0.25),   # Allow SSH
            (b"\r", 0.20),  # Dismiss OK modal
            (b"f", 0.25),   # Disable firewall
            (b"\r", 0.20),  # Dismiss OK modal
            (b"q", 0.20),   # Quit
        ],
    )
    assert rc == 0, f"netui firewall PTY exited with {rc}"
    assert "Firewall: OFF" in out
    assert "Firewall enabled" in out
    assert "Inbound SSH (tcp/22) allowed" in out
    assert "SSH:ON" in out
    assert "Firewall disabled" in out
    print("PASS: netui interactive PTY firewall & SSH toggles")


def test_curvenet_cli(env, wpa):
    r = subprocess.run([CURVENET, "status"], env=env, capture_output=True, text=True, check=True)
    assert "curve-test" in r.stdout
    assert "192.168.1.1" in r.stdout
    assert "1.1.1.1" in r.stdout
    assert "wlan0" in r.stdout and "eth0" in r.stdout

    r = subprocess.run([CURVENET, "wifi", "list"], env=env, capture_output=True, text=True, check=True)
    assert "CurveWiFi-5G" in r.stdout and "WPA2/WPA3" in r.stdout
    assert "GuestOpen" in r.stdout and "Open" in r.stdout

    r = subprocess.run([CURVENET, "wifi", "connect", "CurveWiFi-5G", "supersecret99"],
                       env=env, capture_output=True, text=True, check=True)
    assert "CurveWiFi-5G" in r.stdout
    assert any("SET_NETWORK" in c and "supersecret99" in c for c in wpa.commands)
    assert any("SAVE_CONFIG" in c for c in wpa.commands)

    r = subprocess.run([CURVENET, "wifi", "disconnect"], env=env, capture_output=True, text=True, check=True)
    assert "Disconnected" in r.stdout
    assert wpa.state == "DISCONNECTED"

    r = subprocess.run([CURVENET, "wifi", "forget", "CurveWiFi-5G"],
                       env=env, capture_output=True, text=True, check=True)
    assert "Forgot 'CurveWiFi-5G'" in r.stdout

    r = subprocess.run([CURVENET, "radio", "wifi", "off"], env=env, capture_output=True, text=True, check=True)
    assert "off" in r.stdout
    r = subprocess.run([CURVENET, "radio", "wifi"], env=env, capture_output=True, text=True, check=True)
    assert r.stdout.strip() == "off"
    subprocess.run([CURVENET, "radio", "wifi", "on"], env=env, capture_output=True, text=True, check=True)

    r = subprocess.run([CURVENET, "hostname", "curve-workstation"], env=env, capture_output=True, text=True, check=True)
    assert "curve-workstation" in r.stdout
    print("PASS: curvenet CLI + mock wpa_supplicant socket + rfkill + hostname")


def test_curvebt_mgmt(env):
    r = subprocess.run([CURVEBT, "status"], env=env, capture_output=True, text=True, check=True)
    assert "Core-MGMT" in r.stdout
    assert "66:55:44:33:22:11" in r.stdout

    subprocess.run([CURVEBT, "power", "off"], env=env, capture_output=True, text=True, check=True)
    r = subprocess.run([CURVEBT, "status"], env=env, capture_output=True, text=True, check=True)
    assert "power=off" in r.stdout
    subprocess.run([CURVEBT, "power", "on"], env=env, capture_output=True, text=True, check=True)

    r = subprocess.run([CURVEBT, "scan", "1"], env=env, capture_output=True, text=True, check=True)
    assert "CurveHeadphones" in r.stdout and "Audio" in r.stdout
    assert "CurveKeyboard" in r.stdout and "Input" in r.stdout

    # Test interactive passkey confirmation over MGMT
    r = subprocess.run([CURVEBT, "pair", "AA:BB:CC:DD:EE:01"],
                       input="y\n", env=env, capture_output=True, text=True, check=True)
    assert "424242" in r.stdout
    assert "pair AA:BB:CC:DD:EE:01: ok" in r.stdout

    r = subprocess.run([CURVEBT, "remove", "AA:BB:CC:DD:EE:01"], env=env, capture_output=True, text=True, check=True)
    assert "remove AA:BB:CC:DD:EE:01: ok" in r.stdout
    print("PASS: curvebt pure-core 0BSD kernel MGMT backend")


def test_curvebt_bluez(env):
    r = subprocess.run([CURVEBT, "status"], env=env, capture_output=True, text=True, check=True)
    assert "BlueZ" in r.stdout
    assert "CurveBlueZ" in r.stdout

    r = subprocess.run([CURVEBT, "devices"], env=env, capture_output=True, text=True, check=True)
    assert "Sony-WH1000XM5" in r.stdout and "Audio" in r.stdout and "-56dBm" in r.stdout
    assert "ThinkPad-Mouse" in r.stdout and "Input" in r.stdout

    subprocess.run([CURVEBT, "trust", "AA:BB:CC:DD:EE:10"], env=env, capture_output=True, text=True, check=True)
    subprocess.run([CURVEBT, "connect", "AA:BB:CC:DD:EE:10"], env=env, capture_output=True, text=True, check=True)
    r = subprocess.run([CURVEBT, "devices"], env=env, capture_output=True, text=True, check=True)
    assert "[Paired][Trusted][Conn]" in r.stdout

    subprocess.run([CURVEBT, "disconnect", "AA:BB:CC:DD:EE:10"], env=env, capture_output=True, text=True, check=True)
    print("PASS: curvebt automatic BlueZ backend")


def test_netui_pty(env, wpa):
    # 1) Main menu -> Enter (Wi-Fi) -> Enter on CurveWiFi-5G -> type password -> Tab -> Space (Show password) -> Enter (OK) -> Enter (OK msg) -> q -> Down -> Enter (Interfaces) -> q -> q
    rc, out = run_pty_session(
        [NETUI],
        env,
        [
            (b"\r", 0.30),                  # Open Wi-Fi list
            (b"\r", 0.25),                  # Select CurveWiFi-5G -> passphrase modal
            (b"testpass1234", 0.15),        # Type passphrase
            (b"\t", 0.15),                  # Focus [ ] Show password
            (b" ", 0.15),                   # Toggle [X] Show password
            (b"\t", 0.10),                  # Focus < OK >
            (b"\r", 0.25),                  # Confirm connect
            (b"\r", 0.20),                  # Dismiss Connected box
            (b"q", 0.20),                   # Back to main menu
            (b"j", 0.15),                   # Move to Interfaces & IP status
            (b"\r", 0.25),                  # Open Interfaces view
            (b"q", 0.20),                   # Back to main menu
            (b"q", 0.20),                   # Quit
        ],
    )
    assert rc == 0, f"netui exited with {rc}"
    assert "Activate a Wi-Fi" in out
    assert "CurveWiFi-5G" in out
    assert "Show password" in out
    assert "testpass1234" in out  # verified Show Password revealed plaintext
    assert "Interfaces" in out and "wlan0" in out
    assert any("testpass1234" in c for c in wpa.commands)
    print("PASS: netui interactive PTY rendering, passphrase modal + Show Password toggle, navigation")


def test_bttui_pty_bluez(env):
    rc, out = run_pty_session(
        [BTTUI],
        env,
        [
            (b"p", 0.25),   # Power toggle off
            (b"p", 0.25),   # Power toggle on
            (b"\r", 0.25),  # Open device action menu on Sony-WH1000XM5
            (b"\r", 0.25),  # Connect
            (b"q", 0.20),   # Quit
        ],
    )
    assert rc == 0, f"bttui (BlueZ) exited with {rc}"
    assert "Bluetooth Manager" in out
    assert "[BlueZ]" in out
    assert "Sony-WH1000XM5" in out
    assert "[Audio]" in out
    print("PASS: bttui interactive PTY rendering & actions (BlueZ backend)")


def test_bttui_pty_mgmt(env):
    rc, out = run_pty_session(
        [BTTUI],
        env,
        [
            (b"s", 0.45),   # Start MGMT discovery & poll devices
            (b"s", 0.20),   # Stop scan
            (b"\r", 0.25),  # Open action menu on CurveHeadphones
            (b"j", 0.15),   # Move to Pair
            (b"\r", 0.30),  # Trigger Pair -> passkey confirm modal (424242)
            (b"y", 0.30),   # Confirm passkey Yes
            (b"q", 0.20),   # Quit
        ],
    )
    assert rc == 0, f"bttui (Core-MGMT) exited with {rc}"
    assert "[Core-MGMT]" in out
    assert "CurveHeadphones" in out
    assert "424242" in out
    print("PASS: bttui interactive PTY rendering, discovery & passkey modal (Core-MGMT backend)")


def main():
    tmpdir = tempfile.mkdtemp(prefix="curvenet-test-")
    try:
        base_env = os.environ.copy()
        base_env.update(make_mock_sysfs(tmpdir))
        wpa_dir = os.path.join(tmpdir, "wpa_ctrl")
        os.makedirs(wpa_dir)
        base_env["CURVENET_WPA_CTRL_DIR"] = wpa_dir

        wpa = MockWpaServer(wpa_dir, "wlan0")
        mgmt_sock = os.path.join(tmpdir, "bt_mgmt.sock")
        mgmt = MockMgmtServer(mgmt_sock)
        btctl = make_mock_bluetoothctl(tmpdir)

        try:
            # 1. CLI Wi-Fi + system + firewall tests
            test_curvenet_cli(base_env, wpa)
            fw_env = test_firewall_cli(base_env, tmpdir)

            # 2. CLI Core-MGMT Bluetooth tests
            mgmt_env = base_env.copy()
            mgmt_env["CURVEBT_BACKEND"] = "kernel"
            mgmt_env["CURVEBT_MGMT_SOCK"] = mgmt_sock
            test_curvebt_mgmt(mgmt_env)

            # 3. CLI BlueZ Bluetooth tests
            bz_env = base_env.copy()
            bz_env["CURVEBT_BACKEND"] = "bluez"
            bz_env["CURVEBT_BLUETOOTHCTL"] = btctl
            test_curvebt_bluez(bz_env)

            # 4. PTY TUI tests (netui + firewall + bttui on both backends)
            test_netui_pty(base_env, wpa)
            test_netui_firewall_pty(fw_env)
            test_bttui_pty_bluez(bz_env)
            test_bttui_pty_mgmt(mgmt_env)
        finally:
            wpa.close()
            mgmt.close()
    finally:
        shutil.rmtree(tmpdir, ignore_errors=True)

    print("ALL CURVENET/NETUI/CURVEBT/BTTUI TESTS PASSED")


if __name__ == "__main__":
    main()
