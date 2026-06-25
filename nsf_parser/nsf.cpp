#include "nsf.h"

#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cassert>

// ============================================================
// Internal Data Tables
// ============================================================

// APU register groups
static const ApuRegGroup APU_REG_GROUPS[] = {
    { "Pulse 1",    0x4000, 4, "方波 1 — 占空比/音量/扫频/频率" },
    { "Pulse 2",    0x4004, 4, "方波 2 — 占空比/音量/扫频/频率" },
    { "Triangle",   0x4008, 4, "三角波 — 无音量控制，有线性计数器" },
    { "Noise",      0x400C, 4, "噪声 — 伪随机序列 + 包络" },
    { "DMC",        0x4010, 4, "Δ 调制通道 — 1-bit DPCM 采样播放" },
    { "APU Status", 0x4015, 1, "通道使能 / 中断状态" },
    { "Frame Ctr",  0x4017, 1, "帧计数器模式 / IRQ 控制" },
};

static const int APU_REG_GROUP_COUNT =
    sizeof(APU_REG_GROUPS) / sizeof(APU_REG_GROUPS[0]);

// ============================================================
// APU Register Name Lookup
// ============================================================

const char* apu_reg_name(uint16_t addr) {
    switch (addr) {
        // Pulse 1
        case 0x4000: return "Pulse 1 — Duty / Volume / Envelope";
        case 0x4001: return "Pulse 1 — Sweep";
        case 0x4002: return "Pulse 1 — Timer Low";
        case 0x4003: return "Pulse 1 — Timer High / Length";
        // Pulse 2
        case 0x4004: return "Pulse 2 — Duty / Volume / Envelope";
        case 0x4005: return "Pulse 2 — Sweep";
        case 0x4006: return "Pulse 2 — Timer Low";
        case 0x4007: return "Pulse 2 — Timer High / Length";
        // Triangle
        case 0x4008: return "Triangle — Linear Counter";
        case 0x4009: return "Triangle — (unused)";
        case 0x400A: return "Triangle — Timer Low";
        case 0x400B: return "Triangle — Timer High / Length";
        // Noise
        case 0x400C: return "Noise — Volume / Envelope";
        case 0x400D: return "Noise — (unused)";
        case 0x400E: return "Noise — Period / Mode";
        case 0x400F: return "Noise — Length Counter";
        // DMC
        case 0x4010: return "DMC — Control (Rate / Loop / IRQ)";
        case 0x4011: return "DMC — Direct Load (DAC value)";
        case 0x4012: return "DMC — Sample Address";
        case 0x4013: return "DMC — Sample Length";
        // Status
        case 0x4015: return "APU Status — Channel Enable";
        case 0x4016: return "Controller Port 1 (not APU)";
        // Frame Counter
        case 0x4017: return "Frame Counter — Mode / IRQ Inhibit";
        default:     return "Unknown";
    }
}

// ============================================================
// Extra Chip Names
// ============================================================

std::string extra_chip_name(uint8_t chip_flags) {
    if (chip_flags == 0) return "None (Standard 2A03 APU)";

    std::string result;
    struct ChipEntry { uint8_t bit; const char* name; };
    static const ChipEntry chips[] = {
        { 0x01, "VRC6" },
        { 0x02, "VRC7" },
        { 0x04, "FDS" },
        { 0x08, "MMC5" },
        { 0x10, "Namco 163" },
        { 0x20, "Sunsoft 5B" },
    };
    for (auto& c : chips) {
        if (chip_flags & c.bit) {
            if (!result.empty()) result += ", ";
            result += c.name;
        }
    }
    return result;
}

// ============================================================
// ROM Offset Conversion
// ============================================================

int addr_to_offset(uint16_t addr, uint16_t load_addr) {
    if (addr < load_addr) return -1;
    return (int)(addr - load_addr);
}

// ============================================================
// NSF File Loader
// ============================================================

