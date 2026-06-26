// ============================================================
// diagnose_song1.cpp — 诊断 Song 1 P1/P2 静音问题
//
// 按照 VirtuaNES 方式运行 INIT + PLAY，dump RAM 状态
// 对比 song1 和 song5
//
// Compile:
//   g++ -std=c++11 -O0 -g converter/diagnose_song1.cpp
//       nsf_cpu/cpu_6502.cpp nsf_cpu/nsf_bus.cpp
//       -I nsf_cpu -I converter -o converter/diagnose_song1
// ============================================================

#include "../nsf_cpu/cpu_6502.h"
#include "../nsf_cpu/nsf_bus.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <vector>

static const int HALT_PC = 0xFFF0;
static const int CYCLES_PER_FRAME = 29781;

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

static const uint8_t NSF_MAGIC[5] = {'N','E','S','M',0x1A};

static bool load_nsf(const char* path, NsfHeader& hdr,
                     std::vector<uint8_t>& rom_data)
{
    FILE* f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "ERROR: Cannot open '%s'\n", path); return false; }
    if (fread(&hdr, sizeof(NsfHeader), 1, f) != 1) { fclose(f); return false; }
    if (memcmp(hdr.magic, NSF_MAGIC, 5) != 0) { fclose(f); return false; }
    fseek(f, 0, SEEK_END);
    size_t total_size = ftell(f);
    size_t rom_size = total_size - sizeof(NsfHeader);
    rom_data.resize(rom_size);
    fseek(f, (long)sizeof(NsfHeader), SEEK_SET);
    fread(rom_data.data(), 1, rom_size, f);
    fclose(f);
    return true;
}

// Dump a hex range from bus
static void dump_ram_range(NsfBus& bus, uint16_t start, uint16_t end, const char* label) {
    printf("\n=== %s ($%04X-$%04X) ===\n", label, start, end);
    for (uint16_t a = start; a <= end; a += 16) {
        printf("  $%04X:", a);
        for (int i = 0; i < 16 && (a + i) <= end; i++) {
            printf(" %02X", bus.read(a + i));
        }
        printf("\n");
    }
}

// Dump APU registers (from bus trace, not bus read since APU is write-only)
static void dump_apu_from_trace(NsfBus& bus, int frame) {
    printf("\n=== APU writes in frame %d ===\n", frame);
    int shown = 0;
    for (auto& w : bus.trace()) {
        if (w.frame == frame && w.address >= 0x4000 && w.address <= 0x4017) {
            printf("  $%04X ← $%02X\n", w.address, w.value);
            shown++;
            if (shown > 200) { printf("  ... (truncated)\n"); break; }
        }
    }
}

