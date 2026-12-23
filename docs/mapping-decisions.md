# 映射定稿 v2（依据用户 2026-11-16 确认）

数据基准（实测 HA 当前值）：
```
美的 climate.fan_modes = [silent, low, medium, high, full, auto]
美的 number.fan_speed  = 102  (102 = 自动哨兵；1~100 为百分比)
美的 fan.fresh_air     = [off, silent, low, medium, high, full]，percentage 40
美的 wind_ud_angle     = [off, up, up_mid, middle, down_mid, down]
美的 wind_lr_angle     = [off, left, left_mid, middle, right_mid, right]
美的 current_temperature = 24.5，temperature = 26.0
```

---

## ✅ 已确认的映射

### 1. 开关 / 模式（Q1）
| 米家 | 美的 | 说明 |
|---|---|---|
| 2.1 开关 | `climate.state != off` | |
| 2.2 = 2 制冷 | `hvac_mode = cool` | |
| 2.2 = 3 除湿 | `hvac_mode = dry` | |
| 2.2 = 4 送风 | `hvac_mode = fan_only` | |
| 2.2 = 5 制热 | `hvac_mode = heat` | |
| 2.2 = 6 关闭 | `hvac_mode = off` | 也等价 2.1=false |
| — | `hvac_mode = auto` | **米家不提供 auto**；美的为 auto 时按「室温 vs 设定温度」决定报 2 或 5（室温高→制冷，低→制热），仅影响显示 |

### 2. 风速（Q2）
| 米家 3.2 | 美的 | 备注 |
|---|---|---|
| 0 自动 | `fan_speed = 102`（auto） | |
| 1 | `silent`（20%） | |
| 2 | `low`（40%） | |
| 3 | `medium`（60%） | |
| 4 | `high`（80%） | |
| 5 | `full`（100%） | |
| 6 / 7 / MAX | `full`（100%） | 米家高档位饱和到 100% |
| — | 10.1 风速百分比 | 推送时用 fan_speed 原值；auto 时推 101 或 102 待实测 |

### 3. 新风（Q3）
| 米家 14.1 / 14.5 | 美的 `fresh_air` | 备注 |
|---|---|---|
| 关闭（14.1=false） | `off` | |
| 1 抵挡 | `low` | 美的 silent 视为 low |
| 2 中档 | `medium` | |
| 3 高档 | `high` | |
| 4 强劲档 | `full` | |
| 5 max 档 | `full` | 饱和 |
| 0 自动 | `medium` | 美的无自动，固定取中 |

### 4. 风感 / 柔风 / 防直吹 / 自然风 / 净化（Q4 + 补充）
| 米家 | 美的 | 规则 |
|---|---|---|
| 2.12 柔风 | `breezeless`（无风感） | 柔风开启时 3.6 报「关闭」 |
| 3.6 = 地毯风 | `indirect_wind`（防直吹） | |
| 3.6 = 环绕风 | `natural_wind`（自然风） | |
| 2.17 净化 | `anion`（负离子） | |
| 2.7 ECO | `comfort_mode`（舒省模式） | 美的 `eco_mode` / `ieco` **不映射** |
| 其他无法映射的风感状态 | 3.6 报「关闭」 | 优先级最低 |

### 5. 摆风（Q5）
| 米家 | 美的 |
|---|---|
| 3.3 左右摆风（布尔） | `swing_horizontal` |
| 3.4 上下摆风（布尔） | `swing_vertical` |
| 3.6 上下定点（方向档） | `wind_ud_angle` |
| 左右定点 | **不映射**（米家无槽位，需用美的遥控器） |

### 6. 温度（Q6 / Q7）
| 米家 | 美的 |
|---|---|
| 2.4 设定温度 | `temperature`（16~30，0.5） |
| 31℃ 指令 | clamp 到 30 |
| 4.7 室内温度 | `current_temperature`（回风口，实测 24.5） |
| 4.9 湿度 | **不支持**（美的无湿度传感器），返回 -4003 |

### 7. 其他开关
| 米家 | 美的 |
|---|---|
| 2.9 辅热 | `aux_heating` |
| 2.10 干燥 | `dry` |
| 2.11 睡眠 | `sleep_mode` |
| 5.1 提示音 | `prompt_tone`（待确认 vs `sound`） |
| 6.1 屏显开关 | `screen_display` |
| 6.2 屏显亮度 | `screen_display_alternate`（布尔近似，待确认） |
| 9.1 自清洁 | `self_clean` |
| 8.4 实时功率 | `realtime_power` |
| 20.1 累计电量 | `total_energy_consumption` |

### 8. 同步策略（Q8）
**双向**：实体遥控器改动 → 桥接感知 → 推 `properties_changed` → 米家 App 跟随更新。

---

## ⚠️ 仍需确认/实测的点

| # | 问题 | 怎么定 |
|---|---|---|
| A1 | 米家 3.2 的 1..7 究竟对应美的 20/40/60/80/100 的哪几档（我按 1→20 … 5→100，6/7→100） | 我逐档设置米家值，读美的 `fan_speed` 实际百分比验证 |
| A2 | 10.1 风速百分比：美的 auto 时该推 101 还是 102 | 实测米家 App 显示 |
| A3 | 14.5 六个数值 ↔ 米家 App 显示名称（抵挡/中档/高档/强劲档/max/自动） | 逐个设置 `set_properties 14 5 N` 看 App 显示 |
| A4 | 3.6 九个值里，哪 5 个对应美的 `wind_ud_angle` 的 up/up_mid/middle/down_mid/down | 逐个设置观测美的角度变化 |
| A5 | 5.1 提示音对应 `prompt_tone` 还是 `sound`；6.2 亮度对应 `screen_display_alternate` 是否成立 | 各点一次，看美的哪个实体跟着变 |
| A6 | 米家 2.15「防直吹」在 m28 上不存在（m28 只有 2.12 柔风 + 3.6 地毯风） | 已按 3.6=地毯风 处理，确认可接受 |