bool nsf_load(const char* filepath, NsfFile& nsf) {
    FILE* f = fopen(filepath, "rb");
    if (!f) {
        fprintf(stderr, "Error: Cannot open file '%s'\n", filepath);
        return false;
    }

    // Get file size
    fseek(f, 0, SEEK_END);
    nsf.file_size = ftell(f);
    fseek(f, 0, SEEK_SET);

    if (nsf.file_size < NSF_HEADER_SIZE) {
        fprintf(stderr, "Error: File too small for NSF header (%zu bytes)\n",
                nsf.file_size);
        fclose(f);
        return false;
    }

    // Read header
    size_t read_bytes = fread(&nsf.header, 1, NSF_HEADER_SIZE, f);
    if (read_bytes != NSF_HEADER_SIZE) {
        fprintf(stderr, "Error: Failed to read NSF header\n");
        fclose(f);
        return false;
    }

    // Validate magic
    if (memcmp(nsf.header.magic, NSF_MAGIC, 5) != 0) {
        fprintf(stderr, "Error: Not a valid NSF file (bad magic)\n");
        fprintf(stderr, "  Expected: NESM\\x1A\n");
        fprintf(stderr, "  Got:      %c%c%c%c 0x%02X\n",
                nsf.header.magic[0], nsf.header.magic[1],
                nsf.header.magic[2], nsf.header.magic[3],
                nsf.header.magic[4]);
        fclose(f);
        return false;
    }

    // Read ROM data
    size_t data_size = nsf.file_size - NSF_HEADER_SIZE;
    nsf.rom_data.resize(data_size);
    read_bytes = fread(nsf.rom_data.data(), 1, data_size, f);
    fclose(f);

    if (read_bytes != data_size) {
        fprintf(stderr, "Warning: Expected %zu bytes of ROM data, got %zu\n",
                data_size, read_bytes);
        nsf.rom_data.resize(read_bytes);
    }

    // Derived values
    nsf.rom_start = nsf.header.load_addr;
    nsf.rom_size  = (uint32_t)nsf.rom_data.size();
    nsf.rom_end   = nsf.rom_start + nsf.rom_size;

    return true;
}

// ============================================================
// 6502 APU Access Detector
// ============================================================

void nsf_detect_apu_access(NsfFile& nsf) {
    ApuUsageInfo& info = nsf.apu_info;
    info = {}; // zero-init

    // Per-address access counters (for $4000–$4017)
    int access_count[0x18] = {}; // index by (addr - 0x4000)

    const uint8_t* code = nsf.rom_data.data();
    int code_size = (int)nsf.rom_data.size();

    // Scan for APU register writes via 6502 absolute addressing modes
    for (int i = 0; i < code_size - 2; i++) {
        uint8_t opcode = code[i];

        // --- STA Absolute: 8D ll hh ---
        if (opcode == 0x8D && i + 2 < code_size) {
            uint16_t addr = code[i + 1] | ((uint16_t)code[i + 2] << 8);
            if (is_apu_addr(addr)) {
                access_count[addr - APU_BASE_ADDR]++;
            }
        }

        // --- STX Absolute: 8E ll hh ---
        if (opcode == 0x8E && i + 2 < code_size) {
            uint16_t addr = code[i + 1] | ((uint16_t)code[i + 2] << 8);
            if (is_apu_addr(addr)) {
                access_count[addr - APU_BASE_ADDR]++;
            }
        }

        // --- STY Absolute: 8C ll hh ---
        if (opcode == 0x8C && i + 2 < code_size) {
            uint16_t addr = code[i + 1] | ((uint16_t)code[i + 2] << 8);
            if (is_apu_addr(addr)) {
                access_count[addr - APU_BASE_ADDR]++;
            }
        }

        // --- STA Absolute,X: 9D ll hh ---
        if (opcode == 0x9D && i + 2 < code_size) {
            uint16_t addr = code[i + 1] | ((uint16_t)code[i + 2] << 8);
            if (is_apu_addr(addr) || (addr >= 0x3FF0 && addr < 0x4020)) {
                // X-indexed — could target APU range
                // We record it if the base is near APU
                if (addr >= 0x3FF0) {
                    // Could write to APU range with X offset
                    access_count[0]++; // Mark as potential APU access
                }
            }
        }

        // --- STA Absolute,Y: 99 ll hh ---
        if (opcode == 0x99 && i + 2 < code_size) {
            uint16_t addr = code[i + 1] | ((uint16_t)code[i + 2] << 8);
            if (is_apu_addr(addr) || (addr >= 0x3FF0 && addr < 0x4020)) {
                if (addr >= 0x3FF0) {
                    access_count[0]++; // Potential APU access via Y offset
                }
            }
        }
    }

    // Also check for indexed-indirect writes: STA (zp),Y  → opcode 0x91
    for (int i = 0; i < code_size - 1; i++) {
        uint8_t opcode = code[i];
        if (opcode == 0x91 && i + 1 < code_size) {
            // STA (zp),Y — indirect, we can't know the target statically
            // but we record a potential access
            // We skip this for now as it requires runtime analysis
        }
    }

    // Summarize per-channel usage
    int total = 0;
    for (int a = 0; a < 0x18; a++) {
        if (access_count[a] > 0) {
            uint16_t addr = APU_BASE_ADDR + a;
            total += access_count[a];
            info.detail_accesses.push_back({ addr, access_count[a], true });

            // Mark channel usage
            if (addr >= 0x4000 && addr <= 0x4003) info.pulse1_used = true;
            if (addr >= 0x4004 && addr <= 0x4007) info.pulse2_used = true;
            if (addr >= 0x4008 && addr <= 0x400B) info.triangle_used = true;
            if (addr >= 0x400C && addr <= 0x400F) info.noise_used = true;
            if (addr >= 0x4010 && addr <= 0x4013) info.dmc_used = true;
            if (addr == 0x4015) info.status_used = true;
            if (addr == 0x4017) info.frame_counter_used = true;
        }
    }
    info.total_apu_accesses = total;
}

