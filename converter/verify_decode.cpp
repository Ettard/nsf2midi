// ============================================================
// verify_decode — 运行 CPU 模拟器，追踪 APU 写入，
// 与 ram2midi 解码器输出对比，验证数据格式解析
//
// 编译:
//   g++ -std=c++11 -O2 verify_decode.cpp midi_writer.cpp
//       ../nsf_cpu/cpu_6502.cpp ../nsf_cpu/nsf_bus.cpp
//       -I../nsf_cpu -o verify_decode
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

static const uint8_t NSF_MAGIC[5] = {'N','E','S','M',0x1A};

// Engine output: actual APU timer writes per frame
struct EngineNote {
    int frame;
    int timer;          // 11-bit APU timer
    int length;         // length counter index (0-31)
    int duty_vol;       // $4000/$4004 value
    int sweep;          // $4001/$4005 value
    int channel;        // 0=Pulse1, 1=Pulse2
};

// Compare structure
struct CompareEntry {
    int frame;
    int engine_pitch;   // MIDI from CPU trace (-1 if none this frame)
    int decode_pitch;   // MIDI from ram2midi decoder (-1 if none)
    int decode_channel;
};

// Load frequency table same as ram2midi
static int freq_table[128];
static void load_freq_table(NsfBus& bus) {
    for (int i = 0; i < 128; i++) freq_table[i] = -1;
    for (int code = 0; code < 96; code++) {
        uint8_t byte0 = bus.read(0x86F8 + code * 2);
        uint8_t byte1 = bus.read(0x86F8 + code * 2 + 1);
        int timer = byte1 | ((byte0 & 7) << 8);
        if (timer < 8) continue;
        double freq = 1789773.0 / (16.0 * (timer + 1));
        int midi = (int)(12.0 * log(freq/440.0)/log(2.0) + 69.0 + 0.5);
        if (midi >= 0 && midi <= 127) freq_table[code] = midi;
    }
    // Fill gaps
    int last = -1;
    for (int i = 0; i < 96; i++) {
        if (freq_table[i] >= 0) last = freq_table[i];
        else if (last >= 0) freq_table[i] = last;
    }
}

static int timer_to_midi(int timer, int divisor) {
    if (timer < 8) return -1;
    double freq = 1789773.0 / (divisor * (timer + 1));
    return (int)(12.0 * log(freq/440.0)/log(2.0) + 69.0 + 0.5);
}

// Run CPU and collect APU writes
static std::vector<EngineNote> run_engine(
    NsfBus& bus, const NsfHeader& hdr, int song_num, int max_frames)
{
    Cpu6502 cpu;
    cpu.set_read_callback([&bus](uint16_t a) { return bus.read(a); });
    cpu.set_write_callback([&bus](uint16_t a, uint8_t d) { bus.write(a, d); });
    cpu.reset();

    // INIT
    cpu.set_SP(0xFD); cpu.push(0xFF); cpu.push(0xEF);
    cpu.set_A((uint8_t)song_num);
    cpu.set_X(0);
    cpu.set_PC(hdr.init_addr);
    {
        uint32_t c = 0;
        while (c < 500000) { if (cpu.get_PC() >= 0xFFF0) break; cpu.clock(); c++; }
    }

    std::vector<EngineNote> notes;
    int last_timer[2] = {-1, -1};

    for (int frame = 0; frame < max_frames; frame++) {
        bus.begin_frame(frame);

        // Track current timer for each pulse channel
        int cur_timer[2] = {-1, -1};
        int cur_vol[2] = {-1, -1};

        cpu.push(0xFF); cpu.push(0xEF);
        cpu.set_PC(hdr.play_addr);
        uint32_t c = 0;
        while (c < 50000) {
            if (cpu.get_PC() >= 0xFFF0) break;
            cpu.clock(); c++;
        }
        bus.end_frame();

        // Extract timer writes from this frame's APU trace
        for (auto& w : bus.trace()) {
            if (w.frame != frame) continue;

            int ch = -1;
            if (w.address >= 0x4000 && w.address <= 0x4003) ch = 0;
            else if (w.address >= 0x4004 && w.address <= 0x4007) ch = 1;
            else continue;

            if (ch >= 0) {
                int reg = w.address & 3;
                if (reg == 2) cur_timer[ch] = (cur_timer[ch] & 0x700) | w.value;
                else if (reg == 3) {
                    cur_timer[ch] = (cur_timer[ch] & 0xFF) | ((w.value & 7) << 8);
                    if (cur_timer[ch] != last_timer[ch]) {
                        EngineNote en;
                        en.frame = frame;
                        en.timer = cur_timer[ch];
                        en.length = (w.value >> 3) & 0x1F;
                        en.channel = ch;
                        en.duty_vol = cur_vol[ch];
                        en.sweep = -1;
                        // Find vol and sweep writes in same frame before this
                        for (auto& w2 : bus.trace()) {
                            if (w2.frame != frame) continue;
                            int ch2 = (w2.address >= 0x4000 && w2.address <= 0x4003) ? 0 :
                                       (w2.address >= 0x4004 && w2.address <= 0x4007) ? 1 : -1;
                            if (ch2 != ch) continue;
                            int reg2 = w2.address & 3;
                            if (reg2 == 0) { en.duty_vol = w2.value; cur_vol[ch] = w2.value; }
                            if (reg2 == 1) en.sweep = w2.value;
                        }
                        notes.push_back(en);
                        last_timer[ch] = cur_timer[ch];
                    }
                } else if (reg == 0) {
                    cur_vol[ch] = w.value;
                }
            }
        }
    }

    return notes;
}

