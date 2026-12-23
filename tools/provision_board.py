#!/usr/bin/env python3
"""Provision the bridge firmware over its serial CLI.

usage: python provision_board.py <PORT> <SSID> <WIFI_PASS> <HA_URL> <HA_TOKEN> <PREFIX> [HOOK]
"""
import sys
import time

import serial


def main():
    if len(sys.argv) < 7:
        print(__doc__)
        return 1
    port, ssid, wpass, ha_url, token, prefix = sys.argv[1:7]
    hook = sys.argv[7] if len(sys.argv) > 7 else "<HOOK_KEY>"

    s = serial.Serial(port, 115200, timeout=0.3, rtscts=False, dsrdtr=False)
    time.sleep(0.5)
    s.read(65536)
    cmds = [
        f"set ssid {ssid}",
        f"set pass {wpass}",
        f"set ha_url {ha_url}",
        f"set ha_token {token}",
        f"set prefix {prefix}",
        f"set model m28",
        f"set hook {hook}",
        "save",
        "get",
    ]
    for c in cmds:
        s.write((c + "\r").encode())
        s.flush()
        time.sleep(0.35)
    time.sleep(1.2)
    out = s.read(65536).decode("utf-8", "replace")
    for line in out.splitlines():
        if any(k in line for k in ("[cli]", "ssid=", "token_len", "已保存")):
            print(line[:160].encode("ascii", "replace").decode())
    s.write(b"reboot\r")
    s.flush()
    print("--- reboot sent ---")
    s.close()
    return 0


sys.exit(main())
