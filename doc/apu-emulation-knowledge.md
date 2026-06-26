---
name: apu-emulation-knowledge
description: NES APU 模拟的完整架构：两个已有实现(Nes_Snd_Emu/simple-nes)的核心机制，以及为什么寄存器追踪方案注定失败
metadata: 
  node_type: memory
  type: reference
  originSessionId: 89e9f131-63af-41af-bc02-3a5d9cb1b810
---

# NES APU 模拟架构

## 项目中的两个 APU 实现

### 1. Nes_Snd_Emu (Blargg, nes_apu/)
**金牌标准** — 带限合成 (band-limited synthesis)，周期精确。

核心类：
- `Nes_Apu` — APU 顶层，管理 5 个振荡器 + 帧序列器
- `Nes_Square` — Pulse 1/2，含 envelope + sweep
- `Nes_Triangle` — Triangle，含 linear counter
- `Nes_Noise` — Noise，含 LFSR + envelope
- `Nes_Dmc` — DPCM 采样播放
- `Blip_Buffer` — 带限音频缓冲区
- `Blip_Synth` — 带限波形合成器

关键机制：
```
Frame Sequencer (240Hz, 4步):
  Step 0: clock length + sweep
  Step 1: (略短)
  Step 2: clock length + sweep
  Step 3: clock envelope + linear counter, IRQ

Envelope Generator (每个带 envelope 的通道):
  - $4000 bit3-0 = 衰减周期
  - $4000 bit5 = loop/halt
  - 硬件自动从 15 → 0 衰减
  - 衰减速度由 period 控制

Sweep Unit (仅 Pulse):
  - $4001 bit7 = enable
  - $4001 bit6-4 = period
  - $4001 bit3 = negate
  - $4001 bit2-0 = shift
  - 硬件自动修改 timer，无需 CPU 介入

Length Counter:
  - $4003 bit7-3 → 查表得到初始值
  - 每半帧自动递减
  - 到 0 时通道静音

Linear Counter (仅 Triangle):
  - $4008 bit6-0 = 初始值
  - 每帧自动递减
  - 到 0 时通道静音
```

### 2. simple-nes APU (core/apu.c)
简化但完整的实现。每帧渲染 735 samples @ 44100Hz。

关键差异：
- 使用预计算混合表 (`__pulse_table`, `__tnd_table`) 模拟 NES 非线性混合
- 浮点运算（Nes_Snd_Emu 用整数）
- 无 IRQ 处理

## 硬件自主行为 — 为什么寄存器追踪不可行

以下行为全部由 NES APU **硬件自主完成**，不产生任何 CPU 寄存器写入：

| 硬件单元 | 触发条件 | 效果 | 寄存器追踪能否看到 |
|---------|---------|------|------------------|
| Envelope 衰减 | $4000 写入后 | 音量自动 15→0 | **否** — 只看到初始参数 |
| Sweep 弯音 | $4001 使能后 | 频率自动偏移 | **否** — 只看到初始 timer |
| Length Counter | $4003 写入后 | 到时自动停音 | **否** |
| Linear Counter | $4008 写入后 | 到时自动停音 | **否** |
| LFSR 噪声 | $400E 写入后 | 自动序列生成 | **否** |

这就是为什么寄存器追踪方案 86% 曲目失败的根本原因：
1. **vibrato** — 引擎反复写 timer 产生颤音 → 追踪器看到大量假音符
2. **envelope** — 硬件自动衰减 → 追踪器拿到一样的 velocity
3. **sweep** — 硬件自动弯音 → 追踪器看不到频率变化
4. **arpeggio** — 引擎快速切换音高模拟和弦 → 追踪器产生碎片音符

## 对 RAM 分析路线的启发

RAM 分析拿到的数据是音乐引擎的"乐谱"——音符、时长、乐器编号。但要生成准确的 MIDI，还需要**模拟硬件单元**：

1. **Envelope 模拟**：从乐器定义中读取 envelope 参数 → 生成 MIDI CC 曲线
2. **Sweep 模拟**：从 sweep 参数计算弯音曲线 → 生成 pitch bend 事件
3. **Length Counter**：用时长表确定实际音符长度
4. **DMC**：跳过（MIDI 无法表示 DPCM 采样）

乐器定义应该在 ROM 中音乐数据附近，包含：
- duty cycle (0-3)
- volume/envelope (period, loop flag)
- sweep 参数 (enable, period, negate, shift)

## 音频渲染路线方案

如果走音频渲染路线（与 RAM 分析互补）：

```
NSF → Cpu6502 执行 → APU 寄存器写入 → Nes_Apu (Blargg)
                                            ↓
                                    带限合成 → PCM 音频
                                            ↓
                                    FFT/自相关 → 音高检测
                                            ↓
                                    音符序列 → MIDI
```

已有 `Nes_Snd_Emu` 库可以直接使用，无需从零实现 APU。

需要添加的部分：
1. `Nes_Apu` 集成到现有 CPU 模拟器
2. DMC reader callback（从 NSF ROM 读采样数据）
3. 音频输出到 WAV 文件
4. 音高检测算法（FFT, YIN, pYIN, CREPE 等）

优点：通用，任意 NSF 都能跑
缺点：复音段落检测困难，音色分离复杂

## VirtuaNES 启示：门控条件让寄存器追踪可行（2026-06-27）

VirtuaNES 的 NSF 琴键可视化与听觉完美吻合。它的做法：

**也是读 APU 当前频率**（和我们的 `osc_period()` 一样，post-sweep），但加了门控条件：

```
APU_INTERNAL::GetFreq(ch):
  1. if !enable              → return 0
  2. if len_count <= 0       → return 0  ★ 关键
  3. if freq < 8             → return 0  (低于可听范围)
  4. if !swp_inc && freq > freqlimit → return 0  (sweep 到底)
  5. if !volume              → return 0
  6. return cpu_clock/(16*(freq+1)) or cpu_clock/(32*freq)
```

**关键差异**：
- 我们之前：记录每一个 APU 寄存器写入 → 碎音符
- VirtuaNES：每帧读当前状态 + 门控 → 连续长音

`len_count <= 0` 的检查是最重要的 — 它过滤了两次 re-trigger 之间的静音间隔。
这也解释了为什么我们之前 nsff2midi 的寄存器追踪 86% 失败 — 不是因为读 APU 寄存器本身错误，而是缺少适当的门控。

参考代码位置见 [[virtuanes-reference]]。

## 相关记忆
- [[virtuanes-reference]] — VirtuaNES 完整代码定位
- [[nsf-project-overview]] — 项目结构
- [[nsf-cpu-emulator]] — CPU 模拟器实现
- [[nsf-format-knowledge]] — NSF 格式规范
- [[converter-framework]] — 转换框架
