// Midea AC  <->  Mi Home AC module bridge  (ESP32-S3)
//
// Data paths
//   米家 App / 云端 -> 模组 -> UART "down set_properties ..." -> 这里 -> HA REST 服务调用
//   美的状态变化 -> HA 自动化 -> webhook POST /hook -> 这里 -> UART "properties_changed ..."
//
// Wire: module business UART 115200 8N1, ASCII lines terminated by CR.
#include <Arduino.h>

#include <ArduinoJson.h>
#include <ESPmDNS.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <Update.h>
#include <WebServer.h>
#include <WiFi.h>
#include <mbedtls/aes.h>
#include <mbedtls/base64.h>
#include <mbedtls/sha256.h>

#include "webui.h"

#ifndef MIOT_RX_PIN
#define MIOT_RX_PIN 9
#endif
#ifndef MIOT_TX_PIN
#define MIOT_TX_PIN 10
#endif

static const uint32_t MIOT_BAUD = 115200;
static const uint32_t POLL_MS = 300;
static const char *MCU_VERSION = "0264";

// ---------------------------------------------------------------- config ----
// 敏感字段用片载 AES-128-CBC 加密后再进 NVS；密钥由 eFuse MAC 派生。
// 说明：这不是抗执着攻击者的方案（拿到固件+设备仍可解），但能阻止随手
// 读 flash / 拷 NVS 把 token 拿走，且不需要烧 eFuse、不影响 OTA。
static void deriveKey(uint8_t out[16]) {
  char seed[64];
  snprintf(seed, sizeof(seed), "%012llX|midea-bridge|v1", (unsigned long long)ESP.getEfuseMac());
  uint8_t hash[32];
  mbedtls_sha256((const unsigned char *)seed, strlen(seed), hash, 0);
  memcpy(out, hash, 16);
}

static String b64Enc(const uint8_t *d, size_t n) {
  size_t olen = 0;
  uint8_t *out = (uint8_t *)malloc(n * 2 + 8);
  if (!out) return "";
  if (mbedtls_base64_encode(out, n * 2 + 8, &olen, d, n) != 0) {
    free(out);
    return "";
  }
  String s((char *)out, olen);
  free(out);
  return s;
}

static String encryptStr(const String &plain) {
  if (!plain.length()) return "";
  uint8_t key[16];
  deriveKey(key);
  size_t len = plain.length();
  size_t plen = ((len + 15) / 16) * 16;
  uint8_t *buf = (uint8_t *)calloc(plen + 16, 1);
  if (!buf) return "";
  for (int i = 0; i < 16; i++) buf[i] = (uint8_t)esp_random();  // IV
  memcpy(buf + 16, plain.c_str(), len);
  mbedtls_aes_context ctx;
  mbedtls_aes_init(&ctx);
  mbedtls_aes_setkey_enc(&ctx, key, 128);
  uint8_t iv[16];
  memcpy(iv, buf, 16);
  mbedtls_aes_crypt_cbc(&ctx, MBEDTLS_AES_ENCRYPT, plen, iv, buf + 16, buf + 16);
  mbedtls_aes_free(&ctx);
  String out = b64Enc(buf, plen + 16);
  free(buf);
  return out;
}

static String decryptStr(const String &b64) {
  if (b64.length() < 24) return "";
  uint8_t key[16];
  deriveKey(key);
  size_t olen = 0;
  uint8_t *raw = (uint8_t *)malloc(b64.length());
  if (!raw) return "";
  if (mbedtls_base64_decode(raw, b64.length(), &olen, (const uint8_t *)b64.c_str(), b64.length()) != 0 ||
      olen <= 16 || (olen % 16) != 0) {
    free(raw);
    return "";
  }
  uint8_t iv[16];
  memcpy(iv, raw, 16);
  mbedtls_aes_context ctx;
  mbedtls_aes_init(&ctx);
  mbedtls_aes_setkey_dec(&ctx, key, 128);
  mbedtls_aes_crypt_cbc(&ctx, MBEDTLS_AES_DECRYPT, olen - 16, iv, raw + 16, raw + 16);
  mbedtls_aes_free(&ctx);
  String s((char *)(raw + 16));  // 零填充截断
  free(raw);
  return s;
}

struct Config {
  String ssid, pass, haUrl, haToken, webhook, prefix, hookKey, webPass, model;
};
static Config cfg;
static Preferences prefs;
static const char *NVS_NS = "mbridge";

static void loadConfig() {
  prefs.begin(NVS_NS, true);
  cfg.ssid = prefs.getString("ssid", "");
  cfg.pass = prefs.getString("pass", "");
  cfg.haUrl = prefs.getString("ha_url", "http://192.168.1.1:8123");
  cfg.prefix = prefs.getString("prefix", "");
  cfg.hookKey = prefs.getString("hook", "");
  cfg.webPass = prefs.getString("webpass", "");
  cfg.model = prefs.getString("model", "m28");
  cfg.webhook = prefs.getString("webhook", "");
  cfg.haToken = decryptStr(prefs.getString("ha_token_enc", ""));
  if (cfg.haToken.isEmpty()) cfg.haToken = prefs.getString("ha_token", "");  // 兼容明文旧值
  if (cfg.webhook.length()) cfg.haToken = "";  // webhook 模式：不再用令牌
  prefs.end();
}

