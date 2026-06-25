# NSF (NES Sound Format) 数据格式详解

> 本文档结合 `simple-nes/` 模拟器源码，详细描述 NSF 文件格式，读者可凭此文档独立实现 NSF 解码器。

---

## 1. 什么是 NSF

NSF（NES Sound Format）是从 NES（FC）游戏 ROM 中提取的音频数据文件。它不包含图像、游戏逻辑，**仅包含驱动 APU（Audio Processing Unit）发声的 6502 机器码和音序数据**。

NSF 本质上是一个 **精简的 NES ROM**：
- 有 6502 可执行代码（播放引擎 + 音乐数据）
- 没有 PPU（图像）相关内容
- CPU 仅通过写 APU 寄存器（$4000–$4017）来产生声音
- 由外部播放器（NSF Player）负责模拟 6502 CPU 和 APU

### 1.1 NSF 与 .nes ROM 的对比

| 特性 | .NES ROM | .NSF |
|------|----------|------|
| 包含内容 | 完整游戏：PRG + CHR + 游戏逻辑 | 仅音频：6502 音频驱动代码 + 音乐数据 |
| 图形输出 | 有（PPU 渲染） | 无 |
| 头格式 | iNES Header（16 字节） | NSF Header（128 字节） |
| CPU 模型 | 6502 + APU | 仅 6502 + APU |
| Mapper | 多种（MMC1/MMC3 等） | 通常无或简单 bankswitch |

---

## 2. NSF 文件结构总览

```
+-------------------+  $0000 (0)
|   NSF Header      |  128 字节 — 歌曲元信息
+-------------------+  $0080 (128)
|                   |
|   ROM Data        |  6502 代码 + 音频数据
|   (loaded at      |  加载到 CPU 地址空间的 load_addr
|    load_addr)     |
|                   |
+-------------------+  文件末尾
```

---

## 3. NSF Header 格式（128 字节）

### 3.1 结构定义

```c
typedef struct {
    uint8_t  magic[5];        // 签名 "NESM\x1A"
    uint8_t  version;         // 版本号
    uint8_t  total_songs;     // 总曲目数
    uint8_t  starting_song;   // 起始曲目（1-索引）
    uint16_t load_addr;       // ROM 数据加载地址（小端序）
    uint16_t init_addr;       // 初始化函数地址（小端序）
    uint16_t play_addr;       // 播放函数地址（小端序）
    char     song_name[32];   // 歌曲名（null 结尾）
    char     artist[32];      // 作者名（null 结尾）
    char     copyright[32];   // 版权信息（null 结尾）
    uint16_t ntsc_speed;      // NTSC 制式播放速度（Hz）
    uint8_t  bankswitch[8];   // 初始 bankswitch 值
    uint16_t pal_speed;       // PAL 制式播放速度（Hz）
    uint8_t  pal_ntsc_bits;   // PAL/NTSC 标识位
    uint8_t  extra_chip;      // 扩展音频芯片支持
    uint8_t  reserved[4];     // 保留字段
} nsf_header;
// sizeof(nsf_header) == 128
```

### 3.2 各字段详解

#### (1) Magic（5 字节）— 文件签名

| 偏移 | 值 | 含义 |
|------|-----|------|
| 0 | `'N'` (0x4E) | |
| 1 | `'E'` (0x45) | |
| 2 | `'S'` (0x53) | |
| 3 | `'M'` (0x4D) | |
| 4 | `0x1A` | DOS EOF 标记 |

验证代码参考 `simple-nes/core/cart.c:25`（.nes 使用 `"NES\x1A"`，NSF 使用 `"NESM\x1A"`）：

```c
// NSF 文件验证
assert(header->magic[0] == 'N' && header->magic[1] == 'E' 
    && header->magic[2] == 'S' && header->magic[3] == 'M' 
    && header->magic[4] == 0x1A);
```

#### (2) Version（1 字节）— 版本号

通常为 `0x01`。该字段指示 NSF 规范的版本。

#### (3) Total Songs（1 字节）— 总曲目数

NSF 文件包含的曲目总数。每首歌通过播放前调用 init 函数并传入曲目号来切换。

#### (4) Starting Song（1 字节）— 起始曲目

