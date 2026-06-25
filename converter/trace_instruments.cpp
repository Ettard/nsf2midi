// ============================================================
// trace_instruments — 追踪乐器参数的 ROM 来源
//
// 方法：运行一帧 play，记录每次 APU 写入时的 PC 和前面的 ROM 读取，
// 从而找到乐器数据 (duty, volume, envelope, sweep) 的 ROM 位置。
//
// 编译：
//   g++ -std=c++11 -O2 trace_instruments.cpp \
//       ../nsf_cpu/cpu_6502.cpp ../nsf_cpu/nsf_bus.cpp \
//       -I../nsf_cpu -o trace_instruments
// ============================================================

#include "../nsf_cpu/cpu_6502.h"
#include "../nsf_cpu/nsf_bus.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <vector>
#include <map>
#include <set>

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

struct ApuTrace {
    int frame; int cycle;
    uint16_t pc;         // 写指令的地址
    uint16_t apu_addr;   // APU 寄存器地址
    uint8_t  value;      // 写入的值
    uint8_t  prev_value; // 之前的值
};

struct RomRead {
    int frame; int cycle;
    uint16_t addr; uint8_t value;
};

// 带详细追踪的总线
struct TraceBus {
    NsfBus bus;
    std::vector<ApuTrace> apu_writes;
    std::vector<RomRead> rom_reads;
    int current_frame = 0;
    int cycle = 0;
    uint16_t last_pc = 0;

    void begin_frame(int f) { current_frame = f; cycle = 0; bus.begin_frame(f); }
    void end_frame() { bus.end_frame(); }

    uint8_t read(uint16_t addr) {
        uint8_t val = bus.read(addr);
        if (addr >= 0x8000) {
            rom_reads.push_back({current_frame, cycle, addr, val});
        }
        cycle++;
        return val;
    }

    void write(uint16_t addr, uint8_t data) {
        if (addr >= 0x4000 && addr <= 0x4017) {
            uint8_t prev = bus.read(addr); // save prev before write
            apu_writes.push_back({current_frame, cycle, last_pc, addr, data, prev});
        }
        bus.write(addr, data);
        cycle++;
    }

    void set_pc(uint16_t pc) { last_pc = pc; }
};

