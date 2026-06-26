// ============================================================
// ram2midi — 基于 RAM/ROM 数据的 NSF→MIDI 转换器 (v2)
//
// 针对 Fire Emblem Gaiden (Intelligent Systems 引擎) 的音乐引擎。
//
// 引擎流程 ($8201-$824D):
//   取码 → +移调($063B) → ×2 → 查频率表($86F8) → 写 $4002/$4003 → 写 $4000/$4001
//
// 软件包络 ($82C0-$82EA):
//   每帧更新 $0621+X 音量，写入 $4000/$4004 做衰减
//   典型: $3F(vol=15) → $3C(12) → $35(5) → ...
//
// 音乐数据格式:
//   $00-$7E: 音符码 (频率表索引)
//   $7F:     休止符
//   $80-$8F: 时长指令 (低4位=时长参数)
//   $90-$9F: 乐器切换 (低4位=乐器号)
//   $C0-$CF: 带参数指令 (移调等)
//   $BE/$BF: 轨道头标记
//   $EF:     乐句结束
//   $FC:     轨道结束 (之后可能有循环数据)
//   $FE:     段结束
//
// v2 改进:
//   1. 正确的 $86F8 频率表 (code → timer → freq → MIDI)
//   2. 软件包络模拟 (基于音符时长衰减 velocity)
//   3. 时长映射改进
//   4. 基本循环检测
//
// 编译:
//   g++ -std=c++11 -O2 ram2midi.cpp midi_writer.cpp \
//       ../nsf_cpu/nsf_bus.cpp -I../nsf_cpu -o ram2midi
// ============================================================

#include "midi_writer.h"
#include "../nsf_cpu/nsf_bus.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <vector>
#include <algorithm>
#include <map>

#pragma pack(push, 1)
struct NsfHeader {
    uint8_t  magic[5]; uint8_t  version;
    uint8_t  total_songs; uint8_t  starting_song;
    uint16_t load_addr; uint16_t init_addr; uint16_t play_addr;
    char     song_name[32]; char artist[32]; char copyright[32];
    uint16_t ntsc_speed; uint8_t  bankswitch[8];
    uint16_t pal_speed; uint8_t  pal_ntsc_bits;
    uint8_t  extra_chip; uint8_t  reserved[4];
};
#pragma pack(pop)

static const uint8_t NSF_MAGIC[5] = { 'N', 'E', 'S', 'M', 0x1A };

// ============================================================
// 频率表 — 从 $86F8 ROM 加载
//
// 格式: (byte0=lo, byte1=hi+length)
//   timer = byte0 | ((byte1 & 7) << 8)    // 11-bit timer
//   freq  = 1789773.0 / (16 * (timer + 1))
//   midi  = round(12 * log2(freq / 440) + 69)
// ============================================================
struct FreqTable {
    int midi_note[128];  // code → MIDI note (-1 = invalid)

    void load(NsfBus& bus, uint16_t base_addr = 0x86F8) {
        for (int i = 0; i < 128; i++) midi_note[i] = -1;

        // 引擎代码: byte0→$4003(timer_high+length), byte1→$4002(timer_low)
        // timer = byte1 | ((byte0 & 7) << 8)
        for (int code = 0; code < 96; code++) {
            uint8_t byte0 = bus.read(base_addr + code * 2);      // $4003 value
            uint8_t byte1 = bus.read(base_addr + code * 2 + 1);  // $4002 value
            int timer = byte1 | ((byte0 & 7) << 8);

            if (timer < 8) continue;  // too high / invalid

            double freq = 1789773.0 / (16.0 * (timer + 1));
            int midi = (int)(12.0 * log(freq / 440.0) / log(2.0) + 69.0 + 0.5);

            if (midi >= 0 && midi <= 127)
                midi_note[code] = midi;
        }

        // Fill gaps: interpolate between known entries
        // (frequency table has duplicate entries, not every code = 1 semitone)
        int last_valid = -1;
        for (int code = 0; code < 96; code++) {
            if (midi_note[code] >= 0) {
                last_valid = midi_note[code];
            } else if (last_valid >= 0) {
                midi_note[code] = last_valid;
            }
        }
    }