static void storeConfig() {
  prefs.begin(NVS_NS, false);
  prefs.putString("ssid", cfg.ssid);
  prefs.putString("pass", cfg.pass);
  prefs.putString("ha_url", cfg.haUrl);
  prefs.putString("webhook", cfg.webhook);
  if (cfg.haToken.length()) prefs.putString("ha_token_enc", encryptStr(cfg.haToken));
  else prefs.remove("ha_token_enc");
  prefs.remove("ha_token");  // 不再保留明文
  prefs.putString("prefix", cfg.prefix);
  prefs.putString("hook", cfg.hookKey);
  prefs.putString("webpass", cfg.webPass);
  prefs.putString("model", cfg.model);
  prefs.end();
}

// ------------------------------------------------------------------- log ----
static const int LOG_LINES = 100;
static String logRing[LOG_LINES];
static int logPos = 0;

static void logLine(const String &s) {
  Serial.println(s);
  logRing[logPos] = s;
  logPos = (logPos + 1) % LOG_LINES;
}

static void logf(const char *fmt, ...) {
  char buf[220];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  logLine(String(buf));
}

// ------------------------------------------------------- miot props (UART) ---
struct Prop {
  uint8_t siid, piid;
  char val[16];
};
static Prop props[] = {
    {2, 1, "true"},   {2, 2, "2"},      {2, 4, "26.0"}, {2, 7, "false"},
    {2, 9, "false"},  {2, 10, "false"}, {2, 11, "false"}, {2, 12, "false"},
    {2, 14, "0"},     {2, 17, "false"}, {2, 19, "false"}, {2, 20, "0"},
    {2, 21, "0"},     {2, 22, "0"},     {2, 23, "2"},
    {3, 2, "0"},      {3, 3, "false"},  {3, 4, "false"}, {3, 6, "0"},
    {4, 7, "25.0"},   {4, 9, "-4003"},
    {5, 1, "true"},   {6, 1, "true"},
    {8, 4, "0"},      {8, 5, "0"},      {8, 7, "false"},
    {9, 1, "\"0\""},  {9, 2, "\"0\""},
    {10, 1, "0"},     {10, 3, "\"0\""},  {10, 6, "\"0\""},
    {10, 16, "0"},    {10, 18, "false"},
    {14, 1, "false"}, {14, 2, "0"},     {14, 5, "0"},
    {20, 1, "0.0"},
    {21, 1, "100"},   {22, 1, "100"},   {24, 1, "100"},
    {25, 1, "3"},     {25, 2, "3"},     {25, 3, "false"},
    {25, 4, "false"}, {25, 5, "false"}, {25, 6, "false"},
    {25, 7, "false"}, {25, 9, "false"},
    {28, 1, "0"},     {30, 2, "false"},
};
static const size_t PROP_COUNT = sizeof(props) / sizeof(props[0]);

static Prop *findProp(uint8_t siid, uint8_t piid) {
  for (size_t i = 0; i < PROP_COUNT; i++)
    if (props[i].siid == siid && props[i].piid == piid) return &props[i];
  return nullptr;
}

static bool setPropLocal(uint8_t siid, uint8_t piid, const String &v, bool mark) {
  Prop *p = findProp(siid, piid);
  if (!p) return false;
  // 保留引号：字符串型属性（如 9.1 自清洁）的线格式必须带引号
  snprintf(p->val, sizeof(p->val), "%s", v.c_str());
  return true;
}

static void uartSend(const String &s) {
  Serial1.print(s);
  Serial1.write('\r');
  logf("[TX] %s", s.c_str());
}

// 分块推送：模组的行缓冲有限，一次推 6 项以内更保险
static void pushAll() {
  String out = "properties_changed";
  int n = 0;
  for (size_t i = 0; i < PROP_COUNT; i++) {
    if (strcmp(props[i].val, "-4003") == 0) continue;  // 不支持的不上报
    out += " ";
    out += props[i].siid;
    out += " ";
    out += props[i].piid;
    out += " ";
    out += props[i].val;
    if (++n >= 6) {
      uartSend(out);
      out = "properties_changed";
      n = 0;
    }
  }
  if (n) uartSend(out);
}

// --------------------------------------------------------------- HA REST ----
// HTTPClient proved unreliable for the 183-char bearer token here, so we speak
// plain HTTP/1.1 over a raw socket where every byte is under our control.
static bool haSplitUrl(String *host, uint16_t *port, String *base) {
  String u = cfg.haUrl;
  if (!u.startsWith("http://")) return false;
  u = u.substring(7);
  int slash = u.indexOf('/');
  String hostport = slash >= 0 ? u.substring(0, slash) : u;
  *base = slash >= 0 ? u.substring(slash) : "";
  int colon = hostport.indexOf(':');
  if (colon >= 0) {
    *host = hostport.substring(0, colon);
    *port = (uint16_t)hostport.substring(colon + 1).toInt();
  } else {
    *host = hostport;
    *port = 80;
  }
  return host->length() > 0;
}

