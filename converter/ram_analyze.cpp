// ============================================================
// ram_analyze — 逆向 NSF 音乐引擎的数据格式
//
// 策略：
//   1. INIT 期间追踪所有 RAM 写入 → 找到音乐数据从 ROM 的哪个位置拷贝
//   2. INIT 后 dump 全部 RAM ($0000-$07FF) → 找数据结构
//   3. PLAY 期间追踪 RAM 读取 → 确认哪些数据被用作音符
//
// 编译：
//   g++ -std=c++11 -O2 ram_analyze.cpp \
//       ../nsf_cpu/cpu_6502.cpp ../nsf_cpu/nsf_bus.cpp \
//       -I../nsf_cpu -o ram_analyze
// ============================================================

#include "../nsf_cpu/cpu_6502.h"
#include "../nsf_cpu/nsf_bus.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <vector>
#include <map>
#include <set>
#include <algorithm>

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

struct MemAccess {
    int      frame;      // -1 = init, >=0 = play frame
    int      cycle;
    uint16_t addr;       // 被访问的地址
    uint8_t  value;      // 写入的值 / 读取的值
    bool     is_write;   // true=写, false=读
};

// ============================================================
// 全功能追踪 Bus
// ============================================================
struct TracedBus {
    NsfBus bus;
    std::vector<MemAccess> ram_access;   // RAM 读写 ($0000-$1FFF)
    std::vector<MemAccess> rom_reads;    // ROM 读取 ($8000-$FFFF)
    std::vector<uint8_t> ram_snapshot;
    int current_frame = -1;
    int cycle = 0;
    bool in_init = true;

    void begin_frame(int f) { current_frame = f; cycle = 0; bus.begin_frame(f); }
    void end_frame() { bus.end_frame(); }

    uint8_t read(uint16_t addr) {
        uint8_t val = bus.read(addr);
        if (addr < 0x2000) {
            ram_access.push_back({current_frame, cycle, addr, val, false});
        } else if (addr >= 0x8000) {
            rom_reads.push_back({current_frame, cycle, addr, val, false});
        }
        cycle++;
        return val;
    }

    void write(uint16_t addr, uint8_t data) {
        bus.write(addr, data);
        if (addr < 0x2000) {
            ram_access.push_back({current_frame, cycle, addr, data, true});
        }
        cycle++;
    }

    void capture_ram() {
        ram_snapshot.resize(0x800);
        for (int i = 0; i < 0x800; i++) {
            ram_snapshot[i] = bus.read(i);
        }
    }
};

// ============================================================
// Dump RAM 中非零区域
// ============================================================
static void dump_nonzero_ram(const std::vector<uint8_t>& ram) {
    printf("\n========== RAM 非零区域 ($0000-$07FF) ==========\n");
    int total_nonzero = 0;
    for (int addr = 0; addr < 0x800; ) {
        if (ram[addr] == 0) { addr++; continue; }
        // 找到一个非零区域
        int start = addr;
        while (addr < 0x800 && ram[addr] != 0) addr++;
        int len = addr - start;
        if (len >= 4) { // 至少 4 字节连续非零才显示
            printf("\n--- $%04X-$%04X (%d bytes) ---\n", start, addr - 1, len);
            for (int row = 0; row < (len + 15) / 16; row++) {
                printf("  $%04X:", start + row * 16);
                for (int col = 0; col < 16 && row * 16 + col < len; col++) {
                    printf(" %02X", ram[start + row * 16 + col]);
                }
                // ASCII 预览
                printf("  |");
                for (int col = 0; col < 16 && row * 16 + col < len; col++) {
                    uint8_t c = ram[start + row * 16 + col];
                    printf("%c", (c >= 32 && c < 127) ? c : '.');
                }
                printf("|");
                printf("\n");
            }
            total_nonzero += len;
        } else {
            addr++;
        }
    }
    printf("\n总非零字节: %d / 2048 (%.1f%%)\n", total_nonzero,
           100.0 * total_nonzero / 2048.0);
}

// ============================================================
// 分析 INIT 期间的 RAM 写入
// ============================================================
static void analyze_init_writes(const std::vector<MemAccess>& ram_access) {
    printf("\n========== INIT 期间 RAM 写入分析 ==========\n");
    std::vector<MemAccess> writes;
    for (auto& a : ram_access) {
        if (a.frame == -1 && a.is_write) writes.push_back(a);
    }
    printf("共 %zu 次 RAM 写入\n", writes.size());

    // 按目标地址范围分组
    std::map<int, int> region_hits;
    for (auto& w : writes) {
        int region = (w.addr / 0x100); // 按 256 字节
        region_hits[region]++;
    }
    printf("\n写入区域分布 (按 256 字节):\n");
    for (auto& p : region_hits) {
        printf("  $%04X-$%04X: %d 次写入\n", p.first * 0x100, p.first * 0x100 + 0xFF, p.second);
    }

    // 显示写入的值（推断数据类型）
    printf("\n详细的 INIT RAM 写入 (前 100 条):\n");
    for (int i = 0; i < std::min(100, (int)writes.size()); i++) {
        auto& w = writes[i];
        printf("  [$%04X] ← $%02X", w.addr, w.value);
        if (w.value >= 0x20 && w.value < 0x7F) {
            printf(" ('%c')", w.value);
        }
        printf("\n");
    }
}