int main(int argc, char** argv) {
    const char* nsf_path = nullptr;
    int song = 0;
    int diag_frames = 8;  // trace first 8 frames

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-n") == 0 && i + 1 < argc)
            song = atoi(argv[++i]);
        else if (strcmp(argv[i], "-f") == 0 && i + 1 < argc)
            diag_frames = atoi(argv[++i]);
        else if (argv[i][0] != '-')
            nsf_path = argv[i];
    }

    if (!nsf_path) {
        fprintf(stderr, "Usage: %s [-n song] [-f diag_frames] <file.nsf>\n", argv[0]);
        return 1;
    }

    // Load NSF
    NsfHeader hdr;
    std::vector<uint8_t> rom_data;
    if (!load_nsf(nsf_path, hdr, rom_data)) return 1;

    printf("=== NSF Info ===\n");
    printf("Songs: %d  Init: $%04X  Play: $%04X  Load: $%04X\n",
           hdr.total_songs, hdr.init_addr, hdr.play_addr, hdr.load_addr);
    printf("Bankswitch: %02X %02X %02X %02X %02X %02X %02X %02X\n",
           hdr.bankswitch[0], hdr.bankswitch[1], hdr.bankswitch[2], hdr.bankswitch[3],
           hdr.bankswitch[4], hdr.bankswitch[5], hdr.bankswitch[6], hdr.bankswitch[7]);
    printf("NTSC speed: $%04X\n", hdr.ntsc_speed);

    // Setup bus
    NsfBus bus;
    bus.load_nsf(rom_data.data(), rom_data.size(), hdr.load_addr);
    bus.set_bankswitch_init(hdr.bankswitch);

    // Setup CPU
    Cpu6502 cpu;
    cpu.set_read_callback([&bus](uint16_t a) { return bus.read(a); });
    cpu.set_write_callback([&bus](uint16_t a, uint8_t d) { bus.write(a, d); });

    // ============================================================
    // INIT (VirtuaNES-style)
    // ============================================================
    printf("\n=== INIT: song %d ===\n", song + 1);

    cpu.reset();
    for (int a = 0; a < 0x2000; a++) bus.write(a, 0x00);
    bus.write(0x4015, 0x0F);
    bus.write(0x4017, 0xC0);

    bus.begin_frame(-1);
    cpu.set_SP(0xFF);
    cpu.push(0xFF); cpu.push(HALT_PC & 0xFF);
    cpu.set_A((uint8_t)song);
    cpu.set_X(0);
    cpu.set_PC(hdr.init_addr);

    uint32_t init_cycles = 0;
    while (init_cycles < 10000000) {
        if (cpu.get_PC() >= HALT_PC) break;
        cpu.clock();
        init_cycles++;
    }
    bus.end_frame();
    printf("INIT done: PC=$%04X SP=$%02X cycles=%u\n", cpu.get_PC(), cpu.get_SP(), init_cycles);

    // Dump POST-INIT state
    dump_ram_range(bus, 0x0600, 0x06FF, "Engine RAM $0600-$06FF (POST INIT)");

    printf("\n=== Zero-page data pointers (POST INIT) ===\n");
    for (int ch = 0; ch < 4; ch++) {
        uint8_t lo = bus.read(0x00E0 + ch * 2);
        uint8_t hi = bus.read(0x00E1 + ch * 2);
        printf("  ch%d ptr: $%02X%02X\n", ch, hi, lo);
    }
    // Other key ZP locations
    printf("\n=== Other key ZP ($00C0-$00FF) ===\n");
    for (uint16_t a = 0x00C0; a <= 0x00FF; a += 16) {
        printf("  $%04X:", a);
        for (int i = 0; i < 16 && (a + i) <= 0x00FF; i++) {
            printf(" %02X", bus.read(a + i));
        }
        printf("\n");
    }

    // Check the song header pointers
    printf("\n=== Song header verification ===\n");
    // Engine reads song header from $92DF area
    // First, find the song pointer from the table at $92DF
    // The NSF load address affects where data is.
    // For FE Gaiden, load=$8000, so ROM offset = CPU addr - $8000
    uint16_t song_tbl = 0x92DF;
    // Read the song pointer from the table
    uint8_t ptr_lo = bus.read(song_tbl + song * 2);
    uint8_t ptr_hi = bus.read(song_tbl + song * 2 + 1);
    uint16_t song_ptr = ptr_lo | (ptr_hi << 8);
    printf("  Song table @ $%04X: entry[%d] = $%04X\n", song_tbl, song, song_ptr);

    if (song_ptr >= 0x8000) {
        printf("  Song header @ $%04X:\n", song_ptr);
        for (int i = 0; i < 5; i++) {
            uint8_t lo = bus.read(song_ptr + i * 2);
            uint8_t hi = bus.read(song_ptr + i * 2 + 1);
            printf("    ptr[%d] = $%02X%02X", i, hi, lo);
            if (lo == 0 && hi == 0) {
                printf(" (NULL)\n");
            } else {
                uint16_t p = lo | (hi << 8);
                // Show first few bytes at the pointer
                printf(" → $%04X: ", p);
                for (int j = 0; j < 16 && (p + j) < 0x10000; j++) {
                    printf("%02X ", bus.read(p + j));
                }
                printf("\n");
            }
        }
    }

    // ============================================================
    // PLAY frames — detailed trace
    // ============================================================
    printf("\n=== PLAY trace (%d frames) ===\n", diag_frames);

    // APU write summary per frame
    struct FrameApу {
        int p1_writes, p2_writes, tri_writes, noi_writes;
        uint8_t p1_vol, p2_vol, tri_lin, noi_vol;
        uint16_t p1_timer, p2_timer, tri_timer;
        uint8_t noi_period;
    };
    std::vector<FrameApу> frame_apu;

    for (int frame = 0; frame < diag_frames; frame++) {
        bus.begin_frame(frame);
        cpu.set_SP(0xFF);
        cpu.push(0xFF); cpu.push(HALT_PC & 0xFF);
        cpu.set_PC(hdr.play_addr);

        int play_cycles = 0;
        for (int c = 0; c < CYCLES_PER_FRAME; c++) {
            if (cpu.get_PC() >= HALT_PC) break;
            cpu.clock();
            play_cycles++;
        }
        bus.end_frame();

        FrameApу fa;
        memset(&fa, 0, sizeof(fa));
        fa.p1_vol = fa.p2_vol = fa.tri_lin = fa.noi_vol = 0xFF;

        for (auto& w : bus.trace()) {
            if (w.frame != frame) continue;
            switch (w.address) {
            case 0x4000: fa.p1_writes++; fa.p1_vol = w.value; break;
            case 0x4002: fa.p1_timer = (fa.p1_timer & 0x700) | w.value; break;
            case 0x4003: fa.p1_writes++; fa.p1_timer = (w.value & 7) << 8 | (fa.p1_timer & 0xFF); break;
            case 0x4004: fa.p2_writes++; fa.p2_vol = w.value; break;
            case 0x4006: fa.p2_timer = (fa.p2_timer & 0x700) | w.value; break;
            case 0x4007: fa.p2_writes++; fa.p2_timer = (w.value & 7) << 8 | (fa.p2_timer & 0xFF); break;
            case 0x4008: fa.tri_writes++; fa.tri_lin = w.value; break;
            case 0x400A: fa.tri_timer = (fa.tri_timer & 0x700) | w.value; break;
            case 0x400B: fa.tri_writes++; fa.tri_timer = (w.value & 7) << 8 | (fa.tri_timer & 0xFF); break;
            case 0x400C: fa.noi_writes++; fa.noi_vol = w.value; break;
            case 0x400E: fa.noi_period = w.value; break;
            case 0x400F: fa.noi_writes++; break;
            }
        }
        frame_apu.push_back(fa);
    }

    // Print per-frame APU summary
    printf("\nFrame | P1($4000/03) | P2($4004/07) | TRI($4008/0B) | NOI($400C/0F) | cycles\n");
    printf("------+---------------+---------------+---------------+---------------+--------\n");
    for (int f = 0; f < (int)frame_apu.size(); f++) {
        auto& fa = frame_apu[f];
        printf(" %3d  | ", f);
        if (fa.p1_writes > 0)
            printf("vol=$%02X tmr=$%03X", fa.p1_vol, fa.p1_timer);
        else
            printf("(none)          ");
        printf(" | ");
        if (fa.p2_writes > 0)
            printf("vol=$%02X tmr=$%03X", fa.p2_vol, fa.p2_timer);
        else
            printf("(none)          ");
        printf(" | ");
        if (fa.tri_writes > 0)
            printf("lin=$%02X tmr=$%03X", fa.tri_lin, fa.tri_timer);
        else
            printf("(none)          ");
        printf(" | ");
        if (fa.noi_writes > 0)
            printf("vol=$%02X per=$%02X", fa.noi_vol, fa.noi_period);
        else
            printf("(none)          ");
        printf("\n");
    }

    // Dump ALL APU writes in first 4 frames (detailed)
    for (int f = 0; f < 4; f++) {
        dump_apu_from_trace(bus, f);
    }

    // Also check: what does the ROM at the play address look like?
    printf("\n=== Play routine @ $%04X (first 64 bytes) ===\n", hdr.play_addr);
    for (int i = 0; i < 64; i += 16) {
        printf("  $%04X:", hdr.play_addr + i);
        for (int j = 0; j < 16; j++) {
            printf(" %02X", bus.read(hdr.play_addr + i + j));
        }
        printf("\n");
    }

    // Check engine state variables after a few frames
    dump_ram_range(bus, 0x0600, 0x06FF, "Engine RAM $0600-$06FF (AFTER PLAY)");

    printf("\n=== Zero-page after PLAY ===\n");
    for (int ch = 0; ch < 4; ch++) {
        uint8_t lo = bus.read(0x00E0 + ch * 2);
        uint8_t hi = bus.read(0x00E1 + ch * 2);
        printf("  ch%d data ptr: $%02X%02X\n", ch, hi, lo);
    }

    // Total APU write stats
    int total_apu = 0;
    for (auto& w : bus.trace()) {
        if (w.address >= 0x4000 && w.address <= 0x4017)
            total_apu++;
    }
    printf("\nTotal APU writes captured: %d\n", total_apu);

    return 0;
}
