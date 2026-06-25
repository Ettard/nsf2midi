# NBS (Note Block Studio) 格式规范

> 来源: [OpenNBS Documentation](https://opennbs.gitbook.io/open-note-block-studio/nbs-format)

## 概述

NBS 是 Minecraft 音符盒音乐的社区标准格式，由 Note Block Studio 创建，OpenNBS 维护。二进制小端序（little-endian），包含四部分：Header、Notes、Layers、Custom Instruments。

## 整体结构

```
+------------------+
|     Header       |  固定字段 + 字符串
+------------------+
|     Notes        |  每条 note 固定 5 字节 (v4+)
|  (重复 N 次)      |
+------------------+
|     Layers       |  每层: 名称 + 属性
|  (重复 layer 次)  |
+------------------+
| Custom Instr.    |  每个: 名称 + 文件 + 音高 + 按键
|  (重复 instr 次)  |
+------------------+
```

## 版本演进

| 版本 | 变化 |
|------|------|
| v1 | 前 2 字节改为 0（标志新格式）；存储 NBS 版本号和原版乐器数量 |
| v2 | 每层增加立体声/panning 信息 (0=右2格, 100=中, 200=左2格) |
| v3 | 原版乐器数之后再次存储歌曲长度 |
| v4 | 增加循环开关/最大循环次数/循环起始 tick；层锁定；每音符 velocity/panning/pitch |
| v5 | 自定义乐器上限从 18 提升到 240；路径支持子文件夹 |

## Header 结构

| 偏移 | 类型 | 字段 | 说明 |
|------|------|------|------|
| 0 | int16 | `length` | **v1+固定为 0**（区分新旧格式） |
| 2 | int8 | `nbs_version` | NBS 版本号（通常 5） |
| 3 | int8 | `vanilla_instrument_count` | 原版乐器数量（默认 16） |
| 4 | int16 | `song_length` | **v3+**: 歌曲总 tick 数 |
| 6 | int16 | `song_layers` | 层数 |
| 8 | string | `song_name` | 歌曲名（int32 长度 + UTF-8 字节） |
| ... | string | `song_author` | 作者 |
| ... | string | `original_author` | 原始作者 |
| ... | string | `description` | 描述 |
| ... | int16 | `song_tempo` | 速度（tick/秒 × 100，即 100 = 1 tick/s，2000 = 20 tick/s） |
| ... | int8 | `auto_save` | 是否自动保存 (0/1) |
| ... | int8 | `auto_save_duration` | 自动保存间隔（分钟） |
| ... | int8 | `time_signature` | 拍号（3 = 3/4, 4 = 4/4） |
| ... | int32 | `minutes_spent` | 编辑耗时（分钟） |
| ... | int32 | `left_clicks` | 左键点击次数 |
| ... | int32 | `right_clicks` | 右键点击次数 |
| ... | int32 | `note_blocks_added` | 添加的音符块数量 |
| ... | int32 | `note_blocks_removed` | 删除的音符块数量 |
| ... | string | `midi_file_name` | 导入的 MIDI 文件名 |
| ... | int8 | `loop` | **v4+**: 是否循环 (0/1) |
| ... | int8 | `max_loop_count` | **v4+**: 最大循环次数 (0=无限) |
| ... | int16 | `loop_start_tick` | **v4+**: 循环起始 tick |

### 字符串编码

```
int32  length     (字节数)
byte[] characters (UTF-8, 不包含 null terminator)
```

### tempo 换算

```
tempo = ticks_per_second × 100
例: 20 tick/s → tempo = 2000
例: 10 tick/s → tempo = 1000
```

## Note（音符）结构

根据版本不同，每 note 长度不同。**v4 起每 note 固定 5 字节（无 tick 跳转时）**。

| 字段 | 类型 | 大小 | 说明 |
|------|------|------|------|
| `tick` | int16 | 2 bytes | 此音符所在的 tick（从 0 开始） |
| `layer` | int16 | 2 bytes | 所属层（从 0 开始） |
| `instrument` | int8 | 1 byte | 乐器 ID (0–15 原版，≥16 自定义) |
| `key` | int8 | 1 byte | 音高 (0–87, 对应 MIDI 33–120, 即 A1–C9) |
| `velocity` | int8 | 1 byte | **v4+**: 力度 (0–100, 0=默认) |
| `panning` | int8 | 1 byte | **v4+**: 左右声道 (0–200, 100=中) |
| `pitch` | int16 | 2 bytes | **v4+**: 音高微调（音分 × 100, 0=默认） |

**v5 之前**，同一 tick 内后续音符用 `tick_jump = 0` 标识，只存 layer/instrument/key（各 1 字节，共 3 字节）。v5 中 tick_jump 改为 layer/instrument/velocity/panning/pitch 压缩编码。

### 音高映射

```
NBS key = MIDI note - 33
MIDI note = NBS key + 33

key 0  = F#  (MIDI 33) — Minecraft 最低音
key 87 = F#  (MIDI 120) — Minecraft 最高音 (F#3 到 F#10)
```

## Layer（层）结构

| 字段 | 类型 | 说明 |
|------|------|------|
| `name` | string | 层名称 |
| `lock` | int8 | **v4+**: 是否锁定 (0/1) |
| `volume` | int8 | 层音量 (0–100) |
| `stereo` | int8 | **v2+**: 立体声位置 (0=右2格, 100=中, 200=左2格) |

## Custom Instrument（自定义乐器）结构

| 字段 | 类型 | 说明 |
|------|------|------|
| `name` | string | 乐器名称 |
| `sound_file` | string | 音效文件路径（无扩展名） |
| `pitch` | int8 | 音高偏移 (0–87) |
| `key_press` | int8 | 是否按键触发 (0/1) |

## 原版乐器 ID (0–15)

| ID | 音符盒下方方块 | 音色 |
|----|---------------|------|
| 0 | 木板 | Piano / Harp |
| 1 | 石头 | Double Bass |
| 2 | 沙子 | Bass Drum |
| 3 | 玻璃 | Snare Drum |
| 4 | 黏土 | Click / Sticks |
| 5 | 金块 | Bell / Glockenspiel |
| 6 | 冰块 | Flute |
| 7 | 羊毛 | Chime / Guitar |
| 8 | 骨块 | Xylophone |
| 9 | 铁块 | Iron Xylophone |
| 10 | 灵魂沙 | Cow Bell |
| 11 | 南瓜 | Didgeridoo |
| 12 | 绿宝石块 | Square Wave / Bit |
| 13 | 干草块 | Banjo |
| 14 | 萤石 | Pling / Electric Piano |
| 15 | 任意其他 | Piano / Harp (默认) |

## 与 MIDI 的对应关系

| MIDI | NBS | 说明 |
|------|-----|------|
| delta-time (tick) | tick (int16) | 时序单位 |
| channel | layer | 轨/层 |
| note number (0–127) | key (0–87) | key = MIDI - 33 |
| velocity (0–127) | velocity (0–100) | 力度（需缩放） |
| program change | instrument ID | 音色选择 |

## 参考实现

- Python: [pynbs](https://github.com/OpenNBS/pynbs) (OpenNBS 官方)
- Rust: [nbs-rs](https://docs.rs/nbs-rs/)
- 规范文档: https://opennbs.gitbook.io/open-note-block-studio/nbs-format
