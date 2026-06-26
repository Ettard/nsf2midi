// ============================================================
// nsf2midi_virtuanes — NSF→MIDI via VirtuaNES-style APU gating
//
// Route 5: Per-frame CPU simulation + APU hardware tracking
// + 5 gating conditions → MIDI note events.
//
// Records per-frame timing data for BPM analysis.
// BPM is written into the MIDI file once measured.
//
// Reference: VirtuaNES APU_INTERNAL::GetFreq() + Freq2KeyTbl
//
// Compile:
//   g++ -std=c++11 -O2 converter/nsf2midi_virtuanes.cpp
//       converter/apu_hw.cpp converter/midi_writer.cpp
//       nsf_cpu/cpu_6502.cpp nsf_cpu/nsf_bus.cpp
//       -I nsf_cpu -I converter -o nsf2midi_virtuanes
// ============================================================

#include "midi_writer.h"
#include "apu_hw.h"
#include "../nsf_cpu/cpu_6502.h"
#include "../nsf_cpu/nsf_bus.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <vector>
#include <algorithm>
#include <map>

// ============================================================
// Constants
// ============================================================
static const double CPU_CLOCK = 1789773.0;
static const int    MAX_FRAMES = 3600;  // 60 seconds @ 60fps
static const int    MAX_CYCLES_PER_FRAME = 50000;
static const int    HALT_PC = 0xFFF0;    // Return address for play routine
static const double FRAME_RATE = 60.0988; // NTSC NES frame rate

// ============================================================
// NSF Header (packed)
// ============================================================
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

// ============================================================
// Per-frame channel snapshot (for timing analysis)
// ============================================================
struct FrameSnapshot {
    int    frame;
    int    ch;
    double freq;      // 0 = silent (gated)
    int    midi;      // -1 = silent
    int    volume;    // 0–15 (0 = silent)
    int    timer;     // raw timer value
};

// ============================================================
// Load NSF into bus
// ============================================================
static bool load_nsf(const char* path, NsfHeader& hdr,
                     std::vector<uint8_t>& rom_data)
{
    FILE* f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "ERROR: Cannot open '%s'\n", path);
        return false;
    }

    if (fread(&hdr, sizeof(NsfHeader), 1, f) != 1) {
        fprintf(stderr, "ERROR: Failed to read NSF header\n");
        fclose(f);
        return false;
    }

    if (memcmp(hdr.magic, NSF_MAGIC, 5) != 0) {
        fprintf(stderr, "ERROR: Not a valid NSF file\n");
        fclose(f);
        return false;
    }

    fseek(f, 0, SEEK_END);
    size_t total_size = ftell(f);
    size_t rom_size = total_size - sizeof(NsfHeader);

    if (rom_size <= 0) {
        fprintf(stderr, "ERROR: No ROM data in NSF\n");
        fclose(f);
        return false;
    }

    rom_data.resize(rom_size);
    fseek(f, (long)sizeof(NsfHeader), SEEK_SET);
    fread(rom_data.data(), 1, rom_size, f);
    fclose(f);

    printf("NSF: %d songs, init=$%04X play=$%04X load=$%04X\n",
           hdr.total_songs, hdr.init_addr, hdr.play_addr, hdr.load_addr);
    printf("NTSC speed: $%04X (%d us)\n", hdr.ntsc_speed, hdr.ntsc_speed);
    printf("Bankswitch: %02X %02X %02X %02X %02X %02X %02X %02X\n",
           hdr.bankswitch[0], hdr.bankswitch[1],
           hdr.bankswitch[2], hdr.bankswitch[3],
           hdr.bankswitch[4], hdr.bankswitch[5],
           hdr.bankswitch[6], hdr.bankswitch[7]);
    return true;
}

