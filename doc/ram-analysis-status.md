---
name: ram-analysis-status
description: 2026-06-26 最终：ram2midi v2 + 音符合并修复，24首对比结果
metadata:
  node_type: memory
  type: project
  originSessionId: 89e9f131-63af-41af-bc02-3a5d9cb1b810
---

# RAM 分析路线 — 当前状态 (2026-06-26 最终)

## 代码分支: ram-analysis

## 今日完成

### ram2midi v2 (converter/ram2midi.cpp) — 完全重写

#### 核心修复
1. **频率表 ($86F8)**: 修正字节顺序 `timer = byte1 | ((byte0 & 7) << 8)`
2. **ch[0] 解码**: $C0 参数范围验证 [-12,+12]，修复误解析 ($C0 $AB 被当 -85 移调)
3. **软件包络**: 三阶段模型 (指数衰减→持续→释音)，16 种乐器预设
4. **音符合并**: 连续相同音符码合并延长 duration（大幅减少碎片化）
5. **噪声通道**: GM 鼓音符重映射
6. **循环检测**: 向后跳转检测 + 验证

#### 音符合并修复效果 (24首 WAV vs MIDI 频谱对比)

| 指标 | 修复前 | 修复后 |
|------|--------|--------|
| 平均音符/首 | 272 | 220 (-19%) |
| 优秀 (>80%匹配) | 12首 | **15首** |
| 可接受 (50-80%) | 7首 | 5首 |
| 差 (<50%) | 5首 | 4首 |

显著改善: Song 6 (+12%), Song 18 (+22%), Song 32 (+15%)

#### 已知仍存在问题
- **Song 3**: 2885 音符, 21% 匹配 — 数据格式差异大
- **Songs 13/29**: 仅 12 个鼓音符, 0% 匹配 — 可能是 SFX
- **Song 14/31**: 0 音符 — 解码失败
- **WAV 60s vs MIDI ~10s**: MIDI 仅单次播放，WAV 多次循环
- **ch[0]/ch[1] 音符分布不均**: 部分歌曲 ch[0] 音符远少于 ch[1]

## 关键文件
- `converter/ram2midi.cpp` — v2 解码器
- `compare_audio.py` — WAV vs MIDI 频谱对比脚本
- `converter/check_ch0.cpp` — 已删除 (临时诊断)
- `memory/fe-gaiden-engine.md` — 引擎逆向

## 相关记忆
- [[fe-gaiden-engine]] — 引擎逆向细节
- [[apu-emulation-knowledge]] — APU 模拟
- [[nsf-cpu-emulator]] — CPU 模拟器
- [[converter-framework]] — 转换框架