默认播放的曲目号。**1-索引**（第一首 = 1，不是 0）。

#### (5) Load Address（2 字节，小端序）— ROM 数据加载地址

NSF 数据在 6502 地址空间中的起始地址。常见值：
- `$8000` — 标准 ROM 区
- `$A000` — ROM 区下半部分
- `$6000` — 部分文件使用 WRAM 区

此地址到 `$FFFF` 之间的区域被 NSF 数据填满。如果文件末尾未到 `$FFFF`，剩余空间用 `$00` 填充。

#### (6) Init Address（2 字节，小端序）— 初始化函数地址

每首歌曲播放前，NSF 播放器应调用此地址。调用约定：
- **A 寄存器** = 曲目号（0-索引，即 starting_song - 1）
- **X 寄存器** = PAL/NTSC 标识（0 = NTSC, 1 = PAL/Dendy）
- **必须等待** init 函数返回后才能开始调用 play

典型 init 函数会：
1. 初始化 APU 寄存器（写 $4000–$4017）
2. 根据曲目号选择音乐数据指针
3. 设置音序器初始状态

#### (7) Play Address（2 字节，小端序）— 播放函数地址

NSF 播放器在**每一帧**调用此地址一次。调用时机：
- NTSC: 每 1/60 秒调用一次（60 Hz）
- PAL: 每 1/50 秒调用一次（50 Hz）

Play 函数负责：
1. 推进音序器状态
2. 写 APU 寄存器产生声音

#### (8) Song Name / Artist / Copyright（各 32 字节）

以 null（`\0`）结尾的字符串。未使用的字节应为 `$00`。

#### (9) NTSC Speed / PAL Speed（各 2 字节，小端序）

播放器调用 play 函数的时间间隔，以 1/1000000 秒（微秒）为单位。

标准的 NTSC NES 帧率 ≈ 60.0988 Hz，因此：
- NTSC Speed ≈ 1000000 / 60.0988 ≈ **16639 ($4100)**
- 但实际常用值为 **$1A**（即 16666 μs ≈ 60.002 Hz），保持向后兼容

如果 PAL Speed = 0，表示该 NSF 不支持 PAL 制式。

#### (10) Bankswitch Initial Values（8 字节）

NSF 支持简单的 bankswitching 机制。6502 地址空间中 `$5FF8`–`$5FFF` 这 8 个地址用作 bank 选择寄存器。向这些地址写入值会切换 `$8000`–`$FFFF` 区域中的 ROM bank。

Header 中这 8 个字节分别对应 $5FF8–$5FFF 的初始值。

| Header 偏移 | 对应地址 | 作用 |
|------------|---------|------|
| $70 | $5FF8 | Bank 0 区域选择 |
| $71 | $5FF9 | Bank 1 区域选择 |
| $72 | $5FFA | Bank 2 区域选择 |
| $73 | $5FFB | Bank 3 区域选择 |
| $74 | $5FFC | Bank 4 区域选择 |
| $75 | $5FFD | Bank 5 区域选择 |
| $76 | $5FFE | Bank 6 区域选择 |
| $77 | $5FFF | Bank 7 区域选择 |

> **Bank 映射规则**：每个 bank 寄存器对应 $8000–$FFFF 的一个 4KB 窗口。
>
> $5FF8 切换 $8000–$8FFF
> $5FF9 切换 $9000–$9FFF
> ...
> $5FFF 切换 $F000–$FFFF

#### (11) PAL/NTSC Bits（1 字节）

| 位 | 含义 |
|----|------|
| bit 0 | 如果为 1，该 NSF 支持 PAL 制式 |
| bit 1 | 如果为 1，该 NSF 支持 Dendy 制式 |
| bit 2–7 | 保留 |

#### (12) Extra Chip（1 字节）— 扩展音频芯片

指示是否使用额外的音频芯片：

| 位 | 芯片 |
|----|------|
| bit 0 | VRC6（3 个额外方波 + 1 个锯齿波） |
| bit 1 | VRC7（FM 合成，6 通道） |
| bit 2 | FDS（Famicom Disk System 音频） |
| bit 3 | MMC5（2 个额外方波 + 1 个 8-bit DAC） |
| bit 4 | Namco 163（8 通道波表合成） |
| bit 5 | Sunsoft 5B（方波，类似 AY-3-8910） |
| bit 6–7 | 保留 |

