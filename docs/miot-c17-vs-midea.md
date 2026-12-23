# 米家 c17 ← → 美的空调（HA midea_ac_lan）能力对照表

- 米家侧：`xiaomi.aircondition.c17` = 米家新风空调（1.5匹），urn `urn:miot-spec-v2:device:air-conditioner:0000A004:xiaomi-c17:3`，产品 ID 4407
- 美的侧：HA 设备 `00000000000000000000000000000000`，集成 `midea_ac_lan`，id `000000000000000`，model `Air Conditioner 22012951 (0)`，共 36 个实体
- 桥接方向：ESP32 扮 **MCU** 对米家模组（115200 UART），同时对接美的（HA REST 或美的 UART）

## ✅ 可一一对应（核心控制）

| miot siid.piid | 含义 | 米家格式/取值 | 美的侧（HA 实体/属性） | 值转换 |
|---|---|---|---|---|
| 2.1 | 开关 | bool | `switch.*_power` / `climate.state != off` | 直接 |
| 2.2 | 模式 | uint8 2制冷 3除湿 4送风 5制热 6关闭 | `climate.hvac_mode` | cool→2, dry→3, fan_only→4, heat→5, off→6；**auto 无对应** |
| 2.4 | 设定温度 | float 16~31/0.5 | `climate.temperature` 16~30/0.5 | 直接（美的上限 30） |
| 2.7 | ECO | bool | `switch.*_eco_mode`（或 preset=eco） | 直接 |
| 2.9 | 辅热 | bool | `switch.*_aux_heating` | 直接 |
| 2.10 | 干燥 | bool | `switch.*_dry` | 直接 |
| 2.11 | 睡眠 | bool | `switch.*_sleep_mode`（或 preset=sleep） | 直接 |
| 2.15 | 防直吹 | bool | `switch.*_indirect_wind` | 直接 |
| 3.2 | 风机档位 | uint8 0自动 1~7 | `climate.fan_mode` silent/low/medium/high/full/auto | auto→0；silent→1, low→2, medium→4, high→6, full→7（可调） |
| 3.3 | 左右摆风 | bool | `switch.*_swing_horizontal`（或 swing_mode=horizontal/both） | 直接 |
| 3.4 | 上下摆风 | bool | `switch.*_swing_vertical`（或 swing_mode=vertical/both） | 直接 |
| 4.7 | 室内温度 | float R | `sensor.*_indoor_temperature` | 直接 |
| 5.1 | 提示音 | bool | `switch.*_prompt_tone`（或 `_sound`） | 直接 |
| 6.1 | 屏幕显示 | bool | `switch.*_screen_display` | 直接 |
| 10.1 | 风速百分比 | uint8 0~101（101=自动） | `number.*_fan_speed` 1~100 / `mode=auto` | auto→101，其余直传 |
| 14.1 | 新风开关 | bool | `fan.*_fresh_air`.preset_mode != off | 直接 |
| 14.5 | 新风档位 | uint8 0自动 1~4 | `fan.*_fresh_air`.preset_mode silent/low/medium/high/full | silent→1, low→1, medium→2, high→3, full→4 |
| 8.1 | 总电量 | float kWh R | `sensor.*_total_energy_consumption` | 直接 |
| 8.3 | 当前能耗计数 | uint16 R | `sensor.*_current_energy_consumption` | 直接（kWh×?） |
| 9.1 | 自清洁 | string "0"/"1" W | `switch.*_self_clean` | 直接 |
| 12.3 | 室内风机转速 | uint16 rpm R | `sensor.*_indoor_fan_speed` | 直接 |
| 12.7 | 室外环境温度 | float R | `sensor.*_outdoor_temperature` | 直接 |
| 12.4 | 电加热实际开关 | bool R | `switch.*_aux_heating`（状态位） | 近似 |

## ⚠️ 只能近似 / 部分映射

| miot | 含义 | 美的侧可用的近似 | 说明 |
|---|---|---|---|
| 6.2 | 屏幕亮度 0自动/1中亮/2高亮 | `switch.*_screen_display_alternate` | 只能布尔，档位丢失 |
| 2.16 | 湿度开关 | `switch.*_degerming` | 语义不同，建议不映射 |
| 12.5 | 实际风档 1~9 | `number.*_fan_speed` 反算 | 由百分比估算档位 |
| 12.18 | 新风实际档位 | `fan.*_fresh_air`.percentage | 由百分比估算 |
| 11.1 | 联动温度 iot-temp | `sensor.*_indoor_temperature` | 可回填自身温度 |

## ❌ 米家有、美的没有（桥接需伪造或恒定为默认值）

| miot | 含义 | 处理建议 |
|---|---|---|
| 2.3 | 故障字符串 | 恒返空/`-4003` |
| 2.14 | 设定湿度 | 恒返 `0`（米家 App 湿度控制不可用） |
| 4.9 | 相对湿度 | 无传感器 → 返 `-4003` 或固定值 |
| 8.5 | 运行时长计数 | 可本地计时伪造 |
| 9.2 / 9.3 / 9.5 | 体检、故障 notify、累计运行时长 | 忽略 / 本地计时 |
| 10.3 / 10.6 / 10.7 / 10.8 / 10.9 | 定时、湿度范围、滤芯复位、关机标志、温湿度 | 返回 -4003（App 显示不支持） |
| 11.5 / 11.6 / 11.9 / 11.10 | 温控联动、智能睡眠、AI 甲醛、甲醛值 | 无传感器，`-4003` |
| 12.1 / 12.8~12.15 / 12.19 / 12.20 | 管温、排气温度、压缩机频率、四通阀、外机电流电压、膨胀阀、光照、防凝露 | 无数据，`-4003` |
| 12.17 | 新风风机转速 | 无 |
| 13.1 | 故障码 flag-bit | 无 |
| 15.1 | 滤网寿命 | 无 |
| 16.x | 智能场景（自动制冷/制热/除湿、新风暗开关、暗睡眠…） | 无 |

## ❌ 美的有、米家 c17 没有槽位（映射不进去）

`preset`: comfort 舒适 / boost 强劲 / away 离家 · `switch`: ieco、natural_wind 自然风、out_silent 室外静音、smart_eye 智慧眼、anion 负离子、degerming 杀菌、breezeless 无风感、frost_protect 防霜冻 · `select`: rate_select 电量档、wind_lr_angle / wind_ud_angle **精确摆角**（米家只有布尔全扫） · `sensor`: realtime_power 实时功率（米家只有 kWh 累计）

## 结论

- **核心闭环完全可行**：开关 / 模式 / 温度 / 风速（含百分比）/ 上下左右摆风 / ECO / 辅热 / 干燥 / 睡眠 / 防直吹 / 屏显 / 提示音 / 自清洁 / 室内外温度 / 室内风机转速 / 电量 —— 全都有对应
- **新风这条线也通**：14.1 开关 + 14.5 档位 ↔ `fan.*_fresh_air`，正是 c17「新风空调」的卖点
- **不可用的**：湿度相关、压缩机/管温等遥测、故障码、滤网寿命、AI/联动类 —— 桥接时直接返错误码，米家 App 会显示"不支持"
- **两个注意点**：① 米家无"自动"模式，美的 `auto` 需要降级处理；② 美的的精确摆角、强劲/舒适/离家等预设没有米家槽位，只能在桥接里隐藏
