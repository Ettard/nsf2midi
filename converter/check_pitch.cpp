#include "../nsf_cpu/cpu_6502.h"
#include "../nsf_cpu/nsf_bus.h"
#include <cstdio>
#include <cmath>
#include <cstring>
#include <vector>

static const int HALT_PC = 0xFFF0;
static const int CYCLES_PER_FRAME = 29781;

#pragma pack(push, 1)
struct NsfHeader {
    uint8_t magic[5], version, total_songs, starting_song;
    uint16_t load_addr, init_addr, play_addr;
    char song_name[32], artist[32], copyright[32];
    uint16_t ntsc_speed;
    uint8_t bankswitch[8];
    uint16_t pal_speed;
    uint8_t pal_ntsc_bits, extra_chip, reserved[4];
};
#pragma pack(pop)

static bool load_nsf(const char* path, NsfHeader& hdr, std::vector<uint8_t>& rom) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    fread(&hdr, sizeof(hdr), 1, f);
    if (memcmp(hdr.magic, "NESM\x1A", 5)) { fclose(f); return false; }
    fseek(f, 0, SEEK_END);
    size_t sz = ftell(f) - sizeof(hdr);
    rom.resize(sz);
    fseek(f, sizeof(hdr), SEEK_SET);
    fread(rom.data(), 1, sz, f);
    fclose(f);
    return true;
}

int main(int argc, char** argv) {
    int song = 2; // default: song 3
    if (argc > 1) song = atoi(argv[1]);

    NsfHeader hdr;
    std::vector<uint8_t> rom_data;
    if (!load_nsf("examples/Fire_Emblem_Gaiden.nsf", hdr, rom_data)) return 1;

    NsfBus bus;
    bus.load_nsf(rom_data.data(), rom_data.size(), hdr.load_addr);
    bus.set_bankswitch_init(hdr.bankswitch);

    // Dump frequency table $86F8
    printf("=== Frequency Table $86F8 (first 32 of 96 entries) ===\n");
    printf("code  timer  freq_Hz  MIDI\n");
    for (int i = 0; i < 32; i++) {
        uint8_t b0 = bus.read(0x86F8 + i*2);
        uint8_t b1 = bus.read(0x86F8 + i*2 + 1);
        int timer = b1 | ((b0 & 7) << 8);
        double freq = 1789773.0 / (16.0 * (timer + 1));
        int midi = (int)(12.0 * log(freq / 440.0) / log(2.0) + 69.0 + 0.5);
        printf(" $%02X   $%03X   %.1f Hz   %d\n", i, timer, freq, midi);
    }

    // Run INIT + 20 frames of PLAY, capture timer values
    Cpu6502 cpu;
    cpu.set_read_callback([&bus](uint16_t a) { return bus.read(a); });
    cpu.set_write_callback([&bus](uint16_t a, uint8_t d) { bus.write(a, d); });

    cpu.reset();
    for (int a = 0; a < 0x2000; a++) bus.write(a, 0);
    bus.write(0x4015, 0x0F);
    bus.write(0x4017, 0xC0);
    bus.begin_frame(-1);
    cpu.set_SP(0xFF); cpu.push(0xFF); cpu.push(HALT_PC & 0xFF);
    cpu.set_A(song); cpu.set_X(0);
    cpu.set_PC(hdr.init_addr);
    uint32_t c = 0;
    while (c < 10000000) { if (cpu.get_PC() >= HALT_PC) break; cpu.clock(); c++; }
    bus.end_frame();

    // Check ZP data pointers and transpose after INIT
    printf("\n=== After INIT ===\n");
    for (int ch = 0; ch < 4; ch++) {
        uint8_t lo = bus.read(0xE0 + ch*2);
        uint8_t hi = bus.read(0xE1 + ch*2);
        uint8_t transp = bus.read(0x063B + ch*2);
        printf("ch%d: ptr=$%02X%02X  transp=$%02X\n", ch, hi, lo, transp);
    }

    // Run a few PLAY frames and capture timer writes
    printf("\n=== PLAY: APU timer writes (first 30 frames) ===\n");
    printf("frame ch  $4003/0B  $4002/0A  timer   freq_Hz  MIDI\n");
    
    int shown = 0;
    for (int frame = 0; frame < 30 && shown < 60; frame++) {
        bus.begin_frame(frame);
        cpu.set_SP(0xFF); cpu.push(0xFF); cpu.push(HALT_PC & 0xFF);
        cpu.set_PC(hdr.play_addr);
        for (c = 0; c < CYCLES_PER_FRAME; c++) {
            if (cpu.get_PC() >= HALT_PC) break;
            cpu.clock();
        }
        bus.end_frame();

        for (auto& w : bus.trace()) {
            if (w.frame != frame) continue;
            if (w.address == 0x4003 || w.address == 0x4007 || w.address == 0x400B) {
                // Find matching $4002/$4006/$400A write in same frame
                uint16_t lo_addr = w.address - 1;
                uint8_t lo_val = 0;
                for (auto& w2 : bus.trace()) {
                    if (w2.frame == frame && w2.address == lo_addr) {
                        lo_val = w2.value;
                    }
                }
                int timer = lo_val | ((w.value & 7) << 8);
                int ch = (w.address == 0x4003) ? 0 : (w.address == 0x4007) ? 1 : 2;
                int divisor = (ch == 2) ? 32 : 16;
                double freq = 1789773.0 / (divisor * (timer + 1));
                int midi = (int)(12.0 * log(freq / 440.0) / log(2.0) + 69.0 + 0.5);
                printf(" %3d   %d   $%02X      $%02X      $%03X   %.1f Hz  %d\n",
                       frame, ch, w.value, lo_val, timer, freq, midi);
                shown++;
            }
        }
    }

    // Dump engine ZP state
    printf("\n=== ZP after 30 frames ===\n");
    for (int ch = 0; ch < 4; ch++) {
        uint8_t lo = bus.read(0xE0 + ch*2);
        uint8_t hi = bus.read(0xE1 + ch*2);
        uint8_t transp = bus.read(0x063B + ch*2);
        uint8_t timer_lo = bus.read(0x0624 + ch*2);
        uint8_t timer_hi = bus.read(0x0625 + ch*2);
        printf("ch%d: ptr=$%02X%02X  transp=$%02X  timer_cache=$%02X%02X\n",
               ch, hi, lo, transp, timer_hi, timer_lo);
    }
    return 0;
}