// ============================================================
// 分析 PLAY 期间的 RAM 读取 — 找音乐数据访问模式
// ============================================================
static void analyze_play_ram_reads(const std::vector<MemAccess>& ram_access, int max_frames) {
    printf("\n========== PLAY 期间 RAM 读取分析 ==========\n");

    // 统计每帧的 RAM 读取
    std::map<int, int> reads_per_frame;
    for (auto& a : ram_access) {
        if (a.frame >= 0 && !a.is_write) reads_per_frame[a.frame]++;
    }
    for (int f = 0; f < std::min(5, max_frames); f++) {
        printf("  Frame %d: %d 次 RAM 读取\n", f, reads_per_frame[f]);
    }

    // 找被频繁读取的地址（可能是音乐状态变量）
    std::map<uint16_t, int> addr_freq;
    for (auto& a : ram_access) {
        if (a.frame >= 0 && !a.is_write) addr_freq[a.addr]++;
    }
    printf("\n被读取最频繁的 RAM 地址:\n");
    std::vector<std::pair<int, uint16_t>> sorted;
    for (auto& p : addr_freq) sorted.push_back({p.second, p.first});
    std::sort(sorted.rbegin(), sorted.rend());
    for (int i = 0; i < std::min(30, (int)sorted.size()); i++) {
        printf("  $%04X: %d 次\n", sorted[i].second, sorted[i].first);
    }

    // 显示前几帧的 RAM 读取详情（只显示 $200+ 区域，零页通常是指针）
    printf("\n前 3 帧 RAM 读取详情 ($0200-$07FF, 非零页):\n");
    for (int frame = 0; frame < std::min(3, max_frames); frame++) {
        printf("\n[Frame %d]:\n", frame);
        int count = 0;
        for (auto& a : ram_access) {
            if (a.frame == frame && !a.is_write && a.addr >= 0x0200) {
                if (count < 40) {
                    printf("  $%04X → $%02X\n", a.addr, a.value);
                }
                count++;
            }
        }
        if (count > 40) printf("  ... (%d more)\n", count - 40);
    }
}

// ============================================================
// 分析 ROM 读取中的数据访问（排除代码区 $C000-$FFFF）
// ============================================================
static void analyze_rom_data_reads(const std::vector<MemAccess>& rom_reads) {
    printf("\n========== ROM 数据读取分析 (排除代码区 $C000+) ==========\n");

    // 只统计 $8000-$BFFF 的读取（可能是数据区）
    std::map<uint16_t, int> data_hits;
    for (auto& r : rom_reads) {
        if (r.addr >= 0x8000 && r.addr < 0xC000) {
            data_hits[(r.addr >> 4) << 4]++;
        }
    }

    printf("ROM 数据区访问 (按 16 字节):\n");
    std::vector<std::pair<int, uint16_t>> sorted;
    for (auto& p : data_hits) sorted.push_back({p.second, p.first});
    std::sort(sorted.rbegin(), sorted.rend());
    for (int i = 0; i < std::min(20, (int)sorted.size()); i++) {
        printf("  $%04X0: %d 次\n", sorted[i].second, sorted[i].first);
    }

    // 找只读了少量次的地址（真正的数据，不是代码）
    printf("\nROM 中读取次数 <= 5 的地址 (可能是数据，非代码):\n");
    std::map<uint16_t, std::set<int>> addr_values;
    for (auto& r : rom_reads) {
        if (r.addr >= 0x8000 && r.addr < 0xC000) {
            addr_values[r.addr].insert(r.value);
        }
    }
    int shown = 0;
    for (auto& p : addr_values) {
        if (p.second.size() <= 5 && shown < 100) {
            printf("  $%04X: {", p.first);
            for (int v : p.second) printf(" $%02X", v);
            printf(" }\n");
            shown++;
        }
    }
}

// ============================================================
// Dump 指定 ROM 区域（带 bank 控制）
// ============================================================
static void dump_rom_hex(NsfBus& bus, uint16_t start, int len, const char* title) {
    printf("\n--- %s ($%04X-$%04X) ---\n", title, start, start + len - 1);
    for (int row = 0; row < (len + 15) / 16; row++) {
        printf("  $%04X:", start + row * 16);
        for (int col = 0; col < 16 && row * 16 + col < len; col++) {
            uint16_t addr = start + row * 16 + col;
            printf(" %02X", bus.read(addr));
        }
        printf("  |");
        for (int col = 0; col < 16 && row * 16 + col < len; col++) {
            uint16_t addr = start + row * 16 + col;
            uint8_t c = bus.read(addr);
            printf("%c", (c >= 32 && c < 127) ? c : '.');
        }
        printf("|\n");
    }
}