int main(int argc, char** argv) {
    const char* filepath = nullptr;
    int song_num = 4; // 敌boss
    int max_frames = 30;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) song_num = atoi(argv[++i]);
        else if (strcmp(argv[i], "-f") == 0 && i + 1 < argc) max_frames = atoi(argv[++i]);
        else if (argv[i][0] != '-') filepath = argv[i];
    }
    if (!filepath) filepath = "../examples/Fire_Emblem_Gaiden.nsf";

    FILE* f = fopen(filepath, "rb");
    NsfHeader header;
    fread(&header, sizeof(NsfHeader), 1, f);
    fseek(f, 0, SEEK_END);
    size_t rom_size = ftell(f) - sizeof(NsfHeader);
    std::vector<uint8_t> rom_data(rom_size);
    fseek(f, sizeof(NsfHeader), SEEK_SET);
    fread(rom_data.data(), 1, rom_size, f);
    fclose(f);

    TraceBus tbus;
    tbus.bus.load_nsf(rom_data.data(), rom_size, header.load_addr);
    tbus.bus.set_bankswitch_init(header.bankswitch);

    Cpu6502 cpu;
    cpu.set_read_callback([&tbus](uint16_t addr) { return tbus.read(addr); });
    cpu.set_write_callback([&tbus](uint16_t addr, uint8_t data) { tbus.write(addr, data); });
    cpu.reset();

    // 每次 clock 后记录 PC
    auto orig_clock = cpu.clock; // can't capture member function directly

    // INIT
    printf("=== Instrument Trace: song %d ===\n\n", song_num + 1);
    cpu.set_SP(0xFD); cpu.push(0xFF); cpu.push(0xEF);
    cpu.set_A((uint8_t)song_num); cpu.set_X(0);
    cpu.set_PC(header.init_addr);
    {
        uint32_t c = 0;
        while (c < 500000) { if (cpu.get_PC() >= 0xFFF0) break; tbus.set_pc(cpu.get_PC()); cpu.clock(); c++; }
    }

    // PLAY — 追踪 APU 写入和 ROM 读取
    int last_note_frame[5] = {-1,-1,-1,-1,-1};

    for (int frame = 0; frame < max_frames; frame++) {
        tbus.begin_frame(frame);
        tbus.set_pc(header.play_addr);
        cpu.push(0xFF); cpu.push(0xEF);
        cpu.set_PC(header.play_addr);
        uint32_t c = 0;
        while (c < 50000) {
            if (cpu.get_PC() >= 0xFFF0) break;
            tbus.set_pc(cpu.get_PC());
            cpu.clock(); c++;
        }
        tbus.end_frame();
    }

    // ========== 分析乐器参数 ==========
    printf("Total APU writes: %zu\n", tbus.apu_writes.size());

    printf("\n=== 前 40 次 APU 写入 ===\n");
    for (int i = 0; i < std::min(40, (int)tbus.apu_writes.size()); i++) {
        auto& w = tbus.apu_writes[i];
        printf("  f=%d c=%d PC=$%04X  $%04X ← $%02X\n",
               w.frame, w.cycle, w.pc, w.apu_addr, w.value);
    }

    // 找每个 Pulse 通道首次发声时的 $4000/$4001 写入
    printf("\n=== Pulse 1 ($4000-$4003) 乐器参数 ===\n");
    int note_idx = 0;
    for (size_t i = 0; i < tbus.apu_writes.size(); i++) {
        auto& w = tbus.apu_writes[i];
        if (w.apu_addr == 0x4003) {
            // Note start — 查找前面最近的 $4000 和 $4001 写入
            int vol = -1, duty = -1, sweep = -1;
            uint16_t vol_pc = 0, sweep_pc = 0;
            for (int j = (int)i - 1; j >= 0 && j >= (int)i - 10; j--) {
                if (tbus.apu_writes[j].apu_addr == 0x4000 && tbus.apu_writes[j].frame == w.frame) {
                    vol = tbus.apu_writes[j].value;
                    vol_pc = tbus.apu_writes[j].pc;
                }
                if (tbus.apu_writes[j].apu_addr == 0x4001 && tbus.apu_writes[j].frame == w.frame) {
                    sweep = tbus.apu_writes[j].value;
                    sweep_pc = tbus.apu_writes[j].pc;
                }
            }
            int timer = (w.value & 7) << 8;
            // find $4002 write
            for (int j = (int)i - 1; j >= 0 && j >= (int)i - 5; j--) {
                if (tbus.apu_writes[j].apu_addr == 0x4002 && tbus.apu_writes[j].frame == w.frame) {
                    timer |= tbus.apu_writes[j].value;
                    break;
                }
            }
            double freq = timer > 0 ? 1789773.0 / (16.0 * (timer + 1)) : 0;
            int midi = freq > 0 ? (int)(12.0 * log(freq/440.0)/log(2.0) + 69.0 + 0.5) : -1;

            if (vol >= 0) {
                duty = (vol >> 6) & 3;
                int const_vol = (vol >> 4) & 1;
                int env_period = vol & 0x0F;
                int vol_level = vol & 0x0F;
                printf("  Note %2d (f=%d): $4000=$%02X  duty=%d %s vol=%d env_period=%d  [PC=$%04X]",
                       note_idx, w.frame, vol,
                       duty, const_vol ? "const" : "env  ", vol_level, env_period,
                       vol_pc);
                if (sweep >= 0)
                    printf("  $4001=$%02X  [PC=$%04X]", sweep, sweep_pc);
                printf("\n");
                note_idx++;
            }

            // 在此帧找 ROM 读取 — 显示 PC 附近最近读取的 ROM 数据
            // (这能帮我们找到乐器表)
            if (vol_pc > 0 && note_idx <= 3) {
                printf("        最近ROM读取: ");
                int found = 0;
                for (size_t k = 0; k < tbus.rom_reads.size() && found < 5; k++) {
                    auto& rr = tbus.rom_reads[k];
                    if (rr.frame == w.frame) {
                        printf("[$%04X]=$%02X ", rr.addr, rr.value);
                        found++;
                    }
                }
                printf("\n");
            }
        }
    }

    // 同样的 Pulse 2
    printf("\n=== Pulse 2 ($4004-$4007) 乐器参数 ===\n");
    note_idx = 0;
    for (size_t i = 0; i < tbus.apu_writes.size(); i++) {
        auto& w = tbus.apu_writes[i];
        if (w.apu_addr == 0x4007) {
            int vol = -1, duty = -1, sweep = -1;
            uint16_t vol_pc = 0;
            for (int j = (int)i - 1; j >= 0 && j >= (int)i - 10; j--) {
                if (tbus.apu_writes[j].apu_addr == 0x4004 && tbus.apu_writes[j].frame == w.frame) {
                    vol = tbus.apu_writes[j].value;
                    vol_pc = tbus.apu_writes[j].pc;
                }
                if (tbus.apu_writes[j].apu_addr == 0x4005 && tbus.apu_writes[j].frame == w.frame) {
                    sweep = tbus.apu_writes[j].value;
                }
            }
            if (vol >= 0 && note_idx < 8) {
                duty = (vol >> 6) & 3;
                printf("  Note %2d (f=%d): $4004=$%02X  duty=%d %s vol=%d  [PC=$%04X]",
                       note_idx, w.frame, vol,
                       duty, (vol>>4)&1 ? "const" : "env  ", vol & 0x0F, vol_pc);
                if (sweep >= 0) printf("  sweep=$%02X", sweep);
                printf("\n");
                note_idx++;
            }
        }
    }

    // 分析乐器参数的 ROM 来源
    printf("\n=== 乐器参数 ROM 来源推断 ===\n");
    printf("通过比较 $4000/$4004 的 PC 地址，找到乐器参数加载代码:\n");
    std::map<uint16_t, int> vol_pcs;
    for (auto& w : tbus.apu_writes) {
        if (w.apu_addr == 0x4000 || w.apu_addr == 0x4004)
            vol_pcs[w.pc]++;
    }
    for (auto& p : vol_pcs) {
        printf("  PC=$%04X: %d 次 $4000/$4004 写入\n", p.first, p.second);
    }

    // Dump 该 PC 附近的 ROM 代码
    printf("\n=== 写入 $4000/$4004 的代码附近 ROM ===\n");
    for (auto& p : vol_pcs) {
        if (p.second >= 3) {
            uint16_t pc = p.first;
            printf("\n  PC=$%04X (%d writes):\n", pc, p.second);
            // Dump 指令字节
            for (int o = -4; o <= 12; o++) {
                uint16_t addr = pc + o;
                if (addr >= 0x8000) {
                    printf("    $%04X: $%02X\n", addr, tbus.bus.read(addr));
                }
            }
        }
    }

    // ========== 追踪 $0621 的初始化 ==========
    printf("\n=== $0621 区域 RAM 初始化 ===\n");
    printf("寻找 INIT/早期 PLAY 帧中写入 $0600-$06FF 的操作:\n");
    // 通过 ROM 读取追踪，找到数据来源
    // 关注在写入 $0600 附近读取的 ROM 地址

    // 检查 INIT 期间的所有 ROM 读取（不在 tbus 中）
    // 检查 frame 0 PLAY 中 ROM 读取与 RAM 写入的重叠

    // dump RAM at $0600-$06FF after init
    printf("\n$0600-$0680 after all frames:\n");
    for (int row = 0; row < 8; row++) {
        printf("  $%04X:", 0x0600 + row * 16);
        for (int col = 0; col < 16; col++) {
            printf(" %02X", tbus.bus.read(0x0600 + row * 16 + col));
        }
        printf("\n");
    }

    // 找 $0621 初始值的 ROM 来源
    // 在第一帧 PLAY 中，找读取 ROM 且值 = $3F 或 $XX 随后存入 $0621 的情况
    printf("\n$0621 当前值: $%02X\n", tbus.bus.read(0x0621));
    printf("$0622 当前值: $%02X\n", tbus.bus.read(0x0622));

    // 检查歌曲头里是否有乐器指针
    printf("\n=== 歌曲数据头解析 ($B6E6) ===\n");
    printf("Channel pointers:\n");
    for (int i = 0; i < 5; i++) {
        uint16_t ptr = tbus.bus.read(0xB6E6 + i*2) | (tbus.bus.read(0xB6E6 + i*2 + 1) << 8);
        printf("  ptr[%d] = $%04X\n", i, ptr);
    }

    // 查看 $B6E6 前面是否有乐器数据
    printf("\n$B6C0-$B6FF (song header area):\n");
    for (int row = 0; row < 4; row++) {
        printf("  $%04X:", 0xB6C0 + row * 16);
        for (int col = 0; col < 16; col++) {
            printf(" %02X", tbus.bus.read(0xB6C0 + row * 16 + col));
        }
        printf("\n");
    }

    // 查看 INIT 时用到的表 $C075 — 可能包含乐器索引
    printf("\n$C075 song index table (35 bytes):\n");
    printf("  ");
    for (int i = 0; i < 35; i++) {
        printf("%02X ", tbus.bus.read(0xC075 + i));
        if ((i + 1) % 16 == 0) printf("\n  ");
    }
    printf("\n");

    // 检查 $92DF 指针表附近的乐器表
    printf("\n$92C0-$92FF (song pointer table area):\n");
    for (int row = 0; row < 4; row++) {
        printf("  $%04X:", 0x92C0 + row * 16);
        for (int col = 0; col < 16; col++) {
            printf(" %02X", tbus.bus.read(0x92C0 + row * 16 + col));
        }
        printf("\n");
    }

    return 0;
}
