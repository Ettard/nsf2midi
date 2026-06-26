---
name: fe-gaiden-engine
description: Fire Emblem Gaiden (Intelligent Systems) 音乐引擎逆向结果：频率表位置、音符编码、乐器参数、数据格式
metadata: 
  node_type: memory
  type: reference
  originSessionId: 89e9f131-63af-41af-bc02-3a5d9cb1b810
---

# Fire Emblem Gaiden 音乐引擎逆向结果

## 架构

```
歌曲索引 ($C075+song) → ×2 → 指针表 ($92DF) → 歌曲头 (5个16-bit指针)
                                                   ↓
                            ch0→Pulse1  ch1→Pulse2  ch2→Triangle  ch3→Noise
```

## 频率表

**位置**: $86F8 (bank 0, 代码段)
**格式**: (timer_high_byte, timer_low_byte) 对，big-endian
**条目数**: 96+ (note codes 0-95+)
**字节序**: 第一个字节 = $4003 值 (bits 7-3 = 不用, bits 2-0 = timer高3位)
          第二个字节 = $4002 值 (timer低8位)

```
提取方式:
  hi = bus.read($86F8 + code*2)
  lo = bus.read($86F8 + code*2 + 1)
  timer = lo | ((hi & 7) << 8)
  freq = 1789773.0 / (16 * (timer + 1))
  midi = round(12 * log2(freq/440) + 69)
```

**已知校准点**:
- code $00 → timer=$7FF (2047) → 54.6 Hz → A1 (MIDI 33)
- code $18 (24) → timer=$1C4 (452) → 246.9 Hz → B3 (MIDI 47)
- code $1D (29) → 需要查表

注意: 频率表有很多连续重复项 (entries 1-2 相同)，说明不是每码=1半音。

## 音符处理流程 (每通道)

从反汇编 ($8201-$824D) 重建的伪代码:
```
1. CMP note_code, #$7F    ; 检查是否休止符
2. ADC $063B,X            ; 加上移调偏移
3. ASL A → TAY            ; ×2, 作为频率表索引
4. LDA $86F8,Y            ; 加载 timer_high+length
5. ORA $0612,X            ; OR 进 length 位
6. STA $4003,Y_base       ; 写入 $4003/$4007
7. LDA $86F9,Y            ; 加载 timer_low
8. STA $4002,Y_base       ; 写入 $4002/$4006
9. LDA $0616,X            ; 加载 sweep 参数
10. STA $4001,Y_base      ; 写入 $4001/$4005
11. LDA $0613,X           ; 加载 duty+volume
12. STA $4000,Y_base      ; 写入 $4000/$4004
```

Y_base = X×2 (Pulse1: X=0→$4000, Pulse2: X=2→$4004)

## 乐器参数 (RAM $06xx 区域)

每个通道在 RAM 中的状态 (X = 通道偏移 0/2/4/6):

| 地址 | 内容 | 说明 |
|------|------|------|
| $0600+X | 通道使能标志 | 01=活跃 |
| $0610+X | 歌曲速度 / tick | 初始化值 $17 |
| $0613+X | duty/volume 初始值 | 写入 $4000/$4004 |
| $0616+X | sweep 初始值 | 写入 $4001/$4005 |
| $0621+X | 当前音量 | 每帧更新，软件包络 |
| $0624+X | timer_low 缓存 | |
| $0625+X | timer_high 缓存 | |
| $062A+X | 包络状态 | |
| $062B+X | 包络计数器 | |
| $063B+X | 移调偏移 | 用于频率表索引调整 |
| $00E0+X | 数据指针 (低) | 当前读取位置 |
| $00E1+X | 数据指针 (高) | |
| $00E8+X | 包络参数 | |
| $00EC+X | 包络参数 | |

## 软件包络

引擎每帧调用音量更新例程 ($82C0-$82EA)，从 $0621+X 读取当前音量写入 $4000/$4004。
不同帧写入不同值来模拟包络衰减: $3F → $3C → $35 (vol=15→12→5)。

## 音乐数据格式

`$00-$7E`: 音符码 (索引频率表)
`$7F`: 休止符
`$80-$8F`: 时长指令
`$90-$9F`: 乐器切换
`$C0-$CF <arg>`: 带参数指令 (移调? 段头?)
`$BE $00`: 轨道头
`$EF`: 乐句结束
`$FC`: 轨道结束
`$FE`: 段结束

## 剩余待逆向

1. 乐器定义的 ROM 来源 — $0613/$0616 的初始值从哪里加载
2. 时长指令的精确含义 — 单位和计算方法
3. $C0 指令的移调参数 — 如何影响 $063B
4. 歌曲循环机制 — $FC 之后的处理
5. Noise 通道的音符映射

## 相关记忆
- [[apu-emulation-knowledge]] — APU 模拟架构
- [[nsf-cpu-emulator]] — CPU 模拟器
- [[converter-framework]] — 转换框架
