# nsf2midi

**NES 音乐文件 (NSF) → MIDI 转换器**

> 🚧 **项目仍处于施工阶段** — 目前已完成 NSF → MIDI 的核心转换功能，后续计划支持 MIDI → Minecraft NBS 等方向。

## 这是什么？

一个将 NES NSF 音乐文件转换为标准 MIDI 文件的工具。基于 VirtuaNES 源码的门控 APU 追踪方案，通过 6502 CPU 模拟执行 NSF 的 INIT/PLAY 例程，逐帧读取 APU 内部状态并提取音符事件。

## 快速开始

```bash
# 编译
g++ -std=c++11 -O2 converter/nsf2midi_virtuanes.cpp \
    converter/apu_hw.cpp converter/midi_writer.cpp \
    nsf_cpu/cpu_6502.cpp nsf_cpu/nsf_bus.cpp \
    -I nsf_cpu -I converter -o nsf2midi

# 使用
./nsf2midi song.nsf                    # 转换第一首
./nsf2midi -n 5 song.nsf               # 转换第 6 首 (0-indexed)
./nsf2midi -f 1800 song.nsf            # 指定模拟 1800 帧 (~30 秒 NTSC)
./nsf2midi -Q song.nsf                 # 开启网格量化
```

## 选项

| 选项 | 说明 | 默认值 |
|------|------|--------|
| `-n <song>` | 曲目编号 (0-indexed) | 0 |
| `-f <frames>` | 最大模拟帧数 (600=10秒, 1800=30秒) | 3600 |
| `-b <bpm>` | 手动指定 BPM | 150 |
| `-i <inst>` | Noise 通道 GM 乐器编号 | 117 |
| `-I <inst>` | 所有通道统一 GM 乐器 (调试) | 关闭 |
| `-Q` | 开启网格量化 | 关闭 |
| `-o <path>` | 指定输出路径 | 自动命名 |
| `-t <path>` | 指定 timing CSV 路径 | 自动命名 |

## ⚠️ 关于 BPM 对齐与量化

NSF 音乐引擎以 **NES 帧**（NTSC ≈ 60Hz，PAL ≈ 50Hz）为单位驱动，而非真实时间。这意味着：

- 音符的起始位置被量化到帧边界（≈16.7ms 粒度），而非 MIDI 标准的 tick 网格
- 引擎内部的 jitter（如 17/18 帧交替）会干扰 BPM 检测
- 自动 BPM 检测可能不完美，尤其对琶音密集或不规整节奏的歌曲

**建议：量化开启 (`-Q`) 和关闭各试一次，挑选听感较好的结果。**

- **不开量化**（默认）：保留原始帧时序，节奏忠实但可能有微妙的不稳定感
- **开启量化** (`-Q`)：音符吸附到均匀节奏网格，听感更规整，但不适用于琶音歌曲和节奏不规整的歌曲

如果自动 BPM 检测偏差较大，可使用 `-b` 手动指定 BPM 值。

## 转换原理

```
NSF 文件 → CPU 模拟执行 INIT/PLAY → APU 寄存器写入 → 门控状态读取 → 音符检测 → MIDI 输出
```

核心基于 [VirtuaNES](https://github.com/emuon/VirtuaNES) 的 `APU_INTERNAL::GetFreq()` 门控逻辑：通过长度计数器、音量、sweep 等五个条件过滤硬件伪影，准确判断通道是否真正在发声。

详见 [`doc/development-history.md`](doc/development-history.md) 了解本项目走过的完整研发路线。

## 文档

| 文档 | 内容 |
|------|------|
| [converter/README.md](converter/README.md) | 转换器详细说明、代码参与度 |
| [nsf_cpu/README.md](nsf_cpu/README.md) | 6502 CPU 模拟器 + NSF 总线架构 |
| [doc/nsf_format.md](doc/nsf_format.md) | NSF 文件格式规范 |
| [doc/nbs_format.md](doc/nbs_format.md) | Minecraft NBS 格式规范 |
| [doc/development-history.md](doc/development-history.md) | 开发路线弯路总结（5条路线的教训） |
| [doc/fe-gaiden-engine.md](doc/fe-gaiden-engine.md) | Fire Emblem Gaiden 音乐引擎逆向 |
| [doc/virtuanes-reference.md](doc/virtuanes-reference.md) | VirtuaNES 参考实现分析 |

## 许可证

待定
