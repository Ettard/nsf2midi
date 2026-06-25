// ============================================================
// nsf2midi — 将 NSF 转换为 MIDI (.mid)
//
// ** 已归档：寄存器追踪方案 — 请勿在此基础上继续开发 **
//
// 原理：模拟 6502 CPU 执行 NSF 的 play 函数，追踪 APU 寄存器写入
// ($4000-$4017)，将定时器/音量变化翻译为 MIDI 音符事件。
//
// 2026-06-26 对 Fire Emblem Gaiden 全部 35 首曲目转换并听审结果：
//
//   质量评估（35 首）：
//     完美/好:     5 首 (14%) — 05敌boss、07敌攻击、10五章、20四章、32最后一战
//     尚可但有问题: 6 首 (17%) — 节奏错误、装饰音丢失
//     一团糟:     17 首 (49%) — 完全听不出原曲
//     不需要处理:   8 首
//
//   失败原因：
//     1. NSF 引擎每帧都写 APU 寄存器，即使音符没变。
//        pitch dedup 能过滤一部分，但 vibrato/琶音产生的快速
//        pitch 变化被当作新音符，生成大量碎片 MIDI 事件。
//     2. 硬件 sweep 单元 ($4001/$4005) 自动弯曲音高，
//        模拟器只能看到初始寄存器写入，看不到实际输出频率。
//     3. 音量包络由硬件处理 — $4000 写入的是衰减参数而非即时音量，
//        所有音符都用相同 velocity 输出。
//     4. 琶音（快速交替不同音高来模拟和弦）与旋律音符无法区分。
//     5. 从 IOI 众数自动检测 BPM 的方法很脆弱，节奏不规整则完全失效。
//     6. 单一全局 BPM 无法处理曲中变速。
//
//   结论：APU 寄存器级别的分析从根本上站错了抽象层。
//   两条可行替代路线：
//     a) 音频渲染 + 音高检测（通用但有损）
//     b) RAM/ROM 数据分析 — 逆向音乐引擎的数据格式，直接解析（per-engine，完美）
//
//   此代码保留作为参考。
//
// 通道映射：
//   Pulse 1  → MIDI ch 1  (program 80: Square Wave)
//   Pulse 2  → MIDI ch 2  (program 80: Square Wave)
//   Triangle → MIDI ch 3  (program 89: Pad/Warm)
//   Noise    → MIDI ch 10 (percussion: GM drum map)
//   DMC      → 跳过
//
// 编译：
//   g++ -std=c++11 -O2 nsf2midi.cpp midi_writer.cpp \
//       ../nsf_cpu/cpu_6502.cpp ../nsf_cpu/nsf_bus.cpp \
//       -I../nsf_cpu -o nsf2midi
// ============================================================

#include "midi_writer.h"
#include "../nsf_cpu/cpu_6502.h"
#include "../nsf_cpu/nsf_bus.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <vector>
#include <algorithm>
#include <unordered_map>

#pragma pack(push, 1)
struct NsfHeader {
    uint8_t  magic[5];
    uint8_t  version;
    uint8_t  total_songs;
    uint8_t  starting_song;
    uint16_t load_addr;
    uint16_t init_addr;
    uint16_t play_addr;
    char     song_name[32];
    char     artist[32];
    char     copyright[32];
    uint16_t ntsc_speed;
    uint8_t  bankswitch[8];
    uint16_t pal_speed;
    uint8_t  pal_ntsc_bits;
    uint8_t  extra_chip;
    uint8_t  reserved[4];
};
#pragma pack(pop)

static const uint8_t NSF_MAGIC[5] = { 'N', 'E', 'S', 'M', 0x1A };

struct ConvertOptions {
    int max_frames;
    int silence;
    int frame_rate_hz;
    int tempo_bpm;
};

// Clean filename: replace problematic chars
static std::string clean_name(const char* s) {
    std::string r;
    for (const char* p = s; *p && *p != '\0'; p++) {
        char c = *p;
        if (c == ' ' || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?'
            || c == '"' || c == '<' || c == '>' || c == '|') c = '_';
        r += c;
    }
    return r.empty() ? "untitled" : r;
}