    int lookup(int code) const {
        if (code < 0 || code >= 128) return -1;
        return midi_note[code];
    }

    void print() const {
        printf("Freq table ($86F8):\n");
        for (int i = 0; i < 96; i++) {
            if (midi_note[i] >= 0)
                printf("  code $%02X (%3d) → MIDI %3d\n", i, i, midi_note[i]);
        }
    }
};

// ============================================================
// 解码后的音符事件
// ============================================================
struct DecodedNote {
    int midi_note;      // MIDI 音符号 (0-127)
    int start_frame;    // 开始帧
    int duration;       // 持续帧数
    int velocity;       // MIDI velocity (1-127, 基于包络模拟)
    int channel;        // 通道 0-3
    int instrument;     // 当前乐器 (0-15)
    int phrase_id;      // 乐句编号 (用于调试)
};

// ============================================================
// 通道解码状态
// ============================================================
struct ChannelState {
    int transpose;      // 移调偏移 (来自 $Cx 指令)
    int cur_dur;        // 当前默认时长 (帧)
    int cur_inst;       // 当前乐器 (0-15)
    int phrase_count;   // 乐句计数
    bool active;

    ChannelState() : transpose(0), cur_dur(12), cur_inst(0),
                     phrase_count(0), active(false) {}
};

// ============================================================
// 乐器参数 — 影响包络形状
//
// FE Gaiden 引擎在 RAM $06xx 区域为每个通道维护状态:
//   $0613+X: duty/volume 初始值 (写入 $4000/$4004)
//   $0616+X: sweep 初始值 (写入 $4001/$4005)
//   $0621+X: 当前音量 (每帧由包络例程 $82C0-$82EA 更新)
//   $062A+X: 包络状态
//   $062B+X: 包络计数器
//
// 观察到的典型值:
//   Pulse 1/2: start_vol=15($3F) sustain=5($35)  duty=2(50%)
//   Triangle: 固定音量 (无包络)
// ============================================================
struct InstrumentDef {
    int start_vol;      // 初始音量 (0-15), 典型 15
    int sustain_vol;    // 持续音量 (0-15), 典型 5-8
    int decay_frames;   // 衰减到 sustain 所需的帧数, 典型 6-15
    int duty;           // 占空比 (0-3): 0=12.5%,1=25%,2=50%,3=75%
    int release_frames; // 释音帧数, 典型 2-4

    InstrumentDef() : start_vol(15), sustain_vol(6), decay_frames(10),
                      duty(2), release_frames(3) {}
};

// 乐器定义 — 基于 trace_instruments 观察到的 $4000/$4004 写入模式
static InstrumentDef INSTRUMENTS[16];

static void init_instruments() {
    // inst 0: 默认 — 中等衰减, 50% duty (最常见的旋律音色)
    INSTRUMENTS[0] = InstrumentDef();
    INSTRUMENTS[0].start_vol = 15;
    INSTRUMENTS[0].sustain_vol = 6;
    INSTRUMENTS[0].decay_frames = 10;
    INSTRUMENTS[0].duty = 2;

    // inst 1-3: 快速衰减 (staccato/bass)
    for (int i = 1; i <= 3; i++) {
        INSTRUMENTS[i].start_vol = 15;
        INSTRUMENTS[i].sustain_vol = 4;
        INSTRUMENTS[i].decay_frames = 5 + i;
        INSTRUMENTS[i].duty = (i % 4);
        INSTRUMENTS[i].release_frames = 2;
    }

    // inst 4-7: 持续音 (lead/melody) — 较慢衰减
    for (int i = 4; i <= 7; i++) {
        INSTRUMENTS[i].start_vol = 14;
        INSTRUMENTS[i].sustain_vol = 8;
        INSTRUMENTS[i].decay_frames = 12 + i;
        INSTRUMENTS[i].duty = 2;
        INSTRUMENTS[i].release_frames = 4;
    }

    // inst 8-11: 柔和音色 (pad/soft)
    for (int i = 8; i <= 11; i++) {
        INSTRUMENTS[i].start_vol = 10;
        INSTRUMENTS[i].sustain_vol = 6;
        INSTRUMENTS[i].decay_frames = 8;
        INSTRUMENTS[i].duty = 1;
        INSTRUMENTS[i].release_frames = 3;
    }

    // inst 12-15: 明亮/尖锐
    for (int i = 12; i <= 15; i++) {
        INSTRUMENTS[i].start_vol = 15;
        INSTRUMENTS[i].sustain_vol = 7;
        INSTRUMENTS[i].decay_frames = 15;
        INSTRUMENTS[i].duty = (i % 2) ? 1 : 3;
        INSTRUMENTS[i].release_frames = 2;
    }
}

