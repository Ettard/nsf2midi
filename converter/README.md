# NSF → MIDI 转换器 (VirtuaNES 路线)

基于 VirtuaNES 源码的 NSF 播放器 + APU 频率提取 + MIDI 输出。

## 编译

```bash
g++ -std=c++11 -O2 converter/nsf2midi_virtuanes.cpp \
    converter/apu_hw.cpp converter/midi_writer.cpp \
    nsf_cpu/cpu_6502.cpp nsf_cpu/nsf_bus.cpp \
    -I nsf_cpu -I converter -o nsf2midi
```

## 用法

```bash
./nsf2midi [选项] <file.nsf>
```

| 选项 | 说明 | 默认值 |
|------|------|--------|
| `-n <song>` | 曲目编号 (0-indexed) | 0 |
| `-f <frames>` | 最大模拟帧数 (600=10秒, 1800=30秒) | 3600 |
| `-b <bpm>` | 手动指定 BPM (自动检测失败时使用) | 150 |
| `-i <inst>` | Noise 通道 GM 乐器编号 | 117 (Melodic Tom) |
| `-I <inst>` | 所有通道统一 GM 乐器 (调试用) | (关闭) |
| `-Q` | 开启网格量化 (默认关闭) | (关闭) |
| `-o <path>` | 指定 MIDI 输出路径 | 自动命名 |
| `-t <path>` | 指定 timing CSV 输出路径 | 自动命名 |

## 输出

- **MIDI 文件**: `<nsf>_song<N>_inst<inst>.mid`
- **Timing CSV**: `<nsf>_song<N>_timing.csv` (每个通道每帧的频率/音量/timer)

## 功能

### 自动 BPM 检测
统计各通道 note-on 间隔，取最小频繁间隔为基本节奏单元，推算 BPM（假定基频=八分音符）。BPM 写入 MIDI 但不移动音符位置。

### 网格量化 (`-Q`)
将音符起始帧吸附到节奏网格（基频 × N），消除引擎帧数 jitter（如 17/18 帧交替）。**注意**: 琶音歌曲（如 song 19）和间隔不规整的歌曲不适用量化。

### 通道映射

| NES 通道 | MIDI 通道 | 默认乐器 |
|----------|-----------|----------|
| Pulse 1 | 1 | GM 80 (Square Lead) |
| Pulse 2 | 2 | GM 80 (Square Lead) |
| Triangle | 3 | GM 80 (Square Lead) |
| Noise | 4 | GM 117 (Melodic Tom, 55% velocity) |

### Noise 通道
Noise period (0-15) 映射到 MIDI 音高 78-48（F#5-C3）。音量降低至 55%。

## 转换原理

1. 加载 NSF → 内存总线 (`NsfBus`)
2. CPU 执行 INIT 例程 → 初始化歌曲数据指针、通道状态
3. 每帧: CPU 执行 PLAY 例程 → 引擎写入 APU 寄存器 (`$4000-$4017`)
4. APU 硬件模拟器处理寄存器写入: 更新 timer、音量、包络、sweep、长度计数器
5. 5 门控条件判断通道是否发声 (对齐 VirtuaNES `APU_INTERNAL::GetFreq`)
6. 音高变化检测 → 生成 MIDI note_on/note_off 事件
7. 输出 MIDI 文件

### VirtuaNES 对齐要点

- SP = $FF 每帧重置
- `$4017 = $C0` 禁用 frame IRQ
- RAM `$0000-$1FFF` INIT 前清零
- 三角波频率 `timer + 1` 修正
- ROM 写入 (`$8000+`) 不触发 bankswitch (对齐 `MapperNSF::WriteLow`)

---

# 代码参与度

## 活跃代码 (转换流水线)

| 文件 | 作用 |
|------|------|
| `converter/nsf2midi_virtuanes.cpp` | **主转换器**: NSF加载、CPU模拟循环、音符检测、BPM检测、量化、MIDI输出 |
| `converter/apu_hw.h` / `apu_hw.cpp` | **APU 硬件模拟器**: 长度计数器、包络(volume envelope)、sweep、线性计数器(triangle)、5 门控条件 |
| `converter/midi_writer.h` / `midi_writer.cpp` | **MIDI 文件写入**: 变长编码、note_on/off、program_change、tempo |
| `nsf_cpu/cpu_6502.h` / `cpu_6502.cpp` | **6502 CPU 模拟器**: 完整指令集、中断、cycle 计数 |
| `nsf_cpu/nsf_bus.h` / `nsf_bus.cpp` | **NSF 内存总线**: RAM/ROM/APU 读写、bankswitch($5FF8-$5FFF)、APU 写入追踪 |

