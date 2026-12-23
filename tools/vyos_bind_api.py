import json
import ssl
import urllib.request

BASE = "https://192.168.1.1"
KEY = "<VYOS_API_KEY>"
CTX = ssl.create_default_context()
CTX.check_hostname = False
CTX.verify_mode = ssl.CERT_NONE


def api(path, payload):
    req = urllib.request.Request(BASE + path, method="POST")
    req.add_header("Content-Type", "application/json")
    payload = dict(payload)
    payload["key"] = KEY  # VyOS 1.4 要求 key 放在 body 里
    body = json.dumps(payload).encode()
    try:
        with urllib.request.urlopen(req, body, timeout=60, context=CTX) as r:
            return r.status, r.read().decode()[:300]
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode()[:400]


SUB = ["service", "dhcp-server", "shared-network-name", "LAN", "subnet", "192.168.1.0/24",
       "static-mapping", "MideaBridge"]

print("ip  ->", api("/configure", {"op": "set", "path": SUB + ["ip-address", "192.168.1.47"]}))
print("mac ->", api("/configure", {"op": "set", "path": SUB + ["mac", "<MAC>"]}))
print("save->", api("/config-file", {"op": "save"}))