// ============================================================
// VirtuaNES-style NSF player
//
// VirtuaNES uses a bootstrap in WRAM:
//   $4700: JMP $4700       (sentinel — infinite loop)
//   $4710: JSR InitAddr    (call INIT)
//          JMP $4700       (return to sentinel)
//   $4720: JSR PlayAddr    (call PLAY)
//          JMP $4700
//
// We replicate this with stack-return-to-sentinel (0xFFF0).
// Key VirtuaNES behaviors:
//   - SP reset to $FF every PLAY frame
//   - $4017 = $C0 disables frame IRQ (5-step mode)
//   - RAM $0000-$1FFF cleared before INIT
//   - One full frame of CPU cycles per PLAY call
// ============================================================

// CPU cycles per frame: NTSC NES = 29780.5 cycles/frame
static const int CYCLES_PER_FRAME = 29781;

// ============================================================
// INIT: VirtuaNES-style
// ============================================================
static void nsf_init(Cpu6502& cpu, NsfBus& bus,
                     const NsfHeader& hdr, int song_num)
{
    cpu.set_read_callback([&bus](uint16_t a) { return bus.read(a); });
    cpu.set_write_callback([&bus](uint16_t a, uint8_t d) { bus.write(a, d); });
    cpu.reset();

    // VirtuaNES: clear RAM $0000-$1FFF before INIT
    for (int a = 0; a < 0x2000; a++) bus.write(a, 0x00);

    // VirtuaNES: APU setup before INIT
    bus.write(0x4015, 0x0F);  // Enable Pulse1, Pulse2, Triangle, Noise
    bus.write(0x4017, 0xC0);  // Disable frame IRQ (5-step mode)

    // Set up return address on stack: RTS returns to HALT_PC
    cpu.set_SP(0xFF); // VirtuaNES: SP starts at $FF
    cpu.push(0xFF);           // high byte of HALT_PC
    cpu.push(HALT_PC & 0xFF); // low byte  = 0xF0
    cpu.set_A((uint8_t)song_num);
    cpu.set_X(0);             // NTSC mode
    cpu.set_PC(hdr.init_addr);

    printf("INIT: song=%d PC=$%04X SP=$%02X\n",
           song_num + 1, hdr.init_addr, cpu.get_SP());

    // Run until we reach the sentinel
    uint32_t cycles = 0;
    while (cycles < 10000000) {
        if (cpu.get_PC() >= HALT_PC) break;
        cpu.clock();
        cycles++;
    }
    printf("INIT done: PC=$%04X cycles=%u\n", cpu.get_PC(), cycles);
}

// ============================================================
// PLAY one frame: VirtuaNES-style (SP reset, full frame cycles)
// ============================================================
static void nsf_play_frame(Cpu6502& cpu, NsfBus& bus,
                           const NsfHeader& hdr)
{
    // VirtuaNES: reset SP to $FF every frame
    cpu.set_SP(0xFF);
    cpu.push(0xFF);
    cpu.push(HALT_PC & 0xFF);
    cpu.set_PC(hdr.play_addr);

    // VirtuaNES: run for exactly one frame of CPU cycles (29781)
    // Stop when engine RTS returns (VirtuaNES spins at $4700 sentinel, but
    // our sentinel 0xFFF0 is in ROM area, so we can't safely spin there.
    // APU timing is handled by clock_frame() after this.)
    for (int c = 0; c < CYCLES_PER_FRAME; c++) {
        if (cpu.get_PC() >= HALT_PC) break;
        cpu.clock();
    }
}

// ============================================================
// MIDI channel mapping for NES channels
// ============================================================
// Pulse1 → MIDI ch1, Pulse2 → MIDI ch2, Triangle → MIDI ch3, Noise → MIDI ch10 (drums)
static int midi_channel(int nes_ch) {
    switch (nes_ch) {
    case 0: return 1;   // Pulse 1
    case 1: return 2;   // Pulse 2
    case 2: return 3;   // Triangle
    case 3: return 4;   // Noise → regular channel (not ch10 Percussion — too loud)
    default: return 0;
    }
}

// ============================================================
// Noise period → MIDI note mapping (regular channel, not GM Percussion)
// ============================================================
// NES noise has 16 periods (0-15), mapping to pitched notes.
// Low period = high freq (bright hiss) → high MIDI note
// High period = low freq (deep rumble) → low MIDI note
static int noise_to_drum_note(int period, int /*mode*/) {
    if (period < 0 || period > 15) period = 0;
    // Map to MIDI 48-78 (C3-F#5) range — usable on any regular channel
    return 78 - period * 2;  // period 0→78, period 15→48
}