---

## 4. ROM 数据区

Header 之后紧跟 6502 机器码和音乐数据。数据被加载到 `load_addr` 开始的地址空间。

### 4.1 加载规则

```
ROM 数据大小 = 文件总大小 - 128（header 大小）
加载范围 = [load_addr, load_addr + ROM 数据大小)
```

如果加载后未填满到 `$FFFF`，剩余空间（`load_addr + data_size` 到 `$FFFF`）应用 `$00` 填充。

### 4.2 实际示例：Fire Emblem Gaiden.nsf

```
文件总大小: 32896 字节
Header: 128 字节
ROM 数据: 32768 字节 (32 KB)

Header 解析：
  magic:        NESM\x1A ✓
  version:      01
  total_songs:  35 (0x23)
  starting:     1
  load_addr:    $8000
  init_addr:    $C098
  play_addr:    $C1FB
  song_name:    "Fire Emblem Gaiden"
  artist:       ""
  copyright:    "1991 Nintendo"
  ntsc_speed:   $001A (?? — 实际是 $3C3F = 60 Hz 附近的周期值)
```

---

## 5. APU 寄存器详解

NSF 播放引擎通过写入以下地址来产生音频。下面结合 `simple-nes/core/apu.c` 说明每个寄存器的作用。

参考源码：`simple-nes/core/apu.c:303-449`（`apu_bus_write` 函数）

### 5.1 Pulse（方波）通道

NES APU 有 2 个 Pulse 通道，结构几乎完全相同。

#### Pulse 1: $4000–$4003 | Pulse 2: $4004–$4007

**$4000 / $4004 — Duty & Volume/Envelope**

```
7   6   5   4   3   2   1   0
DD  DD  L   C   E   E   E   E
│   │   │   │   └───┴───┴───┴── Envelope Period / 固定音量 (bit3–0)
│   │   │   └────────── Constant Volume (1 = 固定音量模式)
│   │   └────────── Length Counter Halt / Envelope Loop
│   └────────────── Duty Cycle 选择 (0–3)
└────────────────── 
```

Duty Cycle 表（`simple-nes/core/apu.c:14-19`）：
```c
static const u8 __duty_table[] = {
    0x40, // 01000000 (12.5%)
    0x60, // 01100000 (25%)
    0x78, // 01111000 (50%)
    0x9F, // 10011111 (25% 反相)
};
```

**$4001 / $4005 — Sweep Unit**

```
7   6   5   4   3   2   1   0
E   PPP N   S   S   S   0   0
│   │   │   └───┴───┘
│   │   │     Shift Count (0–7)
│   │   └── Negate (1 = 频率递减)
│   └────── Sweep Period (0–7)
└────────── Sweep Enable
```

Sweep 周期性地修改 Timer 值来改变音高。工作原理（`simple-nes/core/apu.c:476-486`）：
```c
if (square->sweep_enabled && square->sweep_shift_count) {
    // 每 (sweep_period + 1) 个 sweep tick 更新一次
    if (square->sweep_negative) {
        square->sequencer_period -= (square->sequencer_period >> square->sweep_shift_count);
    } else {
        square->sequencer_period += (square->sequencer_period >> square->sweep_shift_count);
    }
}
```

**$4002 / $4006 — Timer Low**

```
7   6   5   4   3   2   1   0
T   T   T   T   T   T   T   T
└───┴───┴───┴───┴───┴───┴───┴── Timer 低 8 位
```

**$4003 / $4007 — Timer High & Length Counter Load**

```
7   6   5   4   3   2   1   0
L   L   L   L   L   T   T   T
│   │   │   │   │   └───┴───┴── Timer 高 3 位
└───┴───┴───┴───┴── Length Counter 索引 (查表)
```

写入该寄存器触发（`simple-nes/core/apu.c:326-332`）：
1. 查表重载 Length Counter
2. 重置 Envelope（volume = 16）
3. 重载 Timer

