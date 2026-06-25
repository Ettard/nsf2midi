// ============================================================
// ram2midi — 基于 RAM/ROM 数据直接解析的 NSF→MIDI 转换器
//
// 针对 Fire Emblem Gaiden (Intelligent Systems 引擎) 的音乐数据格式：
//   $00-$7F: 音符音高（半音偏移量，需加 base_note）
//   $80-$FF: 指令字节
//     $80-$8F: 时长指令 (dur = byte & 0x0F 帧)
//     $83:       乐句开始
//     $95:       乐器设置
//     $C0 <arg>: 移调指令
//     $C1 <arg>: 段头
//     $BE:       轨道头
//     $E2/$E4:  发音法
//     $EF:       乐句结束
//     $FC:       轨道结束
//     $FE:       段结束
//
// 编译：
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
// 数据解码器
// ============================================================
struct DecodedNote {
    int midi_note;      // MIDI 音符号
    int duration;       // 时长（帧）
    int channel;        // 通道 0-4
};

struct DecodeState {
    int base_note;      // 当前基础音高偏移
    int default_dur;    // 默认时长
    int pos;            // 当前解码位置
};

// NES 音高编码 → MIDI 音符号
// 校准方式：对比寄存器追踪输出的 MIDI 音符和音乐数据中的原始编码
//   e.g., $18 → B3 (MIDI 47), so code 24 → MIDI 47, base = 23
static int note_code_to_midi(int code) {
    const int BASE = 23;  // 最低音 ~B0
    return BASE + code;
}

// 解码一个通道的数据流
// 数据格式 (Intelligent Systems 引擎):
//   $00-$7E: 音符 (音高编码, midi = code + 23)
//   $7F:     休止符
//   $80-$8F: 设置时长 (低 4 位 = 时长, 单位待定)
//   $90-$9F: 乐器/音色
//   $BE/$BF: 轨道头标记 (跳过后续参数)
//   $C0-$CF: 带 1 字节参数指令 (跳过参数)
//   $E0-$EF: 效果/乐句标记
//   $FC:     轨道结束
static std::vector<DecodedNote> decode_channel(
    NsfBus& bus, uint16_t data_addr,
    int channel, int max_bytes = 1000)
{
    std::vector<DecodedNote> notes;
    int pos = 0;
    int cur_dur = 8;       // 默认时长 (帧)
    int pending_note = -1; // 待输出的音符 (-1 = none)
    bool phrase_active = false;

    while (pos < max_bytes) {
        uint16_t addr = data_addr + pos;
        if (addr >= 0x10000) break;

        uint8_t b = bus.read(addr);
        pos++;

        if (b >= 0x80) {
            // === 指令字节 ===
            if (b >= 0x80 && b <= 0x8F) {
                // 时长指令: 低 4 位 = 新时长
                int dur = (b & 0x0F);
                if (dur > 0) cur_dur = dur * 2;  // 每单位 = 2 帧
            }
            else if (b >= 0x90 && b <= 0x9F) {
                // 乐器指令 — 无参数
            }
            else if (b == 0xBE || b == 0xBF) {
                // 轨道头 — 跳过 1 字节
                pos++;
            }
            else if (b >= 0xC0 && b <= 0xCF) {
                // 带参数指令 — 跳过 1 字节参数
                pos++;
            }
            else if (b == 0xEF) {
                // 乐句结束 — 输出待定音符
                if (pending_note >= 0) {
                    DecodedNote dn;
                    dn.midi_note = pending_note;
                    dn.duration = cur_dur;
                    dn.channel = channel;
                    notes.push_back(dn);
                    pending_note = -1;
                }
                phrase_active = false;
            }
            else if (b == 0xFC) {
                // 轨道结束
                goto done;
            }
            // else: 其他指令 (忽略)
        }
        else if (b == 0x7F) {
            // 休止符 — 输出待定音符，插入休止
            if (pending_note >= 0) {
                DecodedNote dn;
                dn.midi_note = pending_note;
                dn.duration = cur_dur;
                dn.channel = channel;
                notes.push_back(dn);
                pending_note = -1;
            }
        }
        else {
            // 音符字节 ($00-$7E)
            int midi = note_code_to_midi(b);
            if (midi >= 0 && midi <= 127) {
                // 输出前一个待定音符
                if (pending_note >= 0) {
                    DecodedNote dn;
                    dn.midi_note = pending_note;
                    dn.duration = cur_dur;
                    dn.channel = channel;
                    notes.push_back(dn);
                }
                pending_note = midi;
                phrase_active = true;
            }
        }
    }
done:
    // 输出最后一个待定音符
    if (pending_note >= 0) {
        DecodedNote dn;
        dn.midi_note = pending_note;
        dn.duration = cur_dur;
        dn.channel = channel;
        notes.push_back(dn);
    }

    return notes;
}

