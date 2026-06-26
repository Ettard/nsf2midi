#include "../nsf_cpu/nsf_bus.h"
#include <cstdio>
#include <cstring>
#include <cmath>
#include <vector>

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

int main() {
    NsfHeader hdr;
    std::vector<uint8_t> rom;
    FILE* f = fopen("examples/Fire_Emblem_Gaiden.nsf", "rb");
    fread(&hdr, sizeof(hdr), 1, f);
    fseek(f, 0, SEEK_END);
    size_t sz = ftell(f) - sizeof(hdr);
    rom.resize(sz);
    fseek(f, sizeof(hdr), SEEK_SET);
    fread(rom.data(), 1, sz, f);
    fclose(f);

    NsfBus bus;
    bus.load_nsf(rom.data(), rom.size(), hdr.load_addr);
    bus.set_bankswitch_init(hdr.bankswitch);

    // Dump all 96 entries of frequency table $86F8
    printf("=== Full Frequency Table $86F8 (96 entries) ===\n");
    printf("code timer_hi timer_lo  timer  freq_Hz   MIDI  note\n");
    
    double min_freq = 1e9, max_freq = 0;
    int min_midi = 127, max_midi = 0;
    
    for (int i = 0; i < 96; i++) {
        uint8_t b0 = bus.read(0x86F8 + i*2);
        uint8_t b1 = bus.read(0x86F8 + i*2 + 1);
        int timer = b1 | ((b0 & 7) << 8);
        double freq = 1789773.0 / (16.0 * (timer + 1));
        int midi = (int)(12.0 * log(freq / 440.0) / log(2.0) + 69.0 + 0.5);
        const char* names[] = {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
        
        if (freq > 0 && freq < min_freq) min_freq = freq;
        if (freq > max_freq) max_freq = freq;
        if (midi < min_midi) min_midi = midi;
        if (midi > max_midi) max_midi = midi;
        
        printf(" $%02X   $%02X       $%02X       $%03X   %.1f Hz   %3d   %s%d\n",
               i, b0, b1, timer, freq, midi, names[midi%12], midi/12 - 1);
    }
    
    printf("\nRange: MIDI %d-%d (%.1f Hz - %.1f Hz)\n", min_midi, max_midi, min_freq, max_freq);
    
    // Also check: Noise channel period → drum note range
    printf("\n=== Noise Period → MIDI mapping ===\n");
    for (int p = 0; p < 16; p++) {
        int midi = 78 - p * 2;
        const char* names[] = {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
        printf("  period %2d → MIDI %d (%s%d)\n", p, midi, names[midi%12], midi/12-1);
    }
    
    return 0;
}