Length Table（`simple-nes/core/apu.c:21-24`）：
```c
static const u8 __nes_length_table[] = {
    10, 254, 20,  2, 40,  4, 80,  6, 160,  8, 60, 10, 14, 12, 26, 14,
    12,  16, 24, 18, 48, 20, 96, 22, 192, 24, 72, 26, 16, 28, 32, 30
};
```

**波形频率与 Timer 的关系**：
$$f_{wave} = \frac{f_{cpu}}{16 \times (timer + 1)}$$

NTSC 下 $f_{cpu} \approx 1.789773$ MHz。

#### Pulse 通道状态结构（`simple-nes/core/apu.c:78-131`）

```c
typedef struct {
    // 寄存器值
    u8 envelope_period : 4;
    u8 constant_volume : 1;
    u8 loop_envelope   : 1;
    u8 duty            : 2;
    u8 sweep_shift_count : 3;
    u8 sweep_negative    : 1;
    u8 sweep_period      : 3;
    u8 sweep_enabled     : 1;
    u8 timer_low;
    u8 timer_high : 3;
    u8 length_counter_load : 5;

    // 运行时状态
    int enabled;
    int step;           // 0–15, 波形步进位置
    int volume;         // 当前包络音量 (0–15)
    int sequencer_period;
    float length_counter;
    float sweep_counter;
    float envelope_counter;
    float sequencer_counter;
} square_t;
```

### 5.2 Triangle（三角波）通道

**$4008–$400B**

三角波的特点是：没有音量控制、没有 Sweep，但有一个独特的 Linear Counter。

**$4008 — Linear Counter**

```
7   6   5   4   3   2   1   0
C   R   R   R   R   R   R   R
│   └───┴───┴───┴───┴───┴───┴── Reload Value (0–127)
└────────── Control Flag
```

- Control = 1: Length Counter 被 halt（持续发声），Linear Counter 不自减
- Control = 0: 正常衰减模式

**$400A — Timer Low**

**$400B — Timer High & Length Counter Load**

与 Pulse 相同结构。写入触发 Length Counter 重载 + Linear Counter 重载 + Timer 重载。

波形频率：
$$f_{wave} = \frac{f_{cpu}}{32 \times (timer + 1)}$$

三角波波形是 32 步的离散序列（`simple-nes/core/apu.c:505-543`）：
```c
// 三角波波形生成（32 步）
triangle->step = (triangle->step + 1) & 0x1f;
output = (triangle->step & 0x0f) ^ (0x10 - (bool)(triangle->step & 0x10));
output &= 0x0F;  // 0–15 范围
```

### 5.3 Noise（噪声）通道

**$400C–$400F**

**$400C — Envelope 控制**

与 Pulse 通道的 $4000 结构相同（bit5 = Length Halt, bit4 = Constant Volume, bit3–0 = Volume/Period）。

**$400E — Noise 控制**

```
7   6   5   4   3   2   1   0
M   -   -   -   P   P   P   P
│               └───┴───┴───┴── Period Index (0–15)
└────────── Mode (0 = 长模式/白噪声, 1 = 短模式/音调噪声)
```

Noise Period 表（`simple-nes/core/apu.c:30-31`）：
```c
static const int __ntsc_noise_period[] = {
    4, 8, 16, 32, 64, 96, 128, 160, 202, 254, 380, 508, 762, 1016, 2034, 4068,
};
```

Noise 使用 15-bit LFSR 生成伪随机序列（`simple-nes/core/apu.c:279-283`）：
```c
static inline void update_lfsr(noise_t *chan) {
    chan->lfsr |= (BIT(chan->lfsr, 0) ^ BIT(chan->lfsr, (chan->noise_mode) ? 6 : 1)) << 15;
    chan->lfsr >>= 1;
}
```

- 长模式（tap bit 1）: 32767 周期 → 听感如白噪声
- 短模式（tap bit 6）: 93 周期 → 听感如金属音

**$400F — Length Counter Load**

与 Pulse 相同结构（bit7–3 = Length Index）。

### 5.4 DMC（Delta Modulation Channel）通道

**$4010–$4013**

DPCM 采样播放通道，可以从 ROM 中读取 1-bit delta 编码的音频数据。

**$4010 — 控制寄存器**