static int haRequest(const char *method, const String &path, const String &body, String *resp,
                    uint16_t timeoutMs = 5000) {
  String host, base;
  uint16_t port = 80;
  if (!haSplitUrl(&host, &port, &base)) return -1;
  WiFiClient c;
  c.setTimeout(timeoutMs);
  if (!c.connect(host.c_str(), port)) {
    logf("[HA] 连接 %s:%u 失败", host.c_str(), port);
    return -1;
  }
  String req = String(method) + " " + path + " HTTP/1.1\r\n";
  req += "Host: " + host + ":" + String(port) + "\r\n";
  if (cfg.haToken.length()) req += "Authorization: Bearer " + cfg.haToken + "\r\n";
  req += "Accept: application/json\r\n";
  if (body.length()) req += "Content-Type: application/json\r\n";
  req += "Content-Length: " + String(body.length()) + "\r\n";
  req += "Connection: close\r\n\r\n";
  if (body.length()) req += body;
  c.print(req);

  // Read status line + headers, then the body.
  String all;
  unsigned long t0 = millis();
  while (millis() - t0 < timeoutMs) {
    while (c.available()) all += (char)c.read();
    if (!c.connected() && !c.available()) break;
    delay(5);
  }
  c.stop();
  int code = -1;
  if (all.startsWith("HTTP/")) {
    int sp1 = all.indexOf(' ');
    code = all.substring(sp1 + 1, sp1 + 4).toInt();
  }
  int bodyAt = all.indexOf("\r\n\r\n");
  if (resp) *resp = bodyAt >= 0 ? all.substring(bodyAt + 4) : all;
  return code;
}

// 通过 HA 的 webhook 触发命令（无需任何 HA 凭证，webhook_id 只能触发那一条自动化）
static bool haService(const String &domain, const String &service, const String &json) {
  if (cfg.webhook.isEmpty()) {
    logf("[HA] webhook 未配置，无法下发 %s.%s", domain.c_str(), service.c_str());
    return false;
  }
  String body = "{\"domain\":\"" + domain + "\",\"service\":\"" + service + "\",\"data\":" + json + "}";
  int code = haRequest("POST", "/api/webhook/" + cfg.webhook, body, nullptr);
  logf("[HA] webhook %s.%s -> %d", domain.c_str(), service.c_str(), code);
  return code >= 200 && code < 300;
}

static String ent(const char *domain, const String &suffix) {
  return String(domain) + "." + cfg.prefix + "_" + suffix;
}

static bool haSwitch(const String &suffix, bool on) {
  String body = "{\"entity_id\":\"" + ent("switch", suffix) + "\"}";
  return haService("switch", on ? "turn_on" : "turn_off", body);
}

static bool haSelect(const String &domain, const String &suffix, const String &option) {
  String body = "{\"entity_id\":\"" + ent(domain.c_str(), suffix) + "\",\"option\":\"" + option + "\"}";
  return haService(domain, "select_option", body);
}

// 米家 -> 美的 的写操作；返回 false 表示 HA 调用失败（应回 -4004 而不是假成功）
static bool applyToMidea(uint8_t siid, uint8_t piid, const String &v) {
  String body;
  bool ok = true;
  if (siid == 2 && piid == 1) {  // 开关
    body = "{\"entity_id\":\"" + ent("climate", "climate") + "\"}";
    ok = haService("climate", (v == "true" || v == "1") ? "turn_on" : "turn_off", body);
  } else if (siid == 2 && piid == 2) {  // 模式
    int m = v.toInt();
    const char *mode = m == 2 ? "cool" : m == 3 ? "dry" : m == 4 ? "fan_only" : m == 5 ? "heat" : "off";
    body = "{\"entity_id\":\"" + ent("climate", "climate") + "\",\"hvac_mode\":\"" + mode + "\"}";
    ok = haService("climate", "set_hvac_mode", body);
  } else if (siid == 2 && piid == 4) {  // 温度（美的上限 30）
    float t = v.toFloat();
    if (t > 30.0f) t = 30.0f;
    char tmp[24];
    snprintf(tmp, sizeof(tmp), "%.1f", t);
    body = "{\"entity_id\":\"" + ent("climate", "climate") + "\",\"temperature\":" + tmp + "}";
    ok = haService("climate", "set_temperature", body);
  } else if (siid == 3 && piid == 2) {  // 风档 1..5 -> silent..full
    static const char *tbl[] = {"auto", "silent", "low", "medium", "high", "full"};
    int lv = v.toInt();
    if (lv < 0) lv = 0;
    if (lv > 5) lv = 5;
    body = "{\"entity_id\":\"" + ent("climate", "climate") + "\",\"fan_mode\":\"" + tbl[lv] + "\"}";
    ok = haService("climate", "set_fan_mode", body);
  } else if (siid == 3 && piid == 3) {
    ok = haSwitch("swing_horizontal", v == "true");
  } else if (siid == 3 && piid == 4) {
    ok = haSwitch("swing_vertical", v == "true");
  } else if (siid == 3 && piid == 6) {  // 3.6 定向风: 0关 1天幕 2吹上顶 3中顶 4吹下顶 5地毯(防直吹) 6环绕(自然风) 7偏上 8偏下
    int a = v.toInt();
    if (a == 5) {
      haSwitch("indirect_wind", v != "0");
      haSwitch("natural_wind", false);
      haSelect("select", "wind_ud_angle", "off");
    } else if (a == 6) {
      haSwitch("natural_wind", true);
      haSwitch("indirect_wind", false);
      haSelect("select", "wind_ud_angle", "off");
    } else {
      haSwitch("indirect_wind", false);
      haSwitch("natural_wind", false);
      static const char *ang[] = {"off", "up", "up_mid", "middle", "down_mid", "down"};
      int idx = a == 1 ? 1 : a == 2 ? 2 : a == 3 ? 3 : a == 4 ? 4 : a == 7 ? 1 : a == 8 ? 5 : 0;
      haSelect("select", "wind_ud_angle", ang[idx]);
    }
  } else if (siid == 2 && piid == 7) {
    ok = haSwitch("comfort_mode", v == "true");   // 米家 ECO = 美的 舒省模式
  } else if (siid == 2 && piid == 9) {
    ok = haSwitch("aux_heating", v == "true");
  } else if (siid == 2 && piid == 10) {
    ok = haSwitch("dry", v == "true");
  } else if (siid == 2 && piid == 11) {
    ok = haSwitch("sleep_mode", v == "true");
  } else if (siid == 2 && piid == 12) {
    ok = haSwitch("breezeless", v == "true");     // 柔风 = 无风感
  } else if (siid == 2 && piid == 17) {
    ok = haSwitch("anion", v == "true");          // 净化 = 负离子
  } else if (siid == 5 && piid == 1) {
    ok = haSwitch("prompt_tone", v == "true");
  } else if (siid == 6 && piid == 1) {
    ok = haSwitch("screen_display", v == "true");
  } else if (siid == 9 && piid == 1) {
    ok = haSwitch("self_clean", v == "1" || v == "true");
  } else if (siid == 14 && piid == 1) {
    body = "{\"entity_id\":\"" + ent("fan", "fresh_air") + "\"}";
    ok = haService("fan", v == "true" ? "turn_on" : "turn_off", body);
  } else if (siid == 14 && piid == 5) {  // 新风档 1抵挡 2中 3高 4强劲 5max 0自动
    static const char *lv[] = {"medium", "low", "medium", "high", "full", "full"};
    int n = v.toInt();
    if (n < 0) n = 0;
    if (n > 5) n = 5;
    body = "{\"entity_id\":\"" + ent("fan", "fresh_air") + "\",\"preset_mode\":\"" + lv[n] + "\"}";
    ok = haService("fan", "set_preset_mode", body);
  }
  return ok;
}