static int noise_to_midi(int period, int) {
    if (period <= 1) return 42;
    if (period <= 5) return 38;
    return 35;
}

static int vol_to_velocity(int vol) {
    if (vol <= 0) return 80;
    int v = (vol * 127) / 15;
    if (v < 1) v = 1; if (v > 127) v = 127;
    return v;
}

static bool convert_song(const std::vector<uint8_t>& rom_data,
                          const NsfHeader& header,
                          int song_num,
                          const char* outpath,
                          const ConvertOptions& opts,
                          bool auto_detect_bpm) {
    NsfBus bus;
    bus.load_nsf(rom_data.data(), rom_data.size(), header.load_addr);
    bus.set_bankswitch_init(header.bankswitch);

    ApuStateTracker tracker;
    Cpu6502 cpu;
    cpu.set_read_callback([&bus](uint16_t a) { return bus.read(a); });
    cpu.set_write_callback([&bus](uint16_t a, uint8_t d) { bus.write(a, d); });
    cpu.reset();

    // Init song
    cpu.set_SP(0xFD);
    cpu.push(0xFF); cpu.push(0xEF);
    cpu.set_A((uint8_t)song_num);
    cpu.set_X(0);
    cpu.set_PC(header.init_addr);
    {
        uint32_t c = 0;
        while (c < 500000) { if (cpu.get_PC() >= 0xFFF0) break; cpu.clock(); c++; }
    }

    // Play loop
    std::vector<MusicEvent> events;
    int silent_frames = 0, last_frame = 0;

    // Loop detection: capture a fingerprint of an early section (after a
    // brief intro) and look for it to repeat later.  NSF music typically
    // has an intro followed by a looping main section — when the early
    // signature repeats, we've reached the loop-back point.
    const int LOOP_WINDOW = 64;
    const int INTRO_SKIP  = 32;
    const int MIN_LOOP_GAP = 2000;       // only detect loops after ~33 seconds
    std::vector<uint64_t> frame_fp;
    uint64_t intro_sig = 0;
    bool intro_ready = false;
    bool loop_detected = false;

    for (int frame = 0; frame < opts.max_frames; frame++) {
        bus.begin_frame(frame);
        cpu.push(0xFF); cpu.push(0xEF);
        cpu.set_PC(header.play_addr);
        uint32_t c = 0;
        while (c < 50000) { if (cpu.get_PC() >= 0xFFF0) break; cpu.clock(); c++; }
        bus.end_frame();

        int wc = 0;
        for (auto& w : bus.trace()) {
            if (w.frame == frame) {
                wc++;
                for (auto& e : tracker.process_write(w, opts.frame_rate_hz))
                    events.push_back(e);
            }
        }
        silent_frames = (wc == 0) ? silent_frames + 1 : 0;
        for (auto& e : tracker.process_frame_boundary(frame, opts.frame_rate_hz))
            events.push_back(e);

        // Compute frame fingerprint
        uint64_t fp = 0;
        for (auto& w : bus.trace()) {
            if (w.frame == frame)
                fp = fp * 0x9e3779b97f4a7c15ULL + (uint64_t)(w.address * 256 + w.value);
        }
        frame_fp.push_back(fp);

        // After intro skip, capture the reference signature once
        if (!intro_ready && frame == INTRO_SKIP + LOOP_WINDOW - 1) {
            for (int k = 0; k < LOOP_WINDOW; k++)
                intro_sig = intro_sig * 0x517cc1b727220a95ULL + frame_fp[INTRO_SKIP + k];
            intro_ready = true;
        }

        // Check if the current window matches the intro (loop-back point)
        if (intro_ready && !loop_detected &&
            frame >= INTRO_SKIP + LOOP_WINDOW + MIN_LOOP_GAP &&
            wc > 0) {
            int win_start = frame - LOOP_WINDOW + 1;
            uint64_t cur_sig = 0;
            for (int k = 0; k < LOOP_WINDOW; k++)
                cur_sig = cur_sig * 0x517cc1b727220a95ULL + frame_fp[win_start + k];

            if (cur_sig == intro_sig) {
                // Verify exact fingerprint match
                bool exact = true;
                for (int k = 0; k < LOOP_WINDOW; k++) {
                    if (frame_fp[INTRO_SKIP + k] != frame_fp[win_start + k]) {
                        exact = false; break;
                    }
                }
                if (exact) {
                    loop_detected = true;
                    last_frame = win_start - 1;
                    printf("  (loop: intro %d-%d repeats at %d, stopping at frame %d)\n",
                           INTRO_SKIP, INTRO_SKIP + LOOP_WINDOW - 1,
                           win_start, last_frame);
                    break;
                }
            }
        }

        if (opts.silence >= 0 && silent_frames >= opts.silence) {
            last_frame = frame - opts.silence; break;
        }
        last_frame = frame;
    }

    // Compute durations
    {
        int li[5] = {-1,-1,-1,-1,-1};
        for (size_t i = 0; i < events.size(); i++) {
            auto& e = events[i];
            if (e.type == MusicEventType::NOTE_ON) {
                int ch = (int)e.channel;
                if (li[ch] >= 0) {
                    auto& p = events[li[ch]];
                    p.length_index = (int)(e.time_ms - p.time_ms + 0.5);
                }
                e.length_index = -1;
                li[ch] = (int)i;
            }
        }
        double lt = last_frame * (1000.0 / opts.frame_rate_hz);
        for (int ch = 0; ch < 5; ch++) {
            if (li[ch] >= 0) {
                auto& e = events[li[ch]];
                if (e.length_index < 0) {
                    double d = lt - e.time_ms;
                    e.length_index = (d > 0) ? (int)(d + 0.5) : 50;
                }
            }
        }
    }

    // Count notes per channel to detect orphan initialization notes
    int ch_note_count[5] = {0, 0, 0, 0, 0};
    for (auto& e : events) {
        if (e.type == MusicEventType::NOTE_ON)
            ch_note_count[(int)e.channel]++;
    }

    // ============================================================
    // Auto-detect BPM from inter-onset intervals (IOIs)
    // The BPM doesn't affect absolute timing (which is frame-based),
    // but it affects the musical grid (bar/beat lines in MIDI editors).
    // We find the most common note-change interval and map it to a
    // BPM that preserves integer ticks-per-frame for precise timing.
    // ============================================================
    int auto_bpm = opts.tempo_bpm;
    if (auto_detect_bpm) {
        // Collect IOIs (in frames) for all channels
        std::vector<int> iois;
        int last_frame[5] = {-1, -1, -1, -1, -1};
        for (auto& e : events) {
            if (e.type == MusicEventType::NOTE_ON) {
                int ch = (int)e.channel;
                if (ch >= 0 && ch < 5 && last_frame[ch] >= 0) {
                    int ioi = e.frame - last_frame[ch];
                    if (ioi >= 5 && ioi <= 200) iois.push_back(ioi);
                }
                last_frame[ch] = e.frame;
            }
        }

        if (!iois.empty()) {
            // Find mode of IOIs — the most common rhythmic unit
            std::sort(iois.begin(), iois.end());
            int best_ioi = iois[0], best_cnt = 1;
            int cur_ioi = iois[0], cur_cnt = 1;
            for (size_t i = 1; i < iois.size(); i++) {
                if (iois[i] == cur_ioi) { cur_cnt++; }
                else {
                    if (cur_cnt > best_cnt) { best_cnt = cur_cnt; best_ioi = cur_ioi; }
                    cur_ioi = iois[i]; cur_cnt = 1;
                }
            }
            if (cur_cnt > best_cnt) { best_cnt = cur_cnt; best_ioi = cur_ioi; }

            // The mode IOI could represent various musical units.
            // Try common ratios: 1/4, 1/3, 1/2, 2/3, 1, 3/2, 2, 3, 4 beats.
            // Pick the one that gives a musically-reasonable BPM closest to 150.
            double fr = (double)opts.frame_rate_hz;
            double ppq = 480.0;
            double bpm_step = fr * 60.0 / ppq;  // BPM increment per tick-per-frame

            struct Candidate { double bpm; int tpf; };
            std::vector<Candidate> cands;
            double ratios[] = {0.25, 1.0/3.0, 0.5, 2.0/3.0, 1.0, 1.5, 2.0, 3.0, 4.0};
            for (int ri = 0; ri < 9; ri++) {
                double beat_frames = best_ioi / ratios[ri];
                double raw = fr * 60.0 / beat_frames;
                int tpf = (int)(ppq * raw / (fr * 60.0) + 0.5);
                if (tpf < 1) tpf = 1;
                double bpm = tpf * bpm_step;
                if (bpm >= 60 && bpm <= 240)
                    cands.push_back({bpm, tpf});
            }
            // Pick the candidate closest to 150 BPM (reasonable default)
            if (!cands.empty()) {
                double best_bpm_d = cands[0].bpm;
                double best_dist = fabs(cands[0].bpm - 150.0);
                for (auto& c : cands) {
                    double d = fabs(c.bpm - 150.0);
                    if (d < best_dist) { best_dist = d; best_bpm_d = c.bpm; }
                }
                auto_bpm = (int)(best_bpm_d + 0.5);
            }
        }
    }

    // Convert to MIDI
    MidiWriter midi;
    midi.set_frame_rate(opts.frame_rate_hz);
    midi.set_tempo_bpm(auto_bpm);
    midi.add_program_change(0, 0, 80);
    midi.add_program_change(0, 1, 80);
    midi.add_program_change(0, 2, 89);
    midi.add_control_change(0, 0, 7, 100);
    midi.add_control_change(0, 1, 7, 100);
    midi.add_control_change(0, 2, 7, 100);

    int notes = 0, skipped = 0;
    for (auto& e : events) {
        if (e.type != MusicEventType::NOTE_ON) continue;
        if (e.channel == ChannelType::DMC) { skipped++; continue; }
        // Skip events from the repeated section (beyond loop point)
        if (e.frame > last_frame) { skipped++; continue; }
        int ch, note, vel;
        if (e.channel == ChannelType::NOISE) {
            ch = 9; note = noise_to_midi(e.noise_period, e.noise_mode);
            vel = vol_to_velocity(e.volume);
        } else {
            if (e.channel == ChannelType::PULSE_1) ch = 0;
            else if (e.channel == ChannelType::PULSE_2) ch = 1;
            else if (e.channel == ChannelType::TRIANGLE) ch = 2;
            else continue;
            note = e.midi_note;
            if (note < 0 || note > 127) continue;
            vel = (e.channel == ChannelType::TRIANGLE) ? 90 : vol_to_velocity(e.volume);
        }
        int tick_start = midi.frame_to_tick(e.frame);
        int dur_ms = e.length_index > 0 ? e.length_index : 50;
        int dur_tick = midi.ms_to_ticks(dur_ms);
        if (dur_tick < 1) dur_tick = midi.ticks_per_frame();

        // Skip orphan notes: single-note channels where the note lasts most of the song
        // (initialization artifacts from the music engine, not real musical parts)
        int nc = (int)e.channel;
        if (ch_note_count[nc] == 1 && dur_ms > 5000) {
            skipped++;
            continue;
        }

        midi.add_note_on (tick_start, ch, note, vel);
        midi.add_note_off(tick_start + dur_tick, ch, note, 0);
        notes++;
    }

    if (!midi.write(outpath)) {
        fprintf(stderr, "  FAILED to write: %s\n", outpath);
        return false;
    }
    const char* bpm_src = auto_detect_bpm ? "auto" : "manual";
    printf("  -> %s  (%d notes, %d DMC skipped, BPM=%d(%s), stopped at frame %d)\n",
           outpath, notes, skipped, auto_bpm, bpm_src, last_frame);
    return true;
}