// ============================================================
// Pretty Printer
// ============================================================

static std::string safe_str(const char* buf, int max_len) {
    std::string result;
    for (int i = 0; i < max_len && buf[i] != '\0'; i++) {
        result += buf[i];
    }
    return result.empty() ? "(empty)" : result;
}

void nsf_print_info(const NsfFile& nsf) {
    const NsfHeader& h = nsf.header;

    printf("╔════════════════════════════════════════════════════╗\n");
    printf("║            NSF File Information                    ║\n");
    printf("╚════════════════════════════════════════════════════╝\n\n");

    // ---- File basics ----
    printf("┌─ File ────────────────────────────────────────────┐\n");
    printf("│  File size:     %8zu bytes  (%zu KB total)        │\n",
           nsf.file_size, nsf.file_size / 1024);
    printf("│  Header size:   %8zu bytes                        │\n",
           NSF_HEADER_SIZE);
    printf("│  ROM data:      %8u bytes  (%u KB)                │\n",
           nsf.rom_size, nsf.rom_size / 1024);
    printf("│  NSF Version:   %8u                               │\n",
           h.version);
    printf("└───────────────────────────────────────────────────┘\n\n");

    // ---- Music info ----
    printf("┌─ Song Info ───────────────────────────────────────┐\n");
    printf("│  Song Name:    %s\n", safe_str(h.song_name, 32).c_str());
    printf("│  Artist:       %s\n", safe_str(h.artist, 32).c_str());
    printf("│  Copyright:    %s\n", safe_str(h.copyright, 32).c_str());
    printf("│  Total Songs:  %u\n", h.total_songs);
    printf("│  Start Song:   %u\n", h.starting_song);
    printf("└───────────────────────────────────────────────────┘\n\n");

    // ---- Address layout ----
    printf("┌─ Memory Layout ───────────────────────────────────┐\n");
    printf("│  Load Address: $%04X                              │\n", h.load_addr);
    printf("│  Init Address: $%04X                              │\n", h.init_addr);
    printf("│  Play Address: $%04X                              │\n", h.play_addr);
    printf("│  ROM Range:    $%04X — $%04X                       │\n",
           h.load_addr, h.load_addr + (uint32_t)nsf.rom_size - 1);
    printf("│                                                    │\n");
    printf("│  Memory map:                                       │\n");
    printf("│    $0000–$1FFF  CPU RAM (2KB, mirrored)            │\n");
    printf("│    $2000–$3FFF  PPU Registers (unused in NSF)      │\n");
    printf("│    $4000–$4017  APU Registers (audio output)       │\n");
    printf("│    $4018–$5FF7  Unused                             │\n");
    printf("│    $5FF8–$5FFF  Bank Switch Registers              │\n");
    printf("│    $6000–$7FFF  Optional WRAM                      │\n");
    printf("│    $%04X–$FFFF  NSF ROM Data                        │\n",
           h.load_addr);
    printf("└───────────────────────────────────────────────────┘\n\n");

    // ---- Playback timing ----
    printf("┌─ Playback Timing ─────────────────────────────────┐\n");
    if (h.ntsc_speed != 0) {
        printf("│  NTSC Speed:   %u μs/frame  (~%.2f Hz)          │\n",
               h.ntsc_speed, 1000000.0 / h.ntsc_speed);
    } else {
        printf("│  NTSC Speed:   (not specified)                    │\n");
    }
    if (h.pal_speed != 0) {
        printf("│  PAL Speed:    %u μs/frame  (~%.2f Hz)           │\n",
               h.pal_speed, 1000000.0 / h.pal_speed);
    } else {
        printf("│  PAL Speed:    (not specified)                    │\n");
    }
    printf("│  PAL/NTSC:     %s NTSC  %s PAL  %s Dendy\n",
           (h.pal_ntsc_bits & 0x01) ? "" : "(default)",
           (h.pal_ntsc_bits & 0x01) ? "✓" : "✗",
           (h.pal_ntsc_bits & 0x02) ? "✓" : "✗");
    printf("└───────────────────────────────────────────────────┘\n\n");

    // ---- Bankswitch ----
    printf("┌─ Bankswitch Registers (initial) ──────────────────┐\n");
    printf("│  $5FF8: $%02X    $5FFC: $%02X                       │\n",
           h.bankswitch[0], h.bankswitch[4]);
    printf("│  $5FF9: $%02X    $5FFD: $%02X                       │\n",
           h.bankswitch[1], h.bankswitch[5]);
    printf("│  $5FFA: $%02X    $5FFE: $%02X                       │\n",
           h.bankswitch[2], h.bankswitch[6]);
    printf("│  $5FFB: $%02X    $5FFF: $%02X                       │\n",
           h.bankswitch[3], h.bankswitch[7]);
    printf("│                                                    │\n");

    // Check if any bankswitching is actually used
    bool has_bankswitch = false;
    for (int i = 0; i < 8; i++) {
        if (h.bankswitch[i] != 0) { has_bankswitch = true; break; }
    }
    printf("│  Status: %s\n",
           has_bankswitch ? "Bankswitching ACTIVE" : "No bankswitching (flat ROM)");
    printf("└───────────────────────────────────────────────────┘\n\n");

    // ---- Extra sound chips ----
    printf("┌─ Extra Sound Chips ───────────────────────────────┐\n");
    printf("│  %-48s │\n", extra_chip_name(h.extra_chip).c_str());
    printf("└───────────────────────────────────────────────────┘\n\n");
}