// HA webhook -> 米家 的属性更新
static void applyFromHa(JsonDocument &doc) {
  String changed;
  auto put = [&](uint8_t siid, uint8_t piid, const String &v) {
    char old[16];
    Prop *p = findProp(siid, piid);
    if (!p) return;
    snprintf(old, sizeof(old), "%s", p->val);
    if (!setPropLocal(siid, piid, v, false)) return;
    if (strcmp(old, p->val) != 0) {
      changed += " ";
      changed += siid;
      changed += " ";
      changed += piid;
      changed += " ";
      changed += p->val;
    }
  };

  if (doc["power"].is<const char *>()) put(2, 1, String(doc["power"].as<const char *>()) == "on" ? "true" : "false");
  if (doc["mode"].is<const char *>()) {
    String m = doc["mode"].as<const char *>();
    int code = m == "cool" ? 2 : m == "dry" ? 3 : m == "fan_only" ? 4 : m == "heat" ? 5 : 6;
    if (m == "auto") {  // 米家无自动：按室温与设定温度决定显示制冷/制热
      float cur = doc["current_temp"] | 0.0f;
      float tgt = doc["temp"] | 26.0f;
      code = cur >= tgt ? 2 : 5;
    }
    put(2, 2, String(code));
  }
  if (doc["temp"].is<float>() || doc["temp"].is<int>()) {
    char tmp[16];
    snprintf(tmp, sizeof(tmp), "%.1f", doc["temp"].as<float>());
    put(2, 4, tmp);
  }
  if (doc["current_temp"].is<float>() || doc["current_temp"].is<int>()) {
    char tmp[16];
    snprintf(tmp, sizeof(tmp), "%.1f", doc["current_temp"].as<float>());
    put(4, 7, tmp);
  }
  if (doc["fan"].is<const char *>()) {
    String f = doc["fan"].as<const char *>();
    int lv = f == "auto" ? 0 : f == "silent" ? 1 : f == "low" ? 2 : f == "medium" ? 3 : f == "high" ? 4 : 5;
    put(3, 2, String(lv));
  }
  if (doc["fresh_on"].is<const char *>())
    put(14, 1, String(doc["fresh_on"].as<const char *>()) == "on" ? "true" : "false");
  if (doc["fresh_mode"].is<const char *>()) {
    String f = doc["fresh_mode"].as<const char *>();
    int lv = f == "silent" || f == "low" ? 1 : f == "medium" ? 2 : f == "high" ? 3 : f == "full" ? 4 : 0;
    put(14, 5, String(lv));
  }
  struct { const char *key; uint8_t siid, piid; } sw[] = {
      {"swing_v", 3, 4}, {"swing_h", 3, 3}, {"eco", 2, 7}, {"heater", 2, 9},
      {"dryer", 2, 10}, {"sleep", 2, 11}, {"breezeless", 2, 12}, {"anion", 2, 17},
      {"prompt_tone", 5, 1}, {"screen", 6, 1},
  };
  for (auto &s : sw) {
    if (doc[s.key].is<const char *>())
      put(s.siid, s.piid, String(doc[s.key].as<const char *>()) == "on" ? "true" : "false");
  }
  if (doc["self_clean"].is<const char *>())
    put(9, 1, String(doc["self_clean"].as<const char *>()) == "on" ? "\"1\"" : "\"0\"");

  if (changed.length() > 1) {
    uartSend(String("properties_changed") + changed);
  } else {
    logLine("[..] webhook 收到但状态无变化");
  }
}