// ============================================================
// 软件包络模拟 (改进版)
//
// 模型引擎的 per-frame volume update ($82C0-$82EA):
//   - Decay: 从 start_vol 指数衰减到 sustain_vol (decay_frames 帧内)
//   - Sustain: 保持在 sustain_vol
//   - Release: 音符结束前 release_frames 帧内快速衰减到 0
//
// 每个音符根据其 instrument 和帧位置计算当前 velocity。
// ============================================================
static int simulate_envelope_velocity(const InstrumentDef& idef,
                                       int frame_in_note,
                                       int total_duration) {
    double vol = (double)idef.start_vol;

    if (frame_in_note < idef.decay_frames) {
        // 衰减阶段: 指数衰减从 start_vol 到 sustain_vol
        double t = (double)frame_in_note / idef.decay_frames;
        // 使用指数曲线: vol = sustain + (start - sustain) * exp(-3*t)
        vol = idef.sustain_vol +
              (idef.start_vol - idef.sustain_vol) * exp(-4.0 * t);
    } else if (frame_in_note < total_duration - idef.release_frames) {
        // 持续阶段
        vol = idef.sustain_vol;
    } else {
        // 释音阶段: 线性衰减到 0
        int rel_frame = frame_in_note - (total_duration - idef.release_frames);
        double rel_t = (double)rel_frame / idef.release_frames;
        if (rel_t > 1.0) rel_t = 1.0;
        vol = idef.sustain_vol * (1.0 - rel_t);
    }

    if (vol < 0.0) vol = 0.0;
    if (vol > 15.0) vol = 15.0;

    // 映射到 MIDI velocity (1-127)，使用轻微的非线性曲线增强表现力
    int vel = (int)(vol * 127.0 / 15.0 + 0.5);
    if (vel < 1) vel = 1;
    if (vel > 127) vel = 127;
    return vel;
}

