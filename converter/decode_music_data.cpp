// ============================================================
// decode_music_data — 尝试解码 Fire Emblem Gaiden 音乐数据
//
// 假设格式：
//   $00-$7F: 音高值（NES 内部编码，非 MIDI）
//   $80-$FF: 指令/时长/控制字节
//
// 编译：
//   g++ -std=c++11 -O2 decode_music_data.cpp \
//       ../nsf_cpu/cpu_6502.cpp ../nsf_cpu/nsf_bus.cpp \
//       -I../nsf_cpu -o decode_music_data
// ============================================================

#include "../nsf_cpu/nsf_bus.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <vector>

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

// 频率表 — NES 音高编码到 MIDI 音符号的映射
// NES 使用内部音高编码，需要查表转换为频率
// 先直接输出原始值做分析

static void decode_stream(const char* label, const std::vector<uint8_t>& data, int start, int max_len) {
    printf("\n=== %s (offset %d, %d bytes) ===\n", label, start, max_len);
    printf("Raw: ");
    for (int i = 0; i < max_len && start + i < (int)data.size(); i++) {
        printf("%02X ", data[start + i]);
    }
    printf("\n\n");

    printf("Decoded (note/cmd):\n");
    int i = 0;
    while (i < max_len && start + i < (int)data.size()) {
        uint8_t b = data[start + i];

        if (b >= 0x80) {
            // Command byte
            printf("  [CMD $%02X]", b);

            // 尝试解释常见指令
            if (b >= 0x80 && b <= 0x8F) {
                printf(" (dur=%d frames?)", b & 0x0F);
            } else if (b == 0xFC) {
                printf(" (END OF TRACK)");
            } else if (b == 0xFE) {
                printf(" (SECTION END?)");
            } else if (b == 0xEF) {
                printf(" (PHRASE END)");
            } else if (b == 0xBE || b == 0xBF) {
                printf(" (HEADER?)");
            } else if (b >= 0xC0 && b <= 0xDF) {
                i++;
                if (i < max_len && start + i < (int)data.size()) {
                    uint8_t arg = data[start + i];
                    printf(" arg=$%02X (%d)", arg, arg);
                } else {
                    i--;
                }
            } else if (b == 0xE2 || b == 0xE4 || b == 0xE6) {
                printf(" (articulation)");
            } else if (b >= 0x90 && b <= 0x9F) {
                printf(" (instrument?)");
            }
            printf("\n");
        } else {
            // Note byte — 需要映射到实际频率
            printf("  NOTE $%02X (%3d)", b, b);
            // 尝试几种 NES 音高编码
            // 方法1: 直接作为 MIDI-like note number
            printf("  → MIDI-like note %d", b);
            printf("\n");
        }
        i++;
    }
}

// 从 bus dump ROM 中的一段
static std::vector<uint8_t> dump_rom_range(NsfBus& bus, uint16_t start, int len) {
    std::vector<uint8_t> data(len);
    for (int i = 0; i < len; i++) {
        data[i] = bus.read(start + i);
    }
    return data;
}

int main(int argc, char** argv) {
    const char* filepath = nullptr;
    int song_num = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-n") == 0 && i + 1 < argc)
            song_num = atoi(argv[++i]);
        else if (argv[i][0] != '-')
            filepath = argv[i];
    }

    if (!filepath) {
        fprintf(stderr, "Usage: %s [-n song] <file.nsf>\n", argv[0]);
        return 1;
    }

    // 加载 NSF
    FILE* f = fopen(filepath, "rb");
    NsfHeader header;
    fread(&header, sizeof(NsfHeader), 1, f);
    fseek(f, 0, SEEK_END);
    size_t rom_size = ftell(f) - sizeof(NsfHeader);
    std::vector<uint8_t> rom_data(rom_size);
    fseek(f, sizeof(NsfHeader), SEEK_SET);
    fread(rom_data.data(), 1, rom_size, f);
    fclose(f);

    NsfBus bus;
    bus.load_nsf(rom_data.data(), rom_size, header.load_addr);
    bus.set_bankswitch_init(header.bankswitch);

    printf("=== Fire Emblem Gaiden Music Data Decoder ===\n");
    printf("Song: %s (#%d)\n\n", header.song_name, song_num + 1);

    // Dump song header table at $B6E6
    auto song_hdr = dump_rom_range(bus, 0xB6E6, 10);
    printf("Song header at $B6E6:\n");
    uint16_t ptrs[5];
    for (int i = 0; i < 5; i++) {
        ptrs[i] = song_hdr[i*2] | (song_hdr[i*2+1] << 8);
        printf("  ptr[%d] = $%04X\n", i, ptrs[i]);
    }

    // Dump and decode each channel's data
    const char* ch_names[] = {"Channel 1 (Pulse 1?)", "Channel 2 (Pulse 2?)",
                               "Channel 3 (Triangle?)", "Channel 4 (Noise?)",
                               "Unknown ptr[4]"};

    for (int ch = 0; ch < 5; ch++) {
        int start = ptrs[ch] - 0xB000; // offset within B000 block
        // We can only dump within the B000-BFFF range via bus
        int max_len = 0xC000 - ptrs[ch]; // max bytes until end of bank
        if (max_len > 200) max_len = 200; // limit

        if (ptrs[ch] >= 0xB000 && ptrs[ch] < 0xC000) {
            auto data = dump_rom_range(bus, ptrs[ch], max_len);
            decode_stream(ch_names[ch], data, 0, max_len);
        } else if (ptrs[ch] >= 0x8000) {
            auto data = dump_rom_range(bus, ptrs[ch], std::min(200, 0x10000 - ptrs[ch]));
            decode_stream(ch_names[ch], data, 0, std::min(200, 0x10000 - (int)ptrs[ch]));
        }
    }

    // 也 dump 一下 $9000-$90FF (可能是音高/频率转换表)
    printf("\n=== Frequency/Pitch Table at $9000 ===\n");
    auto freq_tbl = dump_rom_range(bus, 0x9000, 64);
    printf("$9000: ");
    for (int i = 0; i < 64; i++) printf("%02X ", freq_tbl[i]);
    printf("\n");

    // 这个表看起来像是递减序列: FF EE FF EE 76 54 32...
    // 尝试解释为 16-bit 定时器值
    printf("\nInterpreted as 16-bit APU timers (little-endian):\n");
    for (int i = 0; i < 16; i++) {
        uint16_t timer = freq_tbl[i*2] | (freq_tbl[i*2+1] << 8);
        double freq = 1789773.0 / (16.0 * (timer + 1));
        int midi = (int)(12.0 * log(freq / 440.0) / log(2.0) + 69.0 + 0.5);
        printf("  %2d: timer=%4d  freq=%7.1f Hz  MIDI=%3d\n", i, timer, freq, midi);
    }

    return 0;
}