```
7   6   5   4   3   2   1   0
I   L   -   -   R   R   R   R
│   │           └───┴───┴───┴── Rate Index (0–15)
│   └────────── Loop (1 = 循环播放)
└────────── IRQ Enable
```

DMC Rate 表（`simple-nes/core/apu.c:34-36`）：
```c
static const int __ntsc_dmc_period[] = {
    428, 380, 340, 320, 286, 254, 226, 214, 190, 160, 142, 128, 106, 84, 72, 54,
};
```

**$4011 — 直接输出值**

```
7   6   5   4   3   2   1   0
-   D   D   D   D   D   D   D
    └───┴───┴───┴───┴───┴───┴── DAC 值 (0–63)
```

直接设置输出电平，不影响采样计数器。

**$4012 — 采样地址**

```
实际地址 = $C000 + (value << 6)
```

**$4013 — 采样长度**

```
实际长度（字节） = (value << 4) + 1
```

DMC 的工作机制（`simple-nes/core/apu.c:585-623`）：
1. 从 ROM 的 `sample_address` 读取 1 字节
2. 按 LSB→MSB 逐位输出
3. 每个 bit 以 Timer 速率产生 delta：
   - bit = 1 → 输出 +2
   - bit = 0 → 输出 −2
4. 输出值钳制在 [0, 127]

### 5.5 APU 状态/使能寄存器 ($4015)

```
7   6   5   4   3   2   1   0
I   F   -   D   N   T   P2  P1
│   │       │   │   │   │   └── Pulse 1 Enable
│   │       │   │   │   └────── Pulse 2 Enable
│   │       │   │   └────────── Triangle Enable
│   │       │   └────────────── Noise Enable
│   │       └────────────────── DMC Enable
│   └────────────────────────── Frame Interrupt Flag (读)
└────────────────────────────── DMC Interrupt Flag (读)
```

参考 `simple-nes/core/apu.c:397-441`。写 0 到某位会立即静音对应通道并清零其 Length Counter。

### 5.6 Frame Counter ($4017)

```
7   6   5   4   3   2   1   0
S   I   -   -   -   -   -   -
│   │
│   └────────── IRQ Inhibit (1 = 禁用 Frame IRQ)
└────────────── Sequence Mode (0 = 4-step, 1 = 5-step)
```

控制 APU 内部帧计数器的模式和 IRQ 行为。

---

## 6. NSF 播放机制

### 6.1 CPU 内存映射

NSF 播放时的 6502 CPU 地址空间如下：

```
+-------------------+  $FFFF
|   ROM (NSF Data)  |  ← load_addr 到 $FFFF
|   (可含 bankswitch)|
+-------------------+  load_addr
|   未使用            |
+-------------------+  $6000
|   (可选 WRAM)      |  部分NSF使用
+-------------------+  $4020
|   APU / I/O        |  $4000–$4017 (声音寄存器)
+-------------------+  $4000
|   PPU 寄存器       |  NSF 通常不使用
+-------------------+  $2000
|   CPU RAM (2KB)    |  栈 ($0100–$01FF) + 零页 ($0000–$00FF) + 工作区
+-------------------+  $0000
```

参考：`simple-nes/core/bus.c:31-41`（bus_memory_map）和 `simple-nes/core/bus.c:56-83`（bus_read）

### 6.2 NSF 播放器逻辑（伪代码）

```c
// ===== 初始化 =====
nsf = load_nsf_file("song.nsf");
uint8_t ram[0x800];           // 2KB CPU RAM
uint8_t rom[load_addr..0xFFFF]; // ROM 区

// 加载 ROM 数据
memcpy(&rom[nsf.load_addr], nsf.rom_data, nsf.rom_data_size);

// 设置初始 bankswitch 值
for (int i = 0; i < 8; i++)
    rom[0x5FF8 + i] = nsf.bankswitch[i];

// ===== 初始化歌曲 =====
cpu_init();
cpu_set_A(nsf.starting_song - 1);  // 曲目号 (0-索引)
cpu_set_X(0);                       // NTSC
cpu_jump(nsf.init_addr);
while (cpu_running()) cpu_step();   // 等待 RTS 返回

// ===== 主循环 =====
frame_interval_us = nsf.ntsc_speed; // 微秒
while (playing) {
    cpu_jump(nsf.play_addr);
    while (cpu_running()) cpu_step(); // 等待 RTS 返回

    // CPU 在此期间写入了 APU 寄存器 ($4000–$4017)
    // 这些写入产生了声音

    sleep_us(frame_interval_us);
}
```