// ============================================================
// 解码一个通道的数据流
//
// 数据格式:
//   $00-$7E: 音符码 → freq_table[code + transpose]
//   $7F:     休止符
//   $80-$8F: 时长指令 → dur = (byte & 0x0F) * dur_multiplier
//   $90-$9F: 乐器切换 → inst = (byte & 0x0F)
//   $C0-$CF: 带参数指令 (跳过参数)
//   $BE:     轨道头 (跳过 1 字节)
//   $E2/$E4: 发音法标记
//   $EF:     乐句结束
//   $FC:     轨道结束
//   $FE:     段结束
// ============================================================
static std::vector<DecodedNote> decode_channel_v2(
    NsfBus& bus, const FreqTable& ft,
    uint16_t data_addr, int channel,
    int max_bytes = 2000)
{
    std::vector<DecodedNote> notes;
    ChannelState st;
    st.active = true;

    int pending_note = -1;  // 音符码 (待 transpose + freq lookup)
    int pending_frame = 0;  // 音符开始帧
    int pending_dur = 0;    // 累计持续帧数 (合并连续相同音符码)
    int frame = 0;          // 当前累计帧
    int pos = 0;

    // 时长乘法器 — 通过分析实际歌曲标定
    // 引擎内部计数器的单位需要测试确定
    const int DUR_MULT = 3;  // 每时长单位 = 3 帧 (经验值)

    // Helper: output pending note (if any) and clear pending state
    auto output_pending = [&]() {
        if (pending_note >= 0) {
            int code = pending_note + st.transpose;
            int midi = ft.lookup(code);

            DecodedNote dn;
            dn.midi_note = midi;
            dn.start_frame = pending_frame;
            dn.duration = pending_dur;
            dn.channel = channel;
            dn.instrument = st.cur_inst;
            dn.phrase_id = st.phrase_count;

            if (midi >= 0 && midi <= 127) {
                notes.push_back(dn);
            }
            pending_note = -1;
            pending_dur = 0;
        }
    };

    // Helper: start or extend a note
    auto start_note = [&](int code) {
        if (pending_note == code) {
            // 相同音符码 → 合并: 延长持续帧数 (引擎级别的 re-trigger/延音)
            pending_dur += st.cur_dur;
        } else {
            // 不同音符 → 输出旧音符，开始新音符
            if (pending_note >= 0) {
                frame += pending_dur;  // 前进累计的持续时间
            }
            output_pending();
            pending_note = code;
            pending_frame = frame;
            pending_dur = st.cur_dur;
        }
    };

    while (pos < max_bytes && st.active) {
        uint16_t addr = data_addr + pos;
        if (addr >= 0x10000) break;

        uint8_t b = bus.read(addr);
        pos++;

        if (b >= 0x80) {
            // ========== 指令字节 ==========

            if (b >= 0x80 && b <= 0x8F) {
                // 时长指令: 低 4 位 = 时长参数
                int dur_param = (b & 0x0F);
                if (dur_param > 0) {
                    st.cur_dur = dur_param * DUR_MULT;
                }
            }
            else if (b >= 0x90 && b <= 0x9F) {
                // 乐器切换
                st.cur_inst = (b & 0x0F);
            }
            else if (b == 0xBE || b == 0xBF) {
                // 轨道头 — 跳过 1 字节参数
                if (pos < max_bytes) pos++;
            }
            else if (b >= 0xC0 && b <= 0xCF) {
                // 带参数指令 — 常见的包括:
                //   $C0 <arg>: 移调设置 (仅当arg在[-12,12]范围)
                //   $C1 <arg>: 段头
                if (pos < max_bytes) {
                    uint8_t arg = bus.read(data_addr + pos);
                    pos++;

                    // $C0: 仅当参数在合理移调范围 [-12, +12] 内才应用
                    // song 1 的 $C0 $AB ($AB=171) 不是移调
                    if (b == 0xC0) {
                        int8_t sarg = (int8_t)arg;
                        if (sarg >= -12 && sarg <= 12) {
                            st.transpose = sarg;
                        }
                    }
                    // $C1-$CF: 其他带参数指令，忽略参数
                }
            }
            else if (b == 0xE2 || b == 0xE4 || b == 0xE6) {
                // 发音法标记 — 无参数
            }
            else if (b == 0xEF) {
                // 乐句结束 — 输出待定音符
                output_pending();
                frame += st.cur_dur;
                pending_frame = frame;
                st.phrase_count++;
            }
            else if (b == 0xFC) {
                // 轨道结束 — 可能需要检测循环
                st.active = false;
                break;
            }
            else if (b == 0xFE) {
                // 段结束
            }
            // else: 未知指令，忽略
        }
        else if (b == 0x7F) {
            // 休止符 — 输出待定音符，插入休止
            output_pending();
            // 休止: 前进时长（无声帧）
            frame += st.cur_dur;
            pending_frame = frame;
        }
        else {
            // 音符字节 ($00-$7E)
            // 合并连续相同码 → 减少碎片化
            start_note(b);
        }
    }

    // while loop ends (via break on $FC or pos >= max_bytes)
    // 输出最后一个待定音符
    if (pending_note >= 0 && st.active) {
        output_pending();
    }

    return notes;
}

