# 美的空调 ⇄ 米家空调模组 串口桥接（ESP32）

把一台**美的空调**通过**米家空调 WiFi 模组**（`xiaomi.aircondition.m28` / `c17`）接入米家 App。
ESP32 在这条链路里扮演「空调主控 MCU」：对米家模组说小米 MCU 串口协议，对美的说 Home Assistant 的 REST / webhook。

```
米家 App ──云──> 小米中枢网关 ──> 米家空调模组
                                      │ UART 115200 8N1（ASCII 行，CR 结尾）
                                      ▼
                          ESP32 桥接固件
                                      │  ▲ webhook（HA 推美的状态）
                                      ▼  │ webhook（ESP32 发控制指令）
                              Home Assistant
                                      │ midea_ac_lan（local_push，端口 6444）
                                      ▼
                                    美的空调
```

## 目录

| 路径 | 内容 |
|---|---|
| `src/main.cpp` | 固件主体：miot 属性表、小米 MCU 串口协议、HA webhook 收发、Web UI、串口 CLI |
| `src/webui.h` | 配置页（PROGMEM，无文件系统） |
| `platformio.ini` | PlatformIO 工程（ESP32-S3，4MB flash） |
| `docs/` | miot c17 / m28 与美的的能力对照表、映射决策 |
| `tools/` | HA 自动化 YAML 样例、配置/回归脚本 |
| `scripts/` | 串口探针、BLE 扫描等调试工具 |

## 硬件

| ESP32 引脚 | 接到模块 | 说明 |
|---|---|---|
| GPIO9 (RX) | `3.3V_TX1` / 模块 TX | 115200 8N1 |
| GPIO10 (TX) | `3.3V_RX1` / 模块 RX | |
| GND | GND | 共地 |
| 5V | VCC | 建议模块端并 470µF + 0.1µF 电容 |

> 模块是**被动从机**：只有主机发 `get_down\r` 它才回应；且**必须先推 `properties_changed`**，
> 否则它会拒绝一切写操作（返回 `-4004`）。

## 配置（Web UI）

烧录后若未配置 WiFi，会开 `MideaBridge-XXXX` 热点，连上后访问 `http://192.168.4.1/`。
配置项：WiFi SSID/密码、HA 地址、**HA webhook_id**、美的实体前缀、HA→ESP32 回调密钥、模组型号。
配置存 NVS。也支持串口 CLI：

```
get | status | set <key> <value> | save | reboot | raw <命令> | net | version | model
```

## HA 侧

见 `tools/ha-webhook-automations.yaml`：

1. **webhook 触发**：ESP32 用 `POST /api/webhook/<id>` 下发指令
   （body: `{"domain":"climate","service":"set_temperature","data":{...}}`），
   HA 自动化只放行白名单内的空调服务 —— 设备侧**不需要持有 HA 令牌**。
2. **状态推送**：`rest_command` 把美的状态 POST 到 `http://<esp32>/hook?k=<key>`。
3. 每 30 秒保活推一次；ESP32 启动时也会通过 webhook 的 `request_state` 主动要一次状态。

## 编译

```bash
pio run                                          # 编译
pio run -t upload --upload-port /dev/ttyACM0     # 烧录（Windows 为 COMx）
```

固件自带 OTA：Web 页面底部选 `firmware.bin` 上传即可（约 4 秒）。

## 已知限制

- 米家模组**没有「自动」模式**：美的 `auto` 会按室温与设定温度映射成制冷/制热显示。
- 湿度、滤网寿命等米家有而美的局域网协议里没有的数据，返回 `-4003`（不支持）。
- 美的有而米家没槽位的：精确左右摆角、部分预设（舒适/强劲/离家）、iECO、防霜冻、智慧眼等。

## 许可

本项目采用 **GPL-3.0** 许可（见 [LICENSE](LICENSE)）。衍生作品需同样开源；商业使用请遵守 GPL 条款。