### 6.3 关键调用约定

| 调用 | A 寄存器 | X 寄存器 | 说明 |
|------|---------|---------|------|
| INIT | 曲目号 (0-索引) | PAL/NTSC (0=NTSC) | 初始化一次 |
| PLAY | 无要求 | 无要求 | 每帧调用 |

每次调用 **必须等待 6502 执行 RTS（$60）指令返回**后才能继续。

### 6.4 帧率与速度

- **NTSC**: 标准 60 Hz，init_addr 后每 ~16666 μs 调用 play_addr
- **PAL**: 标准 50 Hz，每 20000 μs 调用
- Header 中 ntsc_speed/pal_speed 精确指定了间隔

---

## 7. 非线性混音（Non-linear Mixing）

APU 各通道的输出不是简单相加，而是通过模拟电路混音。`simple-nes/core/apu.c` 实现了混音表：

### 7.1 Pulse Mixer

```c
// simple-nes/core/apu.c:34-66
// 两个方波通道的混音公式：
// output = 95.88 / (8128.0 / (p1 + p2) + 100.0)
static float __pulse_table[31]; // p1 + p2 ∈ [0, 30]
```

### 7.2 TND Mixer (Triangle + Noise + DMC)

```c
// simple-nes/core/apu.c:68-71, 660-671
// tnd = 159.79 / (1 / (triangle/8227.0 + noise/12241.0 + dmc/22638.0) + 100.0)
static float __tnd_table[16][16][128];
```

### 7.3 最终输出

```c
// simple-nes/core/apu.c:628-650
final_output = pulse_table[s0 + s1] + tnd_table[t][n][d];
```

---

## 8. 简单 NSF 解析流程

### 8.1 读取 Header

```c
// 1. 读取 128 字节 header
nsf_header header;
fread(&header, sizeof(nsf_header), 1, file);

// 2. 验证 magic
if (memcmp(header.magic, "NESM\x1A", 5) != 0)
    error("Not a valid NSF file");

// 3. 解析各字段
uint16_t load_addr = header.load_addr;  // 小端序
uint16_t init_addr = header.init_addr;
uint16_t play_addr = header.play_addr;
int total_songs = header.total_songs;
int starting_song = header.starting_song;
```

### 8.2 读取 ROM 数据

```c
// 计算 ROM 数据大小
fseek(file, 0, SEEK_END);
long file_size = ftell(file);
size_t rom_size = file_size - 128;

// 读取 ROM 数据
uint8_t* rom_data = malloc(rom_size);
fseek(file, 128, SEEK_SET);
fread(rom_data, 1, rom_size, file);
```

### 8.3 分析 APU 访问模式

对于 NSFe 分析工具，可以扫描 6502 代码，查找对 $4000–$4017 的写入指令：

- `STA $4xxx`（绝对寻址）→ 写寄存器 $4xxx
- `STX $4xxx` → 用 X 写寄存器
- `STY $4xxx` → 用 Y 写寄存器
- `STA ($xx),Y`（间接索引）→ 可能写 APU 区
- `STA ($xx,X)`（索引间接）→ 可能写 APU 区

对应的 6502 操作码：
- `8D xx xx` = STA Absolute
- `8E xx xx` = STX Absolute
- `8C xx xx` = STY Absolute
- `9D xx xx` = STA Absolute,X
- `99 xx xx` = STA Absolute,Y

---

## 9. 参考

- **simple-nes APU 实现**: `simple-nes/core/apu.c`
- **simple-nes CPU 实现**: `simple-nes/core/cpu.c`
- **simple-nes 总线实现**: `simple-nes/core/bus.c`
- **NSF 规范**: https://www.nesdev.org/wiki/NSF
- **NES APU 参考**: https://www.nesdev.org/wiki/APU
- **6502 指令集参考**: https://www.oxyron.de/html/opcodes02.html