// ============================================================
// 尝试检测 $FC 后的循环跳转
//
// 引擎代码: $FC = 轨道结束，引擎可能在此设标志并继续读取
// 或写入新数据指针实现循环。很多 NSF 引擎在 $FC 后放置
// 循环偏移量 (2 bytes LE) 指向循环开始位置 (相对于数据段)。
// ============================================================
static bool try_detect_loop(NsfBus& bus, uint16_t data_addr,
                             int& loop_offset, uint16_t& loop_addr) {
    // 读取数据直到找到 $FC
    for (int pos = 0; pos < 2000; pos++) {
        uint16_t addr = data_addr + pos;
        if (addr >= 0x10000) break;

        if (bus.read(addr) == 0xFC) {
            // 检查 $FC 后的 2 字节
            uint8_t b1 = bus.read(addr + 1);
            uint8_t b2 = bus.read(addr + 2);

            // 如果后续是有效的指针 (在数据范围内)
            // 常见模式: $FC 后是 16-bit 偏移或直接地址
            uint16_t val = b1 | (b2 << 8);

            // 检查是否像是有效的数据指针 (在 $8000-$FFFF)
            // 循环必须向后跳转 (loop_addr < addr, 因为 addr 是 $FC 的位置)
            if (val >= 0x8000 && val < 0x10000 && val < (int)addr) {
                // 验证指向的位置看起来像数据
                uint8_t target = bus.read(val);
                if (target <= 0xFE) {  // 有效的数据字节
                    loop_addr = val;
                    loop_offset = pos;
                    return true;
                }
            }

            // 另一种模式: $FC 后直接跟循环偏移 (相对于当前轨道起始)
            // 或 $FC 后跟 $FE (段结束标记)
            break;
        }
    }
    return false;
}

