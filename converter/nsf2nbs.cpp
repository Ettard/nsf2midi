// ============================================================
// nsf2nbs — Convert NSF to Minecraft Note Block Studio (.nbs)
//
// Channel mapping:
//   Pulse 1  → Layer 0  (instrument 12: Bit/Square)
//   Pulse 2  → Layer 1  (instrument 12: Bit/Square)
//   Triangle → Layer 2  (instrument  6: Flute)
//   Noise    → Layer 3  (instruments 2/3/4 by period)
//   DMC      → skipped
//
// Build:
//   g++ -std=c++11 -O2 nsf2nbs.cpp nbs_writer.cpp \
//       ../nsf_cpu/cpu_6502.cpp ../nsf_cpu/nsf_bus.cpp \
//       -I../nsf_cpu -o nsf2nbs
// ============================================================

#include "nbs_writer.h"
#include "../nsf_cpu/cpu_6502.h"
#include "../nsf_cpu/nsf_bus.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <vector>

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

struct ConvertOpts { int max_frames; int silence; int tick_rate; int frame_rate_hz; };

static std::string clean_name(const char* s) {
    std::string r;
    for (const char* p = s; *p && *p != '\0'; p++) {
        char c = *p;
        if (c == ' ' || c == '/' || c == '\\' || c == ':' || c == '*'
            || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') c = '_';
        r += c;
    }
    return r.empty() ? "untitled" : r;
}

static int vol_to_nbs(int vol) {
    if (vol <= 0) return 75;
    int v = (vol * 100) / 15;
    if (v < 1) v = 1; if (v > 100) v = 100;
    return v;
}

static int noise_to_inst(int period) {
    if (period <= 1) return 4;  // Click/Sticks
    if (period <= 5) return 3;  // Snare
    return 2;                   // Bass Drum
}

static int noise_to_key(int period) {
    if (period <= 1) return 45;
    if (period <= 5) return 33;
    return 20;
}

static bool convert_song(const std::vector<uint8_t>& rom_data,
                          const NsfHeader& header, int song_num,
                          const char* outpath, const ConvertOpts& opts) {
    NsfBus bus;
    bus.load_nsf(rom_data.data(), rom_data.size(), header.load_addr);
    bus.set_bankswitch_init(header.bankswitch);

    ApuStateTracker tracker;
    Cpu6502 cpu;
    cpu.set_read_callback([&bus](uint16_t a) { return bus.read(a); });
    cpu.set_write_callback([&bus](uint16_t a, uint8_t d) { bus.write(a, d); });
    cpu.reset();

    cpu.set_SP(0xFD); cpu.push(0xFF); cpu.push(0xEF);
    cpu.set_A((uint8_t)song_num); cpu.set_X(0);
    cpu.set_PC(header.init_addr);
    { uint32_t c = 0; while (c < 500000) { if (cpu.get_PC() >= 0xFFF0) break; cpu.clock(); c++; } }

    std::vector<MusicEvent> events;
    int silent_frames = 0, last_frame = 0;
    for (int frame = 0; frame < opts.max_frames; frame++) {
        bus.begin_frame(frame);
        cpu.push(0xFF); cpu.push(0xEF); cpu.set_PC(header.play_addr);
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

    NbsWriter nbs;
    nbs.set_ticks_per_second(opts.tick_rate);
    nbs.set_title(header.song_name);
    nbs.set_author(header.artist);
    nbs.add_layer("Pulse 1",  100, 100);
    nbs.add_layer("Pulse 2",  100, 100);
    nbs.add_layer("Triangle", 100, 100);
    nbs.add_layer("Noise",    100, 100);

    int notes = 0, skipped = 0;
    for (auto& e : events) {
        if (e.type != MusicEventType::NOTE_ON) continue;
        if (e.channel == ChannelType::DMC) { skipped++; continue; }
        int lay, inst, key, vel;
        if (e.channel == ChannelType::NOISE) {
            lay = 3; inst = noise_to_inst(e.noise_period);
            key = noise_to_key(e.noise_period);
            vel = vol_to_nbs(e.volume);
        } else {
            if (e.channel == ChannelType::PULSE_1) lay = 0;
            else if (e.channel == ChannelType::PULSE_2) lay = 1;
            else if (e.channel == ChannelType::TRIANGLE) lay = 2;
            else continue;
            key = e.midi_note - 33;
            if (key < 0) key = 0; if (key > 87) key = 87;
            inst = (e.channel == ChannelType::TRIANGLE) ? 6 : 12;
            vel = vol_to_nbs(e.volume);
        }
        nbs.add_note(e.frame, lay, inst, key, vel);
        notes++;
    }

    if (!nbs.write(outpath)) {
        fprintf(stderr, "  FAILED to write: %s\n", outpath);
        return false;
    }
    printf("  → %s  (%d notes, %d DMC skipped, frame %d)\n",
           outpath, notes, skipped, last_frame);
    return true;
}

int main(int argc, char** argv) {
    const char* filepath = nullptr;
    const char* outpath  = nullptr;
    bool batch = false;
    int song_num  = 0;
    int max_frames = 300;
    int silence    = 300;
    int tick_rate  = 0;  // 0 = auto (use frame_rate)
    bool f_explicit = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("nsf2nbs — Convert NSF to Minecraft Note Block Studio (.nbs)\n\n");
            printf("Usage: %s [options] <file.nsf> [-o output.nbs]\n\n", argv[0]);
            printf("Options:\n");
            printf("  -a           Batch mode: convert ALL songs\n");
            printf("  -n N         Song number (0-indexed, default: 0)\n");
            printf("  -f N         Max frames (default: 300, or 99999 when -s is set)\n");
            printf("  -s N         Auto-stop after N silent frames (default: 300)\n");
            printf("  -t N         Ticks per second (default: auto = frame rate)\n");
            printf("  -o FILE      Output .nbs file (ignored in batch mode)\n");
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
        } else if (strcmp(argv[i], "-t") == 0 && i + 1 < argc) {
            tick_rate = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            outpath = argv[++i];
        } else if (argv[i][0] != '-') {
            filepath = argv[i];
        }
    }

    if (!filepath) { fprintf(stderr, "Usage: %s <file.nsf>\n", argv[0]); return 1; }

    // When auto-stop is active but max frames wasn't explicitly set,
    // raise the ceiling so auto-stop is the real limiter.
    if (silence >= 0 && !f_explicit)
        max_frames = 99999;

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
    ConvertOpts opts;
    opts.max_frames   = max_frames;
    opts.silence      = silence;
    opts.frame_rate_hz = (int)(1000000.0 / frame_interval_us + 0.5);
    opts.tick_rate    = tick_rate > 0 ? tick_rate : opts.frame_rate_hz;

    std::string base = clean_name(header.song_name);

    int first = batch ? 0 : song_num;
    int last  = batch ? header.total_songs : song_num + 1;
    if (last > (int)header.total_songs) last = header.total_songs;
    if (first >= last) { fprintf(stderr, "No songs to convert\n"); return 1; }

    printf("nsf2nbs: %s  [%d song(s)]  frames: max=%d silence=%d tick=%d\n",
           filepath, last - first, max_frames, silence, opts.tick_rate);

    int ok = 0;
    for (int s = first; s < last; s++) {
        char path[512];
        if (batch || !outpath) {
            snprintf(path, sizeof(path), "%s_%02d.nbs", base.c_str(), s + 1);
        } else {
            snprintf(path, sizeof(path), "%s", outpath);
        }
        if (convert_song(rom_data, header, s, path, opts)) ok++;
    }
    printf("Done. %d/%d converted.\n", ok, last - first);
    return ok ? 0 : 1;
}