void nsf_print_apu_summary(const NsfFile& nsf) {
    const ApuUsageInfo& info = nsf.apu_info;

    printf("╔════════════════════════════════════════════════════╗\n");
    printf("║       APU Register Access Analysis                 ║\n");
    printf("╚════════════════════════════════════════════════════╝\n\n");

    printf("┌─ Channel Usage ───────────────────────────────────┐\n");
    printf("│  Pulse 1    ($4000–$4003):  %s\n",
           info.pulse1_used ? "✓ USED" : "✗ not detected");
    printf("│  Pulse 2    ($4004–$4007):  %s\n",
           info.pulse2_used ? "✓ USED" : "✗ not detected");
    printf("│  Triangle   ($4008–$400B):  %s\n",
           info.triangle_used ? "✓ USED" : "✗ not detected");
    printf("│  Noise      ($400C–$400F):  %s\n",
           info.noise_used ? "✓ USED" : "✗ not detected");
    printf("│  DMC        ($4010–$4013):  %s\n",
           info.dmc_used ? "✓ USED" : "✗ not detected");
    printf("│  APU Status ($4015):        %s\n",
           info.status_used ? "✓ accessed" : "✗ not detected");
    printf("│  Frame Ctr  ($4017):        %s\n",
           info.frame_counter_used ? "✓ accessed" : "✗ not detected");
    printf("│                                                    │\n");
    printf("│  Total static APU accesses found: %d              │\n",
           info.total_apu_accesses);
    printf("└───────────────────────────────────────────────────┘\n\n");

    if (!info.detail_accesses.empty()) {
        printf("┌─ Per-Register Access Counts ──────────────────────┐\n");
        for (auto& acc : info.detail_accesses) {
            printf("│  $%04X  %-42s  %4d× │\n",
                   acc.address, apu_reg_name(acc.address), acc.access_count);
        }
        printf("└───────────────────────────────────────────────────┘\n\n");
    }

    // Print APU register group summary
    printf("┌─ APU Register Map Reference ──────────────────────┐\n");
    for (int g = 0; g < APU_REG_GROUP_COUNT; g++) {
        auto& grp = APU_REG_GROUPS[g];
        printf("│                                                    │\n");
        printf("│  [%s] %s\n", grp.name.c_str(), grp.description.c_str());
        for (int r = 0; r < grp.reg_count; r++) {
            uint16_t addr = grp.base_addr + r;
            printf("│    $%04X  %s\n", addr, apu_reg_name(addr));
        }
    }
    printf("└───────────────────────────────────────────────────┘\n");
}