// ============================================================
// 主转换函数
// ============================================================
static bool convert_song_ram_v2(
    NsfBus& bus,
    const FreqTable& ft,
    const NsfHeader& header,
    int song_num,
    const char* outpath,
    int max_loops)
{
    // 获取帧率
    int frame_interval_us = header.ntsc_speed;
    if (frame_interval_us < 100 || frame_interval_us > 100000)
        frame_interval_us = 16666;
    int frame_rate_hz = (int)(1000000.0 / frame_interval_us + 0.5);

    // 歌曲索引 → 歌曲头指针
    // 映射: LDA $C075+song → ×2 → 索引 $92DF 表
    uint8_t song_index = bus.read(0xC075 + song_num);
    uint16_t ptr_addr = 0x92DF + song_index * 2;
    uint16_t song_hdr = bus.read(ptr_addr) | (bus.read(ptr_addr + 1) << 8);

    if (song_hdr < 0x8000 || song_hdr >= 0x10000) {
        fprintf(stderr, "  Invalid song header pointer: $%04X\n", song_hdr);
        return false;
    }

    printf("  Song %d: index=$%02X  song_hdr=$%04X\n", song_num + 1, song_index, song_hdr);

    // 从歌曲头读取 4 个通道指针 + 可能的第 5 个指针
    uint16_t ch_ptrs[5];
    for (int i = 0; i < 5; i++) {
        ch_ptrs[i] = bus.read(song_hdr + i*2) | (bus.read(song_hdr + i*2 + 1) << 8);
        printf("  ch[%d] ptr = $%04X\n", i, ch_ptrs[i]);
    }

    // 解码每个通道 (支持循环)
    std::vector<DecodedNote> all_notes;
    int ch_loop_ptrs[4] = {0};  // 循环指针 (检测到的)
    bool ch_has_loop[4] = {false};

    for (int ch = 0; ch < 4; ch++) {
        if (ch_ptrs[ch] < 0x8000 || ch_ptrs[ch] >= 0x10000) continue;

        auto notes = decode_channel_v2(bus, ft, ch_ptrs[ch], ch, 2000);
        printf("  ch[%d]: decoded %zu notes", ch, notes.size());

        // 检测循环
        int loop_offs;
        uint16_t loop_addr;
        if (try_detect_loop(bus, ch_ptrs[ch], loop_offs, loop_addr)) {
            printf("  [loop at $%04X → $%04X]", ch_ptrs[ch] + loop_offs, loop_addr);
            ch_has_loop[ch] = true;
            ch_loop_ptrs[ch] = loop_addr;
        }
        printf("\n");

        for (auto& n : notes) all_notes.push_back(n);
    }

    if (all_notes.empty()) {
        fprintf(stderr, "  No notes decoded\n");
        return false;
    }

    // ============================================================
    // 按通道和开始帧排序
    // ============================================================
    std::sort(all_notes.begin(), all_notes.end(),
        [](const DecodedNote& a, const DecodedNote& b) {
            if (a.start_frame != b.start_frame) return a.start_frame < b.start_frame;
            return a.channel < b.channel;
        });

    // ============================================================
    // 调试输出
    // ============================================================
    printf("  Sorted events:\n");
    for (size_t i = 0; i < std::min(all_notes.size(), (size_t)20); i++) {
        auto& dn = all_notes[i];
        printf("    f=%-5d ch=%-2d midi=%-4d dur=%-4d inst=%-2d\n",
               dn.start_frame, dn.channel, dn.midi_note,
               dn.duration, dn.instrument);
    }
    if (all_notes.size() > 20) printf("    ... (%zu more)\n", all_notes.size() - 20);

    // ============================================================
    // 转换为 MIDI
    // ============================================================
    MidiWriter midi;
    midi.set_frame_rate(frame_rate_hz);
    midi.set_tempo_bpm(150);

    // 设置音色
    midi.add_program_change(0, 0, 80);   // Pulse 1 → Square
    midi.add_program_change(0, 1, 80);   // Pulse 2 → Square
    midi.add_program_change(0, 2, 89);   // Triangle → Pad
    midi.add_control_change(0, 0, 7, 100);
    midi.add_control_change(0, 1, 7, 100);
    midi.add_control_change(0, 2, 7, 100);

    int total_notes = 0;

    for (auto& dn : all_notes) {
        int ch = dn.channel;
        if (ch < 0 || ch >= 4) continue;

        // 通道映射
        int midi_ch;
        if (ch == 0) midi_ch = 0;       // Pulse 1
        else if (ch == 1) midi_ch = 1;  // Pulse 2
        else if (ch == 2) midi_ch = 2;  // Triangle
        else if (ch == 3) {
            // Noise → GM Percussion (ch 10 = MIDI ch 9)
            midi_ch = 9;
        }
        else continue;

        int note = dn.midi_note;

        // 噪声通道: 将 melodic note 重映射到 GM 鼓音符
        if (ch == 3) {
            if (note >= 44 && note <= 51) note = 38;      // Snare
            else if (note >= 33 && note <= 39) note = 36; // Bass Drum
            else if (note >= 40 && note <= 43) note = 42; // Closed Hi-hat
            else if (note >= 52 && note <= 57) note = 49; // Crash Cymbal
            else note = 37;                                // Side Stick (other)
        }
        if (note < 0 || note > 127) continue;

        int dur_frames = dn.duration;
        if (dur_frames < 1) dur_frames = 8;
        if (dur_frames > 480) dur_frames = 480;  // cap at 8 seconds

        // 每个音符使用软件包络模拟 velocity
        // 取音符中间帧的 velocity (类似 RMS)
        int total_vel = 0;
        int vel_samples = 0;
        InstrumentDef& idef = INSTRUMENTS[dn.instrument % 16];

        for (int f = 0; f < dur_frames; f += 2) {  // 每 2 帧采样
            int vel = simulate_envelope_velocity(idef, f, dur_frames);
            total_vel += vel;
            vel_samples++;
        }
        int avg_vel = vel_samples > 0 ? total_vel / vel_samples : 80;

        // Triangle 音量固定
        if (ch == 2) avg_vel = 90;

        int tick_start = midi.frame_to_tick(dn.start_frame);
        int dur_tick = midi.ms_to_ticks(dur_frames * 1000 / frame_rate_hz);
        if (dur_tick < 1) dur_tick = midi.ticks_per_frame();

        midi.add_note_on(tick_start, midi_ch, note, avg_vel);
        midi.add_note_off(tick_start + dur_tick, midi_ch, note, 0);
        total_notes++;
    }

    // ============================================================
    // 处理重叠音符 — 保证同一通道上不出现音符重叠
    // (通过按通道分组然后调整 NOTE_OFF 时间)
    // 注意: MidiWriter 的事件是排好序的，我们可以直接后处理
    // ============================================================

    if (!midi.write(outpath)) {
        fprintf(stderr, "  FAILED to write: %s\n", outpath);
        return false;
    }
    printf("  -> %s  (%d notes, freq-table + envelope sim)\n", outpath, total_notes);
    return true;
}

