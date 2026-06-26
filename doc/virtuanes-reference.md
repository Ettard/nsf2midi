---
name: virtuanes-reference
description: VirtuaNES 模拟器 NSF 播放 + 琴键可视化的代码定位和核心实现分析
metadata:
  node_type: memory
  type: reference
  originSessionId: cd6325af-156a-42c1-8349-499e44de7cc7
---

# VirtuaNES NSF 播放器 — 参考实现

## 概述

VirtuaNES 的 NSF 播放器带琴键可视化，与听觉完全吻合。这是验证过的参考实现。

## 代码索引

### NSF 文件加载
- **`NES/Mapper/MapperNSF.cpp:327-475`** — `MapperNSF::Reset()`
  - 读 NSF header → `nsfheader`
  - 设置 bankswitching（有/无）
  - 向 WRAM 写入启动代码（bootstrap）:
    ```
    $A700: JMP $4700       ; 等待循环（哨兵）
    $A710: JSR InitAddr    ; 初始化入口
    $A720: JSR PlayAddr    ; 每帧播放入口
    ```
  - 构建 `Freq2KeyTbl[97]` — A4=440Hz 参考，-0.5 半音偏移阈值表

### NSF 播放循环
- **`NES/NES.cpp:808-866`** — 主帧循环中的 NSF 逻辑
  - INIT: PC=$4710, A=songno, X=mode, 运行直至 PC=$4700
  - PLAY: PC=$4720, 运行直至 PC=$4700
- **`NES/NES.cpp:870-881`** — `SetNsfPlay()` / `SetNsfStop()`
- **`NES/NES.h:97-99,307-310`** — 声明 + 状态变量

### 播放/暂停/曲目控制
- **`NES/Mapper/MapperNSF.cpp:578-623`** — `MapperNSF::VSync()`
  - 按钮映射: bit0=Play(上), bit1=Stop(下), bit2=Prev(左), bit3=Next(右), bit4=-16, bit5=+16
  - 连发: 初始延迟 20 帧, 之后 8 帧重复

### 琴键渲染
- **`NES/Mapper/MapperNSF.cpp:670-777`** — 绘制部分
  - 对每个通道: `DrawKey(GetKeyTable(nes->apu->GetChannelFrequency(ch_id)))`
  - Noise/DPCM: 布尔值检查（有/无声）→ 画打击乐 bar
- **`NES/Mapper/MapperNSF.cpp:853-866`** — `GetKeyTable(freq)`
  - 频率 Hz → 琴键索引 0-95，`Freq2KeyTbl` 二分查找
- **`NES/Mapper/MapperNSF.cpp:868-878`** — `DrawKey(key)`
  - 键索引 → 位图 + 位置（上段 O5-O8，下段 O1-O4）
- **`NES/Mapper/MapperNSF.cpp:446`** — `Freq2KeyTbl` 构建
  - `Freq2KeyTbl[i] = 440*256*pow(2, (i-45-0.5)/12)`

### APU 频率提取（★最关键）
- **`NES/APU.cpp:512-546`** — `APU::GetChannelFrequency(INT no)`
  - 通道 ID 路由: $0000-$0004=Internal, $0100=VRC6, $0300=FDS, $0400=MMC5, $0500=N106, $0600=FME7, $0700=VRC7
- **`NES/ApuEX/APU_INTERNAL.cpp:567-610`** — **`APU_INTERNAL::GetFreq(INT ch)`**
  - **门控条件**:
    1. `!enable` → 0
    2. `len_count <= 0` → 0（硬件长度计数器已过期）★
    3. `freq < 8` → 0（低于可听范围）
    4. `!swp_inc && freq > freqlimit` → 0（sweep 向下到底）
    5. `!volume` → 0（音量为零）
  - Pulse: `freq_hz = cpu_clock / (16 * (freq + 1))`
  - Triangle: `freq_hz = cpu_clock / (32 * freq)`
  - Noise/DPCM: 返回 1（布尔值，用于打击乐渲染）
- **`NES/ApuEX/APU_INTERNAL.h:73-180`** — `RECTANGLE`, `TRIANGLE`, `NOISE`, `DPCM` 结构体

## 核心实现要点

### 1. 门控条件（为什么 VirtuaNES 正确而我们的可视化不正确）

VirtuaNES 读的是 APU 当前频率（和 GME 的 `osc_period()` 一样），但它加了 gating:
- `len_count <= 0` 时返回 0 → 长度计数器两段之间的短暂静音被过滤
- `volume == 0` 时返回 0 → 包络衰减到底时不显示
- sweep 向下到底时返回 0 → 弯音尾巴被截断

### 2. 频率→琴键映射

用 A4=440Hz 参考，每个半音偏移 -0.5（阈值表设计），保证最近的半音匹配。
覆盖 MIDI 33-92 (A1-F#6)，共 96 键。

### 3. 每帧绘制

VSync() 每帧调用 — 读当前所有通道频率，实时映射到琴键。无状态追踪、无 note-on/off 检测 — 纯即时快照。

## 相关记忆
- [[apu-emulation-knowledge]] — 门控条件如何解决寄存器追踪问题
- [[nsf-cpu-emulator]] — 本项目 CPU 模拟器架构
- [[nsf-format-knowledge]] — NSF 格式规范