int main(int argc, char** argv) {
    const char* filepath = nullptr;
    const char* outpath  = nullptr;
    bool batch = false;
    int song_num  = 0;
    int max_frames = 300;
    int silence    = 300;
    int tempo_bpm  = 150;
    bool bpm_explicit = false;
    bool f_explicit = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("nsf2midi — Convert NSF to Standard MIDI File\n\n");
            printf("Usage: %s [options] <file.nsf> [-o output.mid]\n\n", argv[0]);
            printf("Options:\n");
            printf("  -a           Batch mode: convert ALL songs\n");
            printf("  -n N         Song number (0-indexed, default: 0)\n");
            printf("  -f N         Max frames (default: 300, or 18000 when -s is set)\n");
            printf("  -s N         Auto-stop after N silent frames (default: 300)\n");
            printf("  -b N         Tempo BPM (default: 150)\n");
            printf("  -o FILE      Output .mid file (ignored in batch mode)\n");
            printf("  -h           This help\n");
            return 0;
        } else if (strcmp(argv[i], "-a") == 0) {
            batch = true;
        } else if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) {
            song_num = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-f") == 0 && i + 1 < argc) {
            max_frames = atoi(argv[++i]);
            f_explicit = true;
        } else if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) {
            silence = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-b") == 0 && i + 1 < argc) {
            tempo_bpm = atoi(argv[++i]);
            bpm_explicit = true;
        } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            outpath = argv[++i];
        } else if (argv[i][0] != '-') {
            filepath = argv[i];
        }
    }

    if (!filepath) { fprintf(stderr, "Usage: %s <file.nsf>\n", argv[0]); return 1; }

    // When auto-stop is active but max frames wasn't explicitly set,
    // raise the ceiling so auto-stop/loop-detect is the real limiter.
    // Default: 5 minutes (18000 frames at 60 fps).
    if (silence >= 0 && !f_explicit)
        max_frames = 18000;

    FILE* f = fopen(filepath, "rb");
    if (!f) { fprintf(stderr, "Cannot open: %s\n", filepath); return 1; }

    NsfHeader header;
    fread(&header, sizeof(NsfHeader), 1, f);
    if (memcmp(header.magic, NSF_MAGIC, 5) != 0) {
        fprintf(stderr, "Not a valid NSF file\n"); fclose(f); return 1;
    }
    fseek(f, 0, SEEK_END);
    size_t rom_size = ftell(f) - sizeof(NsfHeader);
    std::vector<uint8_t> rom_data(rom_size);
    fseek(f, sizeof(NsfHeader), SEEK_SET);
    fread(rom_data.data(), 1, rom_size, f);
    fclose(f);

    int frame_interval_us = header.ntsc_speed;
    if (frame_interval_us < 100 || frame_interval_us > 100000)
        frame_interval_us = 16666;
    ConvertOptions opts;
    opts.max_frames    = max_frames;
    opts.silence       = silence;
    opts.frame_rate_hz = (int)(1000000.0 / frame_interval_us + 0.5);
    opts.tempo_bpm     = tempo_bpm;

    std::string base = clean_name(header.song_name);

    int first = batch ? 0 : song_num;
    int last  = batch ? header.total_songs : song_num + 1;
    if (last > (int)header.total_songs) last = header.total_songs;
    if (first >= last) { fprintf(stderr, "No songs to convert\n"); return 1; }

    printf("nsf2midi: %s  [%d song(s)]  frames: max=%d silence=%d\n",
           filepath, last - first, max_frames, silence);

    int ok = 0;
    for (int s = first; s < last; s++) {
        char path[512];
        if (batch || !outpath) {
            snprintf(path, sizeof(path), "%s_%02d.mid", base.c_str(), s + 1);
        } else {
            snprintf(path, sizeof(path), "%s", outpath);
        }
        if (convert_song(rom_data, header, s, path, opts, !bpm_explicit)) ok++;
    }
    printf("Done. %d/%d converted.\n", ok, last - first);
    return ok ? 0 : 1;
}