// ============================================================
// 主转换函数
// ============================================================
static bool convert_song_ram(
    NsfBus& bus,
    const NsfHeader& header,
    int song_num,
    const char* outpath)
{
    // 歌曲数据指针表的位置
    // 需要通过 INIT 来获取...但我们可以直接从 ROM 读取
    // 查找 $92DF 处的歌曲指针表
    uint16_t song_table_addr = 0x92DF;

    // 从 NSF 头获取帧率
    int frame_interval_us = header.ntsc_speed;
    if (frame_interval_us < 100 || frame_interval_us > 100000)
        frame_interval_us = 16666;
    int frame_rate_hz = (int)(1000000.0 / frame_interval_us + 0.5);

    // 查找歌曲索引 → 歌曲头指针
    // 这个映射在 INIT 代码中：LDA $C075+song → ×2 → 索引 $92DF 表
    uint8_t song_index = bus.read(0xC075 + song_num);
    uint16_t ptr_addr = song_table_addr + song_index * 2;
    uint16_t song_hdr = bus.read(ptr_addr) | (bus.read(ptr_addr + 1) << 8);

    if (song_hdr < 0x8000 || song_hdr >= 0x10000) {
        fprintf(stderr, "  Invalid song header pointer: $%04X\n", song_hdr);
        return false;
    }

    printf("  Song %d: index=$%02X  song_hdr=$%04X\n", song_num + 1, song_index, song_hdr);

    // 从歌曲头读取 5 个通道指针
    uint16_t ch_ptrs[5];
    for (int i = 0; i < 5; i++) {
        ch_ptrs[i] = bus.read(song_hdr + i*2) | (bus.read(song_hdr + i*2 + 1) << 8);
        printf("  ch[%d] ptr = $%04X\n", i, ch_ptrs[i]);
    }

    // 解码每个通道
    std::vector<DecodedNote> all_notes;
    for (int ch = 0; ch < 4; ch++) {
        if (ch_ptrs[ch] >= 0x8000 && ch_ptrs[ch] < 0x10000) {
            auto notes = decode_channel(bus, ch_ptrs[ch], ch, 500);
            printf("  ch[%d]: decoded %zu notes\n", ch, notes.size());
            for (auto& n : notes) all_notes.push_back(n);
        }
    }

    if (all_notes.empty()) {
        fprintf(stderr, "  No notes decoded\n");
        return false;
    }

    // 按通道和时间排序
    std::sort(all_notes.begin(), all_notes.end(),
        [](const DecodedNote& a, const DecodedNote& b) {
            return a.channel < b.channel;
        });

    // 转换为 MIDI
    MidiWriter midi;
    midi.set_frame_rate(frame_rate_hz);
    midi.set_tempo_bpm(150);

    // 设置音色
    midi.add_program_change(0, 0, 80);  // Pulse 1 → Square
    midi.add_program_change(0, 1, 80);  // Pulse 2 → Square
    midi.add_program_change(0, 2, 89);  // Triangle → Pad
    midi.add_control_change(0, 0, 7, 100);
    midi.add_control_change(0, 1, 7, 100);
    midi.add_control_change(0, 2, 7, 100);

    // 按通道累积时间
    int ch_tick[4] = {0, 0, 0, 0};

    int total_notes = 0;
    for (auto& dn : all_notes) {
        int ch = dn.channel;
        if (ch < 0 || ch >= 4) continue;

        int midi_ch;
        if (ch == 0) midi_ch = 0;       // Pulse 1
        else if (ch == 1) midi_ch = 1;  // Pulse 2
        else if (ch == 2) midi_ch = 2;  // Triangle
        else continue;                   // Noise — skip for now

        int note = dn.midi_note;
        if (note < 0 || note > 127) continue;

        int dur_frames = dn.duration;
        if (dur_frames < 1) dur_frames = 8;
        if (dur_frames > 240) dur_frames = 240;

        int tick_start = midi.frame_to_tick(ch_tick[ch]);
        int dur_tick = midi.ms_to_ticks(dur_frames * 1000 / frame_rate_hz);
        if (dur_tick < 1) dur_tick = midi.ticks_per_frame();

        midi.add_note_on(tick_start, midi_ch, note, 90);
        midi.add_note_off(tick_start + dur_tick, midi_ch, note, 0);

        ch_tick[ch] += dur_frames;
        total_notes++;
    }

    if (!midi.write(outpath)) {
        fprintf(stderr, "  FAILED to write: %s\n", outpath);
        return false;
    }
    printf("  -> %s  (%d notes, RAM-based decode)\n", outpath, total_notes);
    return true;
}

int main(int argc, char** argv) {
    const char* filepath = nullptr;
    const char* outpath = nullptr;
    int song_num = 0;
    bool batch = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-a") == 0) {
            batch = true;
        } else if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) {
            song_num = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            outpath = argv[++i];
        } else if (argv[i][0] != '-') {
            filepath = argv[i];
        }
    }

    if (!filepath) { fprintf(stderr, "Usage: %s [-a] [-n song] [-o out.mid] <file.nsf>\n", argv[0]); return 1; }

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

    printf("ram2midi: %s  [%d song(s)]\n", filepath, header.total_songs);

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
        if (convert_song_ram(bus, header, s, path)) ok++;
    }
    printf("Done. %d/%d converted.\n", ok, last - first);
    return ok ? 0 : 1;
}