int main(int argc, char** argv) {
    const char* filepath = nullptr;
    int song_num = 0;
    int trace_frames = 60;  // 追踪 60 帧（约 1 秒）

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-n") == 0 && i + 1 < argc)
            song_num = atoi(argv[++i]);
        else if (strcmp(argv[i], "-f") == 0 && i + 1 < argc)
            trace_frames = atoi(argv[++i]);
        else if (argv[i][0] != '-')
            filepath = argv[i];
    }

    if (!filepath) { fprintf(stderr, "Usage: %s [-n song] [-f frames] <file.nsf>\n", argv[0]); return 1; }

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

    printf("========================================================\n");
    printf("  RAM 分析: %s  曲目 %d/%d  追踪 %d 帧\n",
           header.song_name, song_num + 1, header.total_songs, trace_frames);
    printf("  INIT: $%04X  PLAY: $%04X  LOAD: $%04X\n",
           header.init_addr, header.play_addr, header.load_addr);
    printf("========================================================\n");

    TracedBus tbus;
    tbus.bus.load_nsf(rom_data.data(), rom_size, header.load_addr);
    tbus.bus.set_bankswitch_init(header.bankswitch);

    Cpu6502 cpu;
    cpu.set_read_callback([&tbus](uint16_t addr) { return tbus.read(addr); });
    cpu.set_write_callback([&tbus](uint16_t addr, uint8_t data) { tbus.write(addr, data); });
    cpu.reset();

    // ========== INIT ==========
    printf("\n--- INIT ---\n");
    cpu.set_SP(0xFD);
    cpu.push(0xFF); cpu.push(0xEF);
    cpu.set_A((uint8_t)song_num);
    cpu.set_X(0);
    cpu.set_PC(header.init_addr);
    {
        uint32_t c = 0;
        while (c < 500000) { if (cpu.get_PC() >= 0xFFF0) break; cpu.clock(); c++; }
        printf("INIT: %u cycles\n", c);
    }

    // 分析 INIT 写入
    analyze_init_writes(tbus.ram_access);

    // INIT 后 dump RAM
    tbus.capture_ram();
    dump_nonzero_ram(tbus.ram_snapshot);

    // ========== PLAY ==========
    printf("\n========== PLAY (%d 帧) ==========\n", trace_frames);
    for (int frame = 0; frame < trace_frames; frame++) {
        tbus.begin_frame(frame);
        cpu.push(0xFF); cpu.push(0xEF);
        cpu.set_PC(header.play_addr);
        uint32_t c = 0;
        while (c < 50000) { if (cpu.get_PC() >= 0xFFF0) break; cpu.clock(); c++; }
        tbus.end_frame();
    }

    analyze_play_ram_reads(tbus.ram_access, trace_frames);
    analyze_rom_data_reads(tbus.rom_reads);

    // Dump 可能的音乐数据区 (ROM bank 3 = $B000-$BFFF)
    printf("\n========== ROM 数据区 Dump ==========\n");
    printf("Bank 寄存器状态 (PLAY 后):\n");
    for (int i = 0; i < 8; i++)
        printf("  bank[%d] ($%04X) = %d\n", i, 0x8000 + i*0x1000, tbus.bus.read(0x5FF8 + i));

    // Dump 指针指向的具体数据
    printf("\n========== 指针目标 Dump ==========\n");
    printf("$00FC→$B6E6 (可能是歌曲头/乐器表):\n");
    dump_rom_hex(tbus.bus, 0xB6E0, 128, "B6E0-B75F");
    printf("$00E0→$B748:\n");
    dump_rom_hex(tbus.bus, 0xB740, 128, "B740-B7BF");
    printf("$00E2→$B6EF:\n");
    dump_rom_hex(tbus.bus, 0xB6E0, 128, "B6E0-B75F (same area)");

    // Dump 大段音乐数据
    dump_rom_hex(tbus.bus, 0xB000, 256, "B000-B0FF (pattern data?)");
    dump_rom_hex(tbus.bus, 0xB100, 256, "B100-B1FF");
    dump_rom_hex(tbus.bus, 0xB200, 512, "B200-B3FF (more data)");

    // Dump bank 1 的更多内容
    dump_rom_hex(tbus.bus, 0x9000, 256, "9000-90FF (freq table?)");

    // 找歌名附近的字符串
    printf("\n========== 搜索 ASCII 文本 ==========\n");
    for (uint16_t base = 0x8000; base < 0x10000; base += 0x100) {
        bool has_text = false;
        for (int i = 0; i < 0x100 - 8; i++) {
            uint16_t addr = base + i;
            uint8_t c = tbus.bus.read(addr);
            if (c >= 0x20 && c < 0x7F) {
                if (!has_text) {
                    // check if this is the start of a string
                    int len = 0;
                    while (i + len < 0x100) {
                        uint8_t ch = tbus.bus.read(base + i + len);
                        if (ch >= 0x20 && ch < 0x7F) len++;
                        else break;
                    }
                    if (len >= 6) {
                        if (!has_text) printf("  $%04X: \"", base + i);
                        for (int k = 0; k < len; k++)
                            printf("%c", tbus.bus.read(base + i + k));
                        printf("\"\n");
                        has_text = true;
                    }
                    i += len;
                }
            }
        }
    }

    return 0;
}