// 开机从 HA 拉真实状态（只读，不会操作空调）
static bool fetchHaState(JsonDocument &combined) {
  if (cfg.haToken.isEmpty() || cfg.prefix.isEmpty()) return false;
  struct Item {
    const char *domain;
    const char *suffix;
  } items[] = {{"climate", "climate"}, {"fan", "fresh_air"}};
  bool any = false;
  for (auto &it : items) {
    String body;
    int code = haRequest("GET", "/api/states/" + ent(it.domain, it.suffix), "", &body, 1500);
    if (code != 200) continue;
    JsonDocument d;
    if (deserializeJson(d, body)) continue;
    const char *st = d["state"] | "";
    JsonObject a = d["attributes"].as<JsonObject>();
    if (!strcmp(it.domain, "climate")) {
      combined["power"] = strcmp(st, "off") ? "on" : "off";
      combined["mode"] = st;
      if (a["temperature"].is<float>() || a["temperature"].is<int>()) combined["temp"] = a["temperature"].as<float>();
      if (a["current_temperature"].is<float>() || a["current_temperature"].is<int>())
        combined["current_temp"] = a["current_temperature"].as<float>();
      if (a["fan_mode"].is<const char *>()) combined["fan"] = a["fan_mode"].as<const char *>();
    } else {
      combined["fresh_on"] = st;
      if (a["preset_mode"].is<const char *>()) combined["fresh_mode"] = a["preset_mode"].as<const char *>();
    }
    any = true;
  }
  return any;
}

static void seedFromHa() {
  JsonDocument d;
  if (!fetchHaState(d)) return logLine("[seed] 未能从 HA 读取状态");
  applyFromHa(d);
  logLine("[seed] 已从 HA 同步初始状态");
}

// 周期只读同步：保留给手动调用（默认不启用，状态同步走 HA 自动化 webhook）
static void pollFromHa() {
  JsonDocument d;
  if (!fetchHaState(d)) return;
  applyFromHa(d);
}

// ------------------------------------------------------------ UART handle ---
static String line;
static String pendingQuery;
static unsigned long lastPoll = 0, polls = 0;
static unsigned long lastHookAt = 0;  // 收到 webhook 后短暂停掉轮询
static unsigned long lastStaRetry = 0;

static void queryModule(const char *cmd) {
  pendingQuery = cmd;
  uartSend(cmd);
}

static int tokenize(const String &s, String *out, int max) {
  int n = 0, i = 0;
  while (i < (int)s.length() && n < max) {
    while (i < (int)s.length() && s[i] == ' ') i++;
    int start = i;
    while (i < (int)s.length() && s[i] != ' ') i++;
    if (i > start) out[n++] = s.substring(start, i);
  }
  return n;
}

static void handleDown(const String &l) {
  String t[64];
  int n = tokenize(l, t, 64);
  if (n < 2 || t[0] != "down") return;
  const String &method = t[1];

  if (method == "MIIO_mcu_version_req") {
    uartSend(String("mcu_version ") + MCU_VERSION);
  } else if (method == "MIIO_model_req") {
    uartSend(String("model xiaomi.aircondition.") + cfg.model);
  } else if (method == "MIIO_net_change") {
    // notification only
  } else if (method == "get_properties") {
    String out = "result";
    for (int i = 2; i + 1 < n; i += 2) {
      uint8_t s = t[i].toInt(), p = t[i + 1].toInt();
      Prop *pr = findProp(s, p);
      out += " " + String(s) + " " + String(p);
      out += (pr && strcmp(pr->val, "-4003") != 0) ? String(" 0 ") + pr->val : String(" -4003");
    }
    uartSend(out);
  } else if (method == "set_properties") {
    String out = "result";
    for (int i = 2; i + 2 < n; i += 3) {
      uint8_t s = t[i].toInt(), p = t[i + 1].toInt();
      String v = t[i + 2];
      bool known = findProp(s, p) != nullptr;
      bool applied = true;
      if (known) {
        applied = applyToMidea(s, p, v);
        // 本地状态同步更新，否则回推的 properties_changed 会把 App 上的值刷回旧值
        String norm = v;
        if ((s == 2 && p == 4) || (s == 4 && p == 7)) {
          char b[16];
          snprintf(b, sizeof(b), "%.1f", v.toFloat());
          norm = b;
        }
        setPropLocal(s, p, norm, true);
      }
      out += " " + String(s) + " " + String(p);
      out += !known ? " -4003" : (applied ? " 0" : " -4004");
      logf("[SET] %u.%u = %s%s", s, p, v.c_str(),
           !known ? " (不支持)" : (applied ? "" : " (HA 调用失败)"));
    }
    uartSend(out);
    pushAll();  // 用新值回推确认
  } else if (method == "update_fw") {
    uartSend("result \"busy\"");
  } else if (method == "none" || method == "light" || method == "hall" ||
             method == "miIO.get_powermode") {
    // 该固件世代的噪声通知
  } else {
    logf("[?] 未处理: %s", method.c_str());
    uartSend("error \"unsupported MIoT method\" -5001");
  }
}

// ------------------------------------------------------------------ WiFi ----
static WebServer server(80);
static bool apMode = false;
static String apSsid;
static String modNet = "-", modVersion = "-";