## 诊断工具 (本轮开发)

| 文件 | 作用 |
|------|------|
| `converter/diagnose_song1.cpp` | Song 1 bankswitch bug 诊断：对比 INIT/PLAY 后 ZP 指针、bank 状态 |
| `converter/check_pitch.cpp` | 频率表 dump + 指定歌曲 timer→MIDI 转换验证 |
| `converter/dump_full_freqtable.cpp` | Dump $86F8 频率表全部 96 条目 |
| `converter/dump_midi_notes.cpp` | 解析 MIDI 文件，统计每通道音符时长分布 |
| `converter/trace_quant.cpp` | 解析 MIDI 文件，检测 note 重叠、显示事件序列 |

## 归档代码 (未参与当前转换)

| 文件 | 说明 | 归档原因 |
|------|------|----------|
| `converter/nsf2midi.cpp` | 寄存器追踪方案 | APU sweep/包络自主行为干扰，35首仅14%可用 |
| `converter/ram2midi.cpp` | ROM 直读方案 | 仅支持格式 A (~60%歌曲)，无法处理格式 B/C |
| `converter/verify_decode.cpp` | CPU 模拟器 vs 解码器对比 | 开发调试用，非转换器 |
| `converter/trace_instruments.cpp` | 乐器参数追踪 | 引擎逆向阶段工具 |
| `converter/find_freq_table.cpp` | 频率表搜索 | 引擎逆向阶段工具 |
| `converter/dump_engine.cpp` | 引擎代码反汇编 | 引擎逆向阶段工具 |
| `converter/dump_tables.cpp` | ROM 数据 dump | 引擎逆向阶段工具 |
| `converter/decode_music_data.cpp` | 格式 A 数据解码 | ROM 直读方案的解码器 |
| `converter/ram_analyze.cpp` | RAM 分析 | 引擎逆向阶段工具 |
| `converter/gme2midi.cpp` | GME 库转换 | 第三方库方案，未完成 |

## 其他转换器 (不同目标格式)

| 文件 | 方向 | 状态 |
|------|------|------|
| `converter/nsf2nbs.cpp` | NSF → Minecraft NBS | 独立工具 |
| `converter/midi2nbs.cpp` | MIDI → NBS | 独立工具 |

## 辅助项目

### nsf_cpu/ — 6502 CPU 模拟器 + NSF 总线

| 文件 | 转换流水线 | 说明 |
|------|-----------|------|
| `cpu_6502.h/.cpp` | ✓ 活跃 | 6502 CPU 模拟器，被 `nsf2midi_virtuanes` 链接使用 |
| `nsf_bus.h/.cpp` | ✓ 活跃 | NSF 内存总线 (RAM/ROM/APU/bankswitch)，被 `nsf2midi_virtuanes` 链接使用 |
| `main.cpp` | ✗ 独立 | CLI 入口，输出原始音乐事件到终端 (寄存器追踪方案，已归档) |
| `README.md` | — | CPU 模拟器架构文档 |

### nsf_parser/ — NSF 文件静态分析器

| 文件 | 说明 |
|------|------|
| `nsf.h` | NSF 文件头结构体、APU 寄存器定义 |
| `nsf.cpp` | NSF 加载 + **静态** APU 代码扫描 (扫描 ROM 中的 `STA $40xx` 指令) |
| `main.cpp` | CLI: `-a` APU 分析, `--json` JSON 输出, `--hex-dump` ROM dump |
| `CMakeLists.txt` | CMake 构建 |

**不参与动态转换**。nsf_parser 通过扫描 ROM 中的 6502 机器码来检测 APU 寄存器访问，
不执行 CPU 模拟。可用于快速查看 NSF 使用了哪些 APU 通道，但不能提取音乐事件。