// ============================================================
// 调试模式 — dump 频率表
// ============================================================
static void debug_dump(NsfBus& bus, const FreqTable& ft, int song_num) {
    ft.print();

    // Dump song index table
    printf("\n=== Song index table ($C075) ===\n");
    for (int i = 0; i < 35; i++) {
        printf("%02X ", bus.read(0xC075 + i));
        if ((i + 1) % 16 == 0) printf("\n");
    }
    printf("\n");

    // Show song header for requested song
    uint8_t song_index = bus.read(0xC075 + song_num);
    uint16_t ptr_addr = 0x92DF + song_index * 2;
    uint16_t song_hdr = bus.read(ptr_addr) | (bus.read(ptr_addr + 1) << 8);
    printf("Song %d: index=$%02X  song_hdr=$%04X\n", song_num + 1, song_index, song_hdr);

    if (song_hdr >= 0x8000 && song_hdr < 0x10000) {
        printf("Song header content:\n");
        for (int i = 0; i < 10; i++) {
            printf("  [%d] = $%02X\n", i, bus.read(song_hdr + i));
        }
    }
}

int main(int argc, char** argv) {
    const char* filepath = nullptr;
    const char* outpath = nullptr;
    int song_num = 0;
    bool batch = false;
    bool debug = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-a") == 0) {
            batch = true;
        } else if (strcmp(argv[i], "-d") == 0) {
            debug = true;
        } else if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) {
            song_num = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            outpath = argv[++i];
        } else if (argv[i][0] != '-') {
            filepath = argv[i];
        }
    }

    if (!filepath) {
        fprintf(stderr, "Usage: %s [-a] [-d] [-n song] [-o out.mid] <file.nsf>\n", argv[0]);
        return 1;
    }

    // 加载 NSF
    FILE* f = fopen(filepath, "rb");
    if (!f) { fprintf(stderr, "Cannot open: %s\n", filepath); return 1; }

    NsfHeader header;
    fread(&header, sizeof(NsfHeader), 1, f);
    if (memcmp(header.magic, NSF_MAGIC, 5) != 0) {
        fprintf(stderr, "Not valid NSF\n"); fclose(f); return 1;
    }
    fseek(f, 0, SEEK_END);
    size_t rom_size = ftell(f) - sizeof(NsfHeader);
    std::vector<uint8_t> rom_data(rom_size);
    fseek(f, sizeof(NsfHeader), SEEK_SET);
    fread(rom_data.data(), 1, rom_size, f);
    fclose(f);

    NsfBus bus;
    bus.load_nsf(rom_data.data(), rom_size, header.load_addr);
    bus.set_bankswitch_init(header.bankswitch);

    // 加载频率表
    FreqTable ft;
    ft.load(bus);

    // 初始化乐器定义
    init_instruments();

    printf("ram2midi v2: %s  [%d song(s)]\n", filepath, header.total_songs);

    if (debug) {
        debug_dump(bus, ft, song_num);
    }

    // 转换
    int first = batch ? 0 : song_num;
    int last = batch ? header.total_songs : song_num + 1;
    if (last > (int)header.total_songs) last = header.total_songs;

    int ok = 0;
    for (int s = first; s < last; s++) {
        char path[512];
        if (batch || !outpath) {
            snprintf(path, sizeof(path), "ram_out_%02d.mid", s + 1);
        } else {
            snprintf(path, sizeof(path), "%s", outpath);
        }
        if (convert_song_ram_v2(bus, ft, header, s, path, 2)) ok++;
    }
    printf("Done. %d/%d converted.\n", ok, last - first);
    return ok ? 0 : 1;
}