static String hostname() {
  uint8_t mac[6];
  WiFi.macAddress(mac);
  char buf[24];
  snprintf(buf, sizeof(buf), "midea-bridge-%02x%02x", mac[4], mac[5]);
  return String(buf);
}

static void startNetwork() {
  WiFi.persistent(false);
  if (cfg.ssid.length()) {
    WiFi.mode(WIFI_STA);
    WiFi.setHostname(hostname().c_str());
    WiFi.begin(cfg.ssid.c_str(), cfg.pass.c_str());
    logf("[wifi] 连接 %s ...", cfg.ssid.c_str());
    unsigned long t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) delay(200);
  }
  if (WiFi.status() == WL_CONNECTED) {
    logf("[wifi] 已连接 IP=%s", WiFi.localIP().toString().c_str());
    apMode = false;
  } else {
    apMode = true;
    apSsid = "MideaBridge-" + hostname().substring(hostname().length() - 4);
    WiFi.mode(WIFI_AP);
    WiFi.softAP(apSsid.c_str());  // 开放热点，仅用于配网
    logf("[wifi] 未连上路由器，开启热点 %s", apSsid.c_str());
  }
  MDNS.begin(hostname().c_str());
  MDNS.addService("http", "tcp", 80);
}

// ------------------------------------------------------------- web server ----
static String defaultWebPass();

static bool authed() {
  // 永远需要认证：未设密码时用一个由 MAC 派生的默认密码，避免局域网裸奔
  String pw = cfg.webPass.length() ? cfg.webPass : defaultWebPass();
  return server.authenticate("admin", pw.c_str());
}

static String defaultWebPass() {
  uint8_t mac[6];
  WiFi.macAddress(mac);
  char b[16];
  snprintf(b, sizeof(b), "mb%02x%02x%02x%02x", mac[2], mac[3], mac[4], mac[5]);
  return String(b);
}

static String maskToken() {
  if (cfg.haToken.isEmpty()) return "<span class='warn'>未配置</span>";
  return "<span class='ok'>已保存 " + cfg.haToken.substring(0, 8) + "…" +
         cfg.haToken.substring(cfg.haToken.length() - 6) + "</span>";
}

static String renderPage() {
  String h = FPSTR(PAGE_HTML);
  h.replace("%SSID%", cfg.ssid);
  h.replace("%HAURL%", cfg.haUrl);
  h.replace("%PREFIX%", cfg.prefix);
  h.replace("%HOOK%", cfg.hookKey);
  h.replace("%MODEL%", cfg.model);
  h.replace("%WEBHOOK%", cfg.webhook);
  h.replace("%APSSID%", apSsid.isEmpty() ? "MideaBridge-XXXX" : apSsid);
  h.replace("%TOKHINT%", cfg.webhook.length() ? "<span class='ok'>已配置</span>" : "<span class='warn'>未配置</span>");
  return h;
}

static void handleRoot() {
  if (!authed()) return server.requestAuthentication();
  server.send(200, "text/html; charset=utf-8", renderPage());
}

static void handleSave() {
  if (!authed()) return server.requestAuthentication();
  if (server.hasArg("ssid")) cfg.ssid = server.arg("ssid");
  if (server.arg("pass").length()) cfg.pass = server.arg("pass");
  if (server.hasArg("ha_url")) cfg.haUrl = server.arg("ha_url");
  if (server.hasArg("webhook")) cfg.webhook = server.arg("webhook");
  if (cfg.webhook.length()) cfg.haToken = "";  // webhook 模式不再用令牌
  if (server.hasArg("prefix")) cfg.prefix = server.arg("prefix");
  if (server.hasArg("hook")) cfg.hookKey = server.arg("hook");
  if (server.hasArg("model")) cfg.model = server.arg("model");
  if (server.arg("webpass").length()) cfg.webPass = server.arg("webpass");
  storeConfig();
  server.send(200, "text/html; charset=utf-8",
              "<meta charset='utf-8'><p>已保存，设备正在重启…</p>");
  delay(600);
  ESP.restart();
}

static void handleDiag() {
  if (!authed()) return server.requestAuthentication();
  JsonDocument d;
  d["ha_url"] = cfg.haUrl;
  d["mode"] = cfg.webhook.length() ? "webhook" : (cfg.haToken.length() ? "token(legacy)" : "none");
  d["webhook_saved"] = cfg.webhook.length() > 0;
  d["webhook_tail"] = cfg.webhook.length() > 6 ? cfg.webhook.substring(cfg.webhook.length() - 6) : "";
  d["token_saved"] = cfg.haToken.length() > 0;
  d["auth"] = cfg.webPass.length() ? "custom" : "default(MAC-derived)";
  d["prefix"] = cfg.prefix;
  d["model"] = cfg.model;
  d["uptime_s"] = millis() / 1000;
  String out;
  serializeJson(d, out);
  server.send(200, "application/json", out);
}