// ============================================================
// Main
// ============================================================
int main(int argc, char** argv) {
    const char* filepath = nullptr;
    int song_num = 0;
    int max_frames = MAX_FRAMES;
    int target_bpm = 150;    // default BPM (can be overridden with -b)
    int noise_instrument = 117; // GM instrument for noise channel (default: Melodic Tom)
    int uniform_instrument = 0; // if set, override ALL channels to this instrument (0=off)
    bool do_quantize = false;   // auto-BPM + grid quantization (opt-in, can distort)
    const char* timing_out = nullptr;  // timing log output path
    const char* midi_out = nullptr;    // MIDI output path (optional)

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-n") == 0 && i + 1 < argc)
            song_num = atoi(argv[++i]);
        else if (strcmp(argv[i], "-f") == 0 && i + 1 < argc)
            max_frames = atoi(argv[++i]);
        else if (strcmp(argv[i], "-b") == 0 && i + 1 < argc)
            target_bpm = atoi(argv[++i]);
        else if (strcmp(argv[i], "-i") == 0 && i + 1 < argc)
            noise_instrument = atoi(argv[++i]);
        else if (strcmp(argv[i], "-I") == 0 && i + 1 < argc)
            uniform_instrument = atoi(argv[++i]);
        else if (strcmp(argv[i], "-t") == 0 && i + 1 < argc)
            timing_out = argv[++i];
        else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc)
            midi_out = argv[++i];
        else if (strcmp(argv[i], "-Q") == 0)
            do_quantize = true;
        else if (argv[i][0] != '-')
            filepath = argv[i];
    }

    if (!filepath) {
        fprintf(stderr,
            "Usage: %s [-n song] [-f frames] [-b bpm] [-i noise_inst] [-o out.mid] [-t timing.csv] <file.nsf>\n"
            "  -n song  : song number (0-indexed, default 0)\n"
            "  -f frames: max frames to simulate (default %d)\n"
            "  -b bpm   : target BPM for MIDI (default 150)\n"
            "  -I inst  : override ALL channels to same GM instrument (for testing)\n"
            "  -o midi  : output MIDI path (default: <nsf>_song<N>_inst<I>.mid)\n"
            "  -t csv   : write per-frame timing log for BPM analysis\n",
            argv[0], MAX_FRAMES);
        return 1;
    }

    // Load NSF
    NsfHeader hdr;
    std::vector<uint8_t> rom_data;
    if (!load_nsf(filepath, hdr, rom_data)) return 1;

    if (song_num < 0) song_num = 0;
    if (song_num >= (int)hdr.total_songs) {
        song_num = hdr.total_songs - 1;
        fprintf(stderr, "Warning: song index out of range, using %d\n",
                song_num + 1);
    }

    // Setup bus
    NsfBus bus;
    bus.load_nsf(rom_data.data(), rom_data.size(), hdr.load_addr);
    bus.set_bankswitch_init(hdr.bankswitch);

    // Setup CPU
    Cpu6502 cpu;

    // INIT — use frame=-1 so INIT writes don't get replayed as frame 0
    bus.begin_frame(-1);
    nsf_init(cpu, bus, hdr, song_num);
    bus.end_frame();

    // ============================================================
    // Per-frame playback + APU tracking
    // ============================================================
    ApuHardware apu;

    // Feed INIT writes (frame=-1) to APU hardware for initial state
    // This includes $4015=$0F and $4017=$C0 written by nsf_init
    for (auto& w : bus.trace()) {
        if (w.frame == -1) {
            apu.write(w.address, w.value);
        }
    }
    MidiWriter midi;

    // Configure MIDI timing
    // ticks_per_frame = PPQ * BPM / (frame_rate * 60)
    // At PPQ=480, BPM=150, frame_rate=60.0988: 480*150/(60*3600) ≈ 20
    midi.set_tempo_bpm(target_bpm);
    // MidiWriter doesn't have set_frame_rate exposed... let me check.
    // Actually MidiWriter has set_frame_rate(int hz).
    // ticks_per_frame = PPQ / (frame_rate * 60 / BPM)
    midi.set_frame_rate((int)FRAME_RATE);

    // Set instruments for non-Percussion channels
    // Pulse1: Square Wave → GM 80 (Lead 1)
    // Pulse2: Square Wave → GM 80 (Lead 1)
    // Triangle: Bass → GM 38 (Synth Bass 1)
    // Instruments: P1/P2/TRI unified (GM 80 Square Lead), NOI separate
    int p1_inst = uniform_instrument ? uniform_instrument : 80;  // Square Lead
    int p2_inst = uniform_instrument ? uniform_instrument : 80;  // Square Lead
    int tri_inst = uniform_instrument ? uniform_instrument : 80; // Square Lead (was Bass 38, too muddy)
    int noi_inst = uniform_instrument ? uniform_instrument : noise_instrument; // Melodic Tom
    midi.add_program_change(0, 1, p1_inst);
    midi.add_program_change(0, 2, p2_inst);
    midi.add_program_change(0, 3, tri_inst);
    midi.add_program_change(0, 4, noi_inst);

    // Per-channel tracking for note transitions
    // "Intended note": the last MIDI note produced when the channel was ungated.
    // Short silences (from length counter expiration between re-triggers)
    // are bridged: we DON'T emit NOTE_OFF until a sustained silence.
    int last_midi[4] = {-1, -1, -1, -1};   // last UNGATED MIDI note
    int last_midi_any[4] = {-1, -1, -1, -1}; // last MIDI note (including gated)
    int note_on_frame[4] = {-1, -1, -1, -1};
    int silence_frames[4] = {0, 0, 0, 0};
    bool note_active[4] = {false, false, false, false};
    static const int SILENCE_THRESHOLD = 8; // ~133ms at 60fps — bridge short gaps

    // Collect raw note events for post-processing (quantization)
    struct RawNoteEvent {
        int frame;
        int ch;       // 0-3 NES channel
        int midi_note;
        int velocity;
        bool note_on;  // true=on, false=off
    };
    std::vector<RawNoteEvent> raw_events;

    // Per-frame timing log
    std::vector<FrameSnapshot> timing_log;

    // Header
    const char* ch_names[] = {"P1", "P2", "TRI", "NOI"};
    printf("\n=== Processing song %d (%d frames max, BPM=%d) ===\n",
           song_num + 1, max_frames, target_bpm);
    printf("Frame   ");
    for (int c = 0; c < 4; c++) printf(" %3s       ", ch_names[c]);
    printf("Events\n");
    printf("--------");
    for (int c = 0; c < 4; c++) printf(" ---------");
    printf(" ------\n");

    int print_interval = 30; // print every 30 frames

    // Diagnostics: count total APU writes
    int total_apu_writes = 0;
    // Per-register counters for debugging silent songs
    int reg_writes[0x18] = {0};
    int first_write_frame[0x18];
    for (int i = 0; i < 0x18; i++) first_write_frame[i] = -1;

    for (int frame = 0; frame < max_frames; frame++) {
        // Play one frame
        bus.begin_frame(frame);
        nsf_play_frame(cpu, bus, hdr);
        bus.end_frame();

        // Feed APU writes to hardware simulator
        int apu_writes_this_frame = 0;
        for (auto& w : bus.trace()) {
            if (w.frame == frame) {
                apu.write(w.address, w.value);
                apu_writes_this_frame++;
                int reg = w.address - 0x4000;
                if (reg >= 0 && reg < 0x18) {
                    reg_writes[reg]++;
                    if (first_write_frame[reg] < 0) first_write_frame[reg] = frame;
                }
            }
        }
        total_apu_writes += apu_writes_this_frame;

        // Clock hardware (length counter, envelope, sweep)
        apu.clock_frame();

        // Read channel states with gating
        for (int ch = 0; ch < 4; ch++) {
            double freq;
            int volume;
            bool sounding = apu.get_channel_state(ch, freq, volume);

            FrameSnapshot snap;
            snap.frame = frame;
            snap.ch = ch;
            snap.freq = freq;
            snap.volume = volume;
            snap.timer = apu.get_timer(ch);
            snap.midi = sounding ? ApuHardware::freq_to_midi(freq) : -1;

            // Noise channel: use drum mapping
            if (ch == 3 && sounding) {
                snap.midi = noise_to_drum_note(apu.get_timer(3),
                                               0); // mode doesn't change much
            }

            timing_log.push_back(snap);
        }

        // --- Note transition detection ---
        // VirtuaNES approach: bridge short silences caused by length counter
        // expiration between re-triggers. Only emit NOTE_OFF on sustained silence
        // or pitch change.
        int tick = midi.frame_to_tick(frame);
        int events_this_frame = 0;

        for (int ch = 0; ch < 4; ch++) {
            double freq;
            int volume;
            bool sounding = apu.get_channel_state(ch, freq, volume);
            int midi_note = sounding ? ApuHardware::freq_to_midi(freq) : -1;

            // Noise drum mapping (no bridging — each hit is a separate event)
            if (ch == 3 && sounding) {
                midi_note = noise_to_drum_note(apu.get_timer(3), 0);
            }

            if (midi_note >= 0) {
                // === Channel is sounding ===
                if (midi_note != last_midi_any[ch]) {
                    // Pitch changed (or first note)
                    if (note_active[ch]) {
                        raw_events.push_back({frame, ch, last_midi[ch], 64, false});
                        events_this_frame++;
                    }
                    int velocity = (int)(volume * 127.0 / 15.0 + 0.5);
                    // Noise channel: scale down to reduce volume
                    if (ch == 3) velocity = (int)(velocity * 0.55);
                    raw_events.push_back({frame, ch, midi_note, velocity, true});
                    events_this_frame++;
                    last_midi[ch] = midi_note;
                    note_active[ch] = true;
                    note_on_frame[ch] = frame;
                }
                last_midi_any[ch] = midi_note;
                silence_frames[ch] = 0;
            } else {
                // === Channel is silent ===
                bool should_end = false;

                if (ch == 3) {
                    // Noise: short timeout — drum hits are discrete
                    silence_frames[ch]++;
                    should_end = (silence_frames[ch] >= 3);
                } else {
                    // Pulse/Triangle: end note only on explicit mute
                    // ($4000/$4004 with constant_vol=1 & volume=0)
                    int vol_addr = (ch == 0) ? 0x4000 : (ch == 1) ? 0x4004 : 0x4008;
                    for (auto& w : bus.trace()) {
                        if (w.frame == frame && w.address == (uint16_t)vol_addr) {
                            if ((w.value & 0x10) && (w.value & 0x0F) == 0) {
                                should_end = true;
                            }
                            break;
                        }
                    }
                }

                if (should_end && note_active[ch]) {
                    raw_events.push_back({frame, ch, last_midi[ch], 64, false});
                    events_this_frame++;
                    note_active[ch] = false;
                    last_midi_any[ch] = -1;
                }
            }
        }

        // Print every N frames
        if (frame < 3 || frame % print_interval == 0) {
            printf("%5d   ", frame);
            for (int c = 0; c < 4; c++) {
                double f;
                int v;
                bool s = apu.get_channel_state(c, f, v);
                if (s) {
                    int m = ApuHardware::freq_to_midi(f);
                    if (c == 3) m = noise_to_drum_note(apu.get_timer(3), 0);
                    const char* nnames[] = {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
                    printf("%s%d(v%d)  ", nnames[m%12], m/12 - 1, v);
                } else {
                    printf("---      ");
                }
            }
            if (frame == 0) printf("(INIT+PLAY)");
            printf("\n");
        }
    }

    // --- End of song: close any remaining notes ---
    for (int ch = 0; ch < 4; ch++) {
        if (note_active[ch]) {
            raw_events.push_back({max_frames, ch, last_midi[ch], 64, false});
            note_active[ch] = false;
        }
    }

    // ============================================================
    // Quantization: auto-detect BPM and snap to tempo grid
    // ============================================================
    int quantize_bpm = target_bpm;
    int base_unit_frames = 0;

    // Always auto-detect BPM
    {
        std::map<int, int> interval_hist;
        int last_on_frame[4] = {-1, -1, -1, -1};

        for (auto& ev : raw_events) {
            if (ev.note_on) {
                if (last_on_frame[ev.ch] >= 0) {
                    int interval = ev.frame - last_on_frame[ev.ch];
                    if (interval > 0) interval_hist[interval]++;
                }
                last_on_frame[ev.ch] = ev.frame;
            }
        }

        if (!interval_hist.empty()) {
            base_unit_frames = 0;
            for (auto& p : interval_hist) {
                if (p.second >= 3) { base_unit_frames = p.first; break; }
            }
            if (base_unit_frames == 0) base_unit_frames = interval_hist.begin()->first;

            double wsum = base_unit_frames * interval_hist[base_unit_frames];
            int wtotal = interval_hist[base_unit_frames];
            for (int delta = -1; delta <= 1; delta += 2) {
                int iv = base_unit_frames + delta;
                if (interval_hist.count(iv) && interval_hist[iv] > wtotal * 0.3) {
                    wsum += iv * interval_hist[iv];
                    wtotal += interval_hist[iv];
                }
            }
            double avg_interval = wsum / wtotal;
            base_unit_frames = (int)(avg_interval + 0.5);
            if (base_unit_frames < 2) base_unit_frames = 2;

            double qsec = (base_unit_frames * 2.0) / FRAME_RATE;
            quantize_bpm = (int)(60.0 / qsec + 0.5);
            while (quantize_bpm < 50) quantize_bpm *= 2;
            while (quantize_bpm > 200) quantize_bpm /= 2;

            printf("\nBase=%d BPM=%d\n", base_unit_frames, quantize_bpm);

            midi.set_tempo_bpm(quantize_bpm);
            midi.set_frame_rate((int)FRAME_RATE);

            if (do_quantize && base_unit_frames >= 2) {
                int qc = 0;
                for (auto& ev : raw_events) {
                    int q = (int)((double)ev.frame / base_unit_frames + 0.5);
                    int nf = q * base_unit_frames;
                    if (nf != ev.frame) qc++;
                    ev.frame = nf;
                }
                printf("Quantize: %d/%zu events snapped\n", qc, raw_events.size());
            }
        } else {
            midi.set_tempo_bpm(target_bpm);
            midi.set_frame_rate((int)FRAME_RATE);
        }
    }

    // ============================================================
    // Write MIDI from (possibly quantized) raw events
    // ============================================================
    for (auto& ev : raw_events) {
        int tick = midi.frame_to_tick(ev.frame);
        if (ev.note_on) {
            midi.add_note_on(tick, midi_channel(ev.ch), ev.midi_note, ev.velocity);
        } else {
            midi.add_note_off(tick, midi_channel(ev.ch), ev.midi_note, 64);
        }
    }

    // ============================================================
    // Write MIDI file
    // ============================================================
    // Build base path from input filename
    std::string base_path;
    {
        size_t dot = std::string(filepath).rfind('.');
        size_t sep = std::string(filepath).rfind('/');
        if (sep == std::string::npos) sep = std::string(filepath).rfind('\\');
        base_path = (dot != std::string::npos && dot > sep)
            ? std::string(filepath).substr(0, dot) : std::string(filepath);
    }

    // Build output filename
    std::string midi_path;
    if (midi_out) {
        midi_path = midi_out;
    } else {
        char buf[512];
        snprintf(buf, sizeof(buf), "%s_song%d_inst%d.mid",
                 base_path.c_str(), song_num + 1, noise_instrument);
        midi_path = buf;
    }

    if (midi.write(midi_path.c_str())) {
        printf("\nMIDI written: %s\n", midi_path.c_str());
    } else {
        fprintf(stderr, "\nERROR: Failed to write MIDI file\n");
    }

    // ============================================================
    // Write per-frame timing log (for BPM analysis)
    // ============================================================
    const char* timing_path = timing_out;
    char auto_timing[512] = {0};
    if (!timing_path) {
        snprintf(auto_timing, sizeof(auto_timing), "%s_song%d_timing.csv",
                 base_path.c_str(), song_num + 1);
        timing_path = auto_timing;
    }

    FILE* tf = fopen(timing_path, "w");
    if (tf) {
        fprintf(tf, "frame,ch,freq,midi,volume,timer,sounding\n");
        for (auto& s : timing_log) {
            fprintf(tf, "%d,%d,%.1f,%d,%d,%d,%d\n",
                    s.frame, s.ch, s.freq, s.midi, s.volume, s.timer,
                    s.freq > 0 ? 1 : 0);
        }
        fclose(tf);
        printf("Timing log: %s (%zu frames)\n", timing_path, timing_log.size() / 4);
    }

    // ============================================================
    // Register write summary (for diagnosing silent songs)
    // ============================================================
    printf("\n=== Register Write Summary ===\n");
    // Check for bank switch writes ($5FF8-$5FFF or $8000-$FFFF)
    printf("  Bank writes: ");
    int bank_count = 0;
    for (auto& w : bus.trace()) {
        if ((w.address >= 0x5FF8 && w.address <= 0x5FFF) ||
            (w.address >= 0x8000 && w.address < 0x10000)) {
            if (bank_count < 12) {
                printf("$%04X←$%02X(f=%d) ", w.address, w.value, w.frame);
            }
            bank_count++;
        }
    }
    if (bank_count == 0) printf("(none)");
    printf(" [total %d]\n", bank_count);
    printf("\n=== Register Write Summary ===\n");
    const char* reg_names[] = {
        "P1_VOL", "P1_SWP", "P1_TLO", "P1_THI",
        "P2_VOL", "P2_SWP", "P2_TLO", "P2_THI",
        "TRI_LIN","TRI_xxx","TRI_TLO","TRI_THI",
        "NOI_VOL","NOI_xxx","NOI_PER","NOI_LEN",
        "DMC_FRQ","DMC_LD","DMC_SA","DMC_SL",
        "CH_EN","FRM_CNT","IRQ","xxx17"
    };
    bool any_writes = false;
    for (int i = 0; i < 0x18; i++) {
        if (reg_writes[i] > 0) {
            printf("  $%04X %-7s: %4d writes (first at frame %d)\n",
                   0x4000 + i, reg_names[i],
                   reg_writes[i], first_write_frame[i]);
            any_writes = true;
        }
    }
    if (!any_writes) printf("  (no APU writes)\n");

    // ============================================================
    // Summary statistics
    // ============================================================
    printf("\n=== Summary ===\n");
    int total_events = (int)midi.events().size();
    printf("Total MIDI events: %d\n", total_events);
    printf("Total APU writes captured: %d\n", total_apu_writes);
    printf("Frames processed: %d (%.1f sec @ %.1f Hz)\n",
           max_frames, max_frames / FRAME_RATE, FRAME_RATE);
    printf("MIDI tempo: %d BPM, PPQ: %d, ticks/frame: %d\n",
           target_bpm, midi.ticks_per_beat(), midi.ticks_per_frame());

    // Channel statistics
    int ch_notes[4] = {0, 0, 0, 0};
    for (auto& ev : midi.events()) {
        if (ev.type == 0x9) { // Note On
            int midi_ch = ev.channel;
            int nes_ch = -1;
            if (midi_ch == 1) nes_ch = 0;
            else if (midi_ch == 2) nes_ch = 1;
            else if (midi_ch == 3) nes_ch = 2;
            else if (midi_ch == 4) nes_ch = 3;  // Noise → ch4
            if (nes_ch >= 0 && nes_ch < 4) ch_notes[nes_ch]++;
        }
    }
    printf("Notes per channel: P1=%d P2=%d TRI=%d NOI=%d\n",
           ch_notes[0], ch_notes[1], ch_notes[2], ch_notes[3]);

    return 0;
}
