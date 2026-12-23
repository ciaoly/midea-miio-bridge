import base64
import json
import os
import time
import urllib.error
import urllib.request

ESP_BASE = os.environ.get("ESP_BASE", ESP_BASE)
HA_BASE = os.environ.get("HA_BASE", HA_BASE)
AUTH = base64.b64encode(
    ("admin:" + os.environ.get("ESP_WEB_PASSWORD", "")).encode()).decode()
TOK = os.environ.get("HA_TOKEN", "")


def esp(p, method="GET", data=None, ctype=None, noauth=False):
    r = urllib.request.Request(ESP_BASE + p, method=method, data=data)
    if not noauth:
        r.add_header("Authorization", "Basic " + AUTH)
    if ctype:
        r.add_header("Content-Type", ctype)
    try:
        with urllib.request.urlopen(r, timeout=15) as x:
            return x.status, x.read().decode("utf-8", "replace")
    except urllib.error.HTTPError as e:
        return e.code, e.read(200).decode("utf-8", "replace")


def ha(path, method="GET", data=None):
    r = urllib.request.Request(HA_BASE + path, method=method,
                               data=(json.dumps(data).encode() if data else None))
    r.add_header("Authorization", "Bearer " + TOK)
    if data:
        r.add_header("Content-Type", "application/json")
    with urllib.request.urlopen(r, timeout=25) as x:
        return x.read().decode("utf-8", "replace")


def state(eid):
    return json.loads(ha("/api/states/" + eid))


print("=== A. security ===")
c, b = esp("/log")
print("  /log contains jwt prefix:", "YES-LEAK" if "eyJ" in b else "NO (ok)")
c, b = esp("/diag")
print("  /diag contains jwt prefix:", "YES-LEAK" if "eyJ" in b else "NO (ok)")
c, b = esp("/hook?k=wrong", "POST", b"{}", "application/json", noauth=True)
print("  /hook wrong key ->", c, "(expect 403)")
c, b = esp("/hook", "POST", b"{}", "application/json", noauth=True)
print("  /hook no key    ->", c, "(expect 403)")

print()
print("=== B. control direction: MiHome -> Midea (via webhook) ===")
before = state("climate.000000000000000_climate")["attributes"].get("temperature")
print("  Midea temp before:", before)
ha("/api/services/climate/set_temperature", "POST",
   {"entity_id": "climate.xiaomi_cn_000000000_m28", "temperature": 26.5})
time.sleep(6)
after = state("climate.000000000000000_climate")["attributes"].get("temperature")
print("  Midea temp after 26.5 ->", after, "(ok)" if after == 26.5 else "(FAIL)")

print()
print("=== C. state direction: Midea -> MiHome (via rest_command /hook) ===")
ha("/api/services/climate/set_temperature", "POST",
   {"entity_id": "climate.000000000000000_climate", "temperature": 27.0})
time.sleep(6)
mj = state("climate.xiaomi_cn_000000000_m28")["attributes"].get("temperature")
print("  Midea set 27.0 -> MiHome temp =", mj, "(ok)" if mj == 27 else "(FAIL)")

print()
print("=== D. module uart ===")
c, b = esp("/test/module", "POST")
print("  test/module ->", c, b.encode("ascii", "replace").decode()[:80])
c, b = esp("/log")
rx = [l for l in b.splitlines() if l.startswith("[RX]") and "down none" not in l and "down light" not in l]
print("  recent RX (non-noise):", rx[-4:])