static void handleStatus() {
  if (!authed()) return server.requestAuthentication();
  JsonDocument d;
  d["wifi"] = apMode ? "AP 模式" : "已连接";
  d["ip"] = apMode ? WiFi.softAPIP().toString() : WiFi.localIP().toString();
  d["rssi"] = WiFi.RSSI();
  d["ha"] = (cfg.haUrl.isEmpty() || (cfg.webhook.isEmpty() && cfg.haToken.isEmpty()))
                 ? "not configured"
                 : (cfg.webhook.length() ? "webhook ok" : "legacy token");
  d["module"] = polls ? "应答中" : "无应答";
  d["net"] = modNet;
  d["version"] = modVersion;
  d["polls"] = polls;
  d["heap"] = ESP.getFreeHeap();
  String out;
  serializeJson(d, out);
  server.send(200, "application/json", out);
}

static void handleTestHa() {
  if (!authed()) return server.requestAuthentication();
  if (cfg.haUrl.isEmpty() || cfg.webhook.isEmpty())
    return server.send(400, "text/plain", "HA url or webhook not configured");
  String body = "{\"domain\":\"none\",\"service\":\"ping\",\"data\":{}}";
  int code = haRequest("POST", "/api/webhook/" + cfg.webhook, body, nullptr);
  server.send(200, "text/plain", "webhook POST -> HTTP " + String(code));
}

static void handleTestModule() {
  if (!authed()) return server.requestAuthentication();
  queryModule("net");
  delay(400);
  server.send(200, "text/plain", "已发送 net，最近记录: " + modNet + " / 固件 " + modVersion);
}

static void handlePush() {
  if (!authed()) return server.requestAuthentication();
  pushAll();
  server.send(200, "text/plain", "已推送全部属性");
}

static void handleReboot() {
  if (!authed()) return server.requestAuthentication();
  server.send(200, "text/plain", "重启中…");
  delay(300);
  ESP.restart();
}

static void handleLog() {
  if (!authed()) return server.requestAuthentication();
  String out;
  for (int i = 0; i < LOG_LINES; i++) {
    const String &s = logRing[(logPos + i) % LOG_LINES];
    if (s.length()) out += s + "\n";
  }
  server.send(200, "text/plain; charset=utf-8", out);
}

static void handleHook() {
  if (!cfg.hookKey.isEmpty() && server.arg("k") != cfg.hookKey)
    return server.send(403, "text/plain", "bad key");
  if (!server.hasArg("plain")) return server.send(400, "text/plain", "no body");
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, server.arg("plain"));
  if (err) return server.send(400, "text/plain", String("json error: ") + err.c_str());
  lastHookAt = millis();
  applyFromHa(doc);
  server.send(200, "text/plain", "ok");
}

// ------------------------------------------------------------------ OTA ----
// 网页上传 web-OTA.bin 固件；带 Basic 认证，不依赖串口。
static void handleOtaUpload() {
  HTTPUpload &up = server.upload();
  if (up.status == UPLOAD_FILE_START) {
    if (!authed()) {
      logLine("[ota] 未认证，拒绝");
      return;
    }
    logf("[ota] 接收 %s", up.filename.c_str());
    if (!Update.begin(UPDATE_SIZE_UNKNOWN)) logf("[ota] begin 失败: %s", Update.errorString());
  } else if (up.status == UPLOAD_FILE_WRITE) {
    if (!authed()) return;
    if (Update.isRunning() && Update.write(up.buf, up.currentSize) != up.currentSize)
      logf("[ota] 写入失败: %s", Update.errorString());
  } else if (up.status == UPLOAD_FILE_END) {
    if (!authed()) return;
    if (Update.end(true))
      logf("[ota] 完成 %u 字节", (unsigned)up.totalSize);
    else
      logf("[ota] 结束失败: %s", Update.errorString());
  }
}

static void handleOtaDone() {
  if (!authed()) return server.requestAuthentication();
  const bool ok = !Update.hasError();
  server.send(200, "text/html; charset=utf-8",
              ok ? "<meta charset='utf-8'><p>升级成功，正在重启…</p>"
                 : "<meta charset='utf-8'><p>升级失败，看 /log</p>");
  if (ok) {
    delay(900);
    ESP.restart();
  }
}

// ------------------------------------------------------------ serial CLI ----
static String cliLine;

static void runCli(const String &cmd) {
  if (cmd == "get") {
    logf("ssid=%s ha_url=%s prefix=%s model=%s hook=%s webhook=%s", cfg.ssid.c_str(),
         cfg.haUrl.c_str(), cfg.prefix.c_str(), cfg.model.c_str(), cfg.hookKey.c_str(),
         cfg.webhook.length() ? cfg.webhook.c_str() : "(none)");
    logf("token_len=%u head=%s tail=%s", (unsigned)cfg.haToken.length(),
         cfg.haToken.substring(0, 12).c_str(),
         cfg.haToken.length() > 12 ? cfg.haToken.substring(cfg.haToken.length() - 8).c_str() : "");
  } else if (cmd == "save") {
    storeConfig();
    logLine("[cli] 已保存");
  } else if (cmd == "reboot") {
    ESP.restart();
  } else if (cmd == "status") {
    logf("wifi=%d ip=%s polls=%lu heap=%u net=%s ver=%s", (int)WiFi.status(),
         WiFi.localIP().toString().c_str(), polls, ESP.getFreeHeap(), modNet.c_str(),
         modVersion.c_str());
  } else if (cmd.startsWith("set ")) {
    int sp = cmd.indexOf(' ', 4);
    if (sp < 0) return logLine("[cli] 用法: set <key> <value>");
    String k = cmd.substring(4, sp), v = cmd.substring(sp + 1);
    if (k == "ssid") cfg.ssid = v;
    else if (k == "pass") cfg.pass = v;
    else if (k == "ha_url") cfg.haUrl = v;
    else if (k == "ha_token") cfg.haToken = v;
    else if (k == "webhook") cfg.webhook = v;
    else if (k == "prefix") cfg.prefix = v;
    else if (k == "hook") cfg.hookKey = v;
    else if (k == "model") cfg.model = v;
    else if (k == "webpass") cfg.webPass = v;
    else return logLine("[cli] 未知键: " + k);
    storeConfig();
    logf("[cli] %s 已保存", k.c_str());
  } else if (cmd.startsWith("raw ")) {
    uartSend(cmd.substring(4));
  } else if (cmd == "net" || cmd == "version" || cmd == "model") {
    queryModule(cmd.c_str());
  } else {
    logLine("[cli] 命令: get | status | set <key> <value> | save | reboot | raw <cmd>");
  }
}