int main(int argc, char** argv) {
    const char* filepath = nullptr;
    int song_num = 0;
    int max_frames = 200;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-n") == 0 && i + 1 < argc)
            song_num = atoi(argv[++i]);
        else if (strcmp(argv[i], "-f") == 0 && i + 1 < argc)
            max_frames = atoi(argv[++i]);
        else if (argv[i][0] != '-')
            filepath = argv[i];
    }

    if (!filepath) {
        fprintf(stderr, "Usage: %s [-n song] [-f frames] <file.nsf>\n", argv[0]);
        return 1;
    }

    // Load NSF
    FILE* f = fopen(filepath, "rb");
    NsfHeader hdr;
    fread(&hdr, sizeof(NsfHeader), 1, f);
    fseek(f, 0, SEEK_END);
    size_t rom_size = ftell(f) - sizeof(NsfHeader);
    std::vector<uint8_t> rom_data(rom_size);
    fseek(f, sizeof(NsfHeader), SEEK_SET);
    fread(rom_data.data(), 1, rom_size, f);
    fclose(f);

    NsfBus bus;
    bus.load_nsf(rom_data.data(), rom_size, hdr.load_addr);
    bus.set_bankswitch_init(hdr.bankswitch);

    load_freq_table(bus);

    // ============================================================
    // Part 1: Run engine, collect APU timer writes
    // ============================================================
    printf("=== Running CPU engine for song %d (%d frames) ===\n",
           song_num + 1, max_frames);
    auto engine_notes = run_engine(bus, hdr, song_num, max_frames);

    printf("\nEngine produced %zu timer-change events:\n", engine_notes.size());
    printf("Frame  Ch  Timer  MIDI  DutyVol  Sweep\n");
    for (size_t i = 0; i < std::min(engine_notes.size(), (size_t)40); i++) {
        auto& en = engine_notes[i];
        int midi = timer_to_midi(en.timer, 16);
        printf("  %4d  P%d  $%03X  %4d   $%02X     $%02X\n",
               en.frame, en.channel+1, en.timer, midi, en.duty_vol, en.sweep & 0xFF);
    }
    if (engine_notes.size() > 40)
        printf("  ... (%zu more)\n", engine_notes.size() - 40);

    // ============================================================
    // Part 2: Also print the raw music data interpretation
    // ============================================================
    printf("\n=== Raw data analysis from song data pointers ===\n");

    uint8_t song_index = bus.read(0xC075 + song_num);
    uint16_t ptr_addr = 0x92DF + song_index * 2;
    uint16_t song_hdr = bus.read(ptr_addr) | (bus.read(ptr_addr + 1) << 8);
    printf("Song %d: index=$%02X  song_hdr=$%04X\n", song_num+1, song_index, song_hdr);

    // Print data for each channel
    for (int ch = 0; ch < 4; ch++) {
        uint16_t ch_ptr = bus.read(song_hdr + ch*2) | (bus.read(song_hdr + ch*2 + 1) << 8);
        if (ch_ptr < 0x8000 || ch_ptr >= 0x10000) {
            printf("  ch[%d]: ptr=$%04X (invalid)\n", ch, ch_ptr);
            continue;
        }
        printf("\n  ch[%d] at $%04X (first 60 bytes):\n    ", ch, ch_ptr);
        for (int i = 0; i < 60; i++) {
            uint16_t addr = ch_ptr + i;
            if (addr >= 0x10000) break;
            printf("%02X ", bus.read(addr));
            if ((i+1) % 20 == 0) printf("\n    ");
        }

        // Quick decode: what note sequence does this produce?
        printf("  Decoded notes: ");
        int pos = 0, count = 0;
        bool started = false;
        while (pos < 60 && count < 10) {
            uint8_t b = bus.read(ch_ptr + pos);
            pos++;
            if (b < 0x80) {
                if (b != 0x7F) { // not rest
                    int midi = freq_table[b];
                    if (midi >= 0) {
                        printf("%d ", midi);
                        count++;
                        started = true;
                    }
                }
            }
        }
        if (!started) printf("(none yet - commands first)");
        printf("\n");
    }

    // Part 3: Compare engine output with data format
    printf("\n=== Comparison: Engine pitch sequence vs Data format ===\n");
    printf("Frame  EngCh  EngMIDI  Note\n");
    int shown = 0;
    for (auto& en : engine_notes) {
        if (shown >= 50) break;
        int midi = timer_to_midi(en.timer, 16);
        const char* notes[] = {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
        if (midi >= 0 && midi <= 127) {
            printf("  %4d   P%d     %3d     %s%d\n",
                   en.frame, en.channel+1, midi,
                   notes[midi%12], midi/12 - 1);
            shown++;
        }
    }

    return 0;
}
