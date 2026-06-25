#ifndef NSF_H
#define NSF_H

#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

// ============================================================
// NSF File Format Structures
// ============================================================

// Size of the NSF header: exactly 128 bytes
constexpr size_t NSF_HEADER_SIZE = 128;

// Magic signature: "NESM" followed by 0x1A
constexpr uint8_t NSF_MAGIC[5] = { 'N', 'E', 'S', 'M', 0x1A };

// APU register address range
constexpr uint16_t APU_BASE_ADDR = 0x4000;
constexpr uint16_t APU_END_ADDR  = 0x4017;

// Bankswitch register range
constexpr uint16_t BANK_BASE_ADDR = 0x5FF8;
constexpr uint16_t BANK_END_ADDR  = 0x5FFF;

// NSF Header structure (128 bytes)
#pragma pack(push, 1)
struct NsfHeader {
    uint8_t  magic[5];        // $00–$04: "NESM\x1A"
    uint8_t  version;         // $05: Version (usually 1)
    uint8_t  total_songs;     // $06: Total number of songs
    uint8_t  starting_song;   // $07: Starting song (1-indexed)
    uint16_t load_addr;       // $08–$09: Load address (little-endian)
    uint16_t init_addr;       // $0A–$0B: Init address
    uint16_t play_addr;       // $0C–$0D: Play address
    char     song_name[32];   // $0E–$2D: Song name (null-terminated)
    char     artist[32];      // $2E–$4D: Artist (null-terminated)
    char     copyright[32];   // $4E–$6D: Copyright (null-terminated)
    uint16_t ntsc_speed;      // $6E–$6F: NTSC play speed (us per frame, little-endian)
    uint8_t  bankswitch[8];   // $70–$77: Initial bank values for $5FF8–$5FFF
    uint16_t pal_speed;       // $78–$79: PAL play speed
    uint8_t  pal_ntsc_bits;   // $7A: PAL/NTSC capability flags
    uint8_t  extra_chip;      // $7B: Extra sound chip flags
    uint8_t  reserved[4];     // $7C–$7F: Reserved
};
#pragma pack(pop)

static_assert(sizeof(NsfHeader) == 128, "NsfHeader must be exactly 128 bytes");

// ============================================================
// APU Register Information Structures
// ============================================================

// APU register group (one channel's register block)
struct ApuRegGroup {
    std::string name;        // Channel name
    uint16_t base_addr;      // Base register address
    int reg_count;           // Number of registers
    std::string description; // Channel description
};

// Detected APU register access
struct ApuAccess {
    uint16_t address;        // Register address
    int access_count;        // Number of accesses detected
    bool is_write;           // Currently only writes are traced
};

// APU register usage summary
struct ApuUsageInfo {
    bool pulse1_used;        // $4000–$4003
    bool pulse2_used;        // $4004–$4007
    bool triangle_used;      // $4008–$400B
    bool noise_used;         // $400C–$400F
    bool dmc_used;           // $4010–$4013
    bool status_used;        // $4015
    bool frame_counter_used; // $4017
    int  total_apu_accesses;
    std::vector<ApuAccess> detail_accesses; // per-register detail
};

// ============================================================
// NSF File Data
// ============================================================

struct NsfFile {
    NsfHeader   header;
    std::vector<uint8_t> rom_data;  // Full ROM data area
    size_t      file_size;

    // Derived values
    uint16_t    rom_start;   // = header.load_addr
    uint32_t    rom_size;    // ROM data size in bytes
    uint32_t    rom_end;     // = rom_start + rom_size

    // Analysis results
    ApuUsageInfo apu_info;
};

// ============================================================
// Function Declarations
// ============================================================

// Load and parse an NSF file
bool nsf_load(const char* filepath, NsfFile& nsf);

// Scan 6502 code for APU register writes
void nsf_detect_apu_access(NsfFile& nsf);

// Print NSF file information
void nsf_print_info(const NsfFile& nsf);
void nsf_print_apu_summary(const NsfFile& nsf);

// Utility: convert 6502 address to ROM offset
int addr_to_offset(uint16_t addr, uint16_t load_addr);

// Utility: check if address is in APU range
inline bool is_apu_addr(uint16_t addr) {
    return addr >= APU_BASE_ADDR && addr <= APU_END_ADDR;
}

// Utility: get APU register name
const char* apu_reg_name(uint16_t addr);

// Utility: get extra chip name from bitmask
std::string extra_chip_name(uint8_t chip_flags);

#endif // NSF_H