// ------------------------------------------------------------ setup/loop ----
void setup() {
  Serial.begin(115200);
  delay(300);
  loadConfig();
  Serial1.begin(MIOT_BAUD, SERIAL_8N1, MIOT_RX_PIN, MIOT_TX_PIN);
  Serial1.setTimeout(0);
  logf("\n[boot] 美的 ⇄ 米家 桥接 | RX=%d TX=%d | model=%s", MIOT_RX_PIN, MIOT_TX_PIN,
       cfg.model.c_str());

  startNetwork();

  server.on("/", handleRoot);
  server.on("/save", HTTP_POST, handleSave);
  server.on("/status", handleStatus);
  server.on("/diag", handleDiag);
  server.on("/test/ha", HTTP_POST, handleTestHa);
  server.on("/test/module", HTTP_POST, handleTestModule);
  server.on("/ota", HTTP_POST, handleOtaDone, handleOtaUpload);
  server.on("/push", HTTP_POST, handlePush);
  server.on("/reboot", HTTP_POST, handleReboot);
  server.on("/log", handleLog);
  server.on("/hook", HTTP_POST, handleHook);
  server.begin();
  logf("[web] http://%s/ (mDNS: http://%s.local/) 登录 admin / %s",
       apMode ? WiFi.softAPIP().toString().c_str() : WiFi.localIP().toString().c_str(),
       hostname().c_str(), cfg.webPass.length() ? "(自定义密码)" : defaultWebPass().c_str());

  delay(300);
  // webhook 模式：先向 HA 要一次当前状态（否则开机 30 秒内推给模组的会是默认值）
  if (cfg.webhook.length()) {
    haService("none", "request_state", "{}");
    unsigned long t0 = millis();
    while (millis() - t0 < 4000) {  // 等到 HA 的 /hook 推送进来
      server.handleClient();
      delay(10);
    }
  }
  pushAll();     // 再向模组宣告状态（模组据此才肯接受写操作）
}

void loop() {
  server.handleClient();

  while (Serial1.available()) {
    char c = (char)Serial1.read();
    if (c == '\r' || c == '\n') {
      if (line.length()) {
        if (!line.startsWith("down none")) logf("[RX] %s", line.c_str());
        if (line.startsWith("down")) {
          handleDown(line);
        } else if (line.startsWith("ok")) {
          // 应答确讁，无需处理
        } else if (pendingQuery == "net") {
          modNet = line;
          pendingQuery = "";
        } else if (pendingQuery == "version") {
          modVersion = line;
          pendingQuery = "";
        }
        line = "";
      }
    } else if (line.length() < 400) {
      line += c;
    }
  }

  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r' || c == '\n') {
      if (cliLine.length()) {
        // 敏感参数的明文不能进日志环形缓冲（/log 会把它吐出去）
        String shown = cliLine;
        int sp = cliLine.indexOf(' ');
        if (sp > 0 && (cliLine.startsWith("set ha_token") || cliLine.startsWith("set pass") ||
                       cliLine.startsWith("set webpass")))
          shown = cliLine.substring(0, sp + 1) + cliLine.substring(sp + 1, cliLine.indexOf(' ', sp + 1) + 1) + "***";
        logf("[cli] %s", shown.c_str());
        runCli(cliLine);
        cliLine = "";
      }
    } else if (cliLine.length() < 400) {
      cliLine += c;
    }
  }

  unsigned long now = millis();

  // AP 模式下持续重试连路由器：停电后路由器起得比 ESP32 慢，
  // 20 秒连不上就永远卡在 AP 模式会变成“静默失常”。
  if (apMode && cfg.ssid.length()) {
    if (WiFi.status() == WL_CONNECTED) {
      apMode = false;
      WiFi.softAPdisconnect(true);
      WiFi.mode(WIFI_STA);
      logf("[wifi] 重试成功，IP=%s（关闭 AP）", WiFi.localIP().toString().c_str());
      MDNS.begin(hostname().c_str());
      MDNS.addService("http", "tcp", 80);
    } else if (now - lastStaRetry >= 15000) {
      lastStaRetry = now;
      WiFi.mode(WIFI_AP_STA);
      WiFi.begin(cfg.ssid.c_str(), cfg.pass.c_str());
      logLine("[wifi] AP 模式下重试连接路由器...");
    }
  }

  if (now - lastPoll >= POLL_MS) {
    lastPoll = now;
    Serial1.print("get_down\r");
    ++polls;
  }
}
