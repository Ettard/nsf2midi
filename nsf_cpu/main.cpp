#include "cpu_6502.h"
#include "nsf_bus.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <vector>
#include <algorithm>
#include <string>

// Reuse the NSF header definition from the static parser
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

// MIDI note names
static int freq_to_midi(double freq) {
    if (freq <= 0) return -1;
    return (int)round(log2(freq / 440.0) * 12.0 + 69.0);
}

static const char* NOTE_NAMES[] = {
    "C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-"
};

static std::string midi_to_name(int midi) {
    if (midi < 0 || midi > 127) return "---";
    int octave = (midi / 12) - 1;
    int note = midi % 12;
    char buf[8];
    snprintf(buf, sizeof(buf), "%s%d", NOTE_NAMES[note], octave);
    return buf;
}

static const char* channel_name(ChannelType ch) {
    switch (ch) {
        case ChannelType::PULSE_1:  return "Pulse 1";
        case ChannelType::PULSE_2:  return "Pulse 2";
        case ChannelType::TRIANGLE: return "Triangle";
        case ChannelType::NOISE:    return "Noise";
        case ChannelType::DMC:      return "DMC";
        default: return "Unknown";
    }
}

static const char* event_type_name(MusicEventType t) {
    switch (t) {
        case MusicEventType::NOTE_ON:        return "NOTE_ON";
        case MusicEventType::NOTE_OFF:       return "NOTE_OFF";
        case MusicEventType::VOLUME_CHANGE:  return "VOLUME";
        case MusicEventType::DUTY_CHANGE:    return "DUTY";
        case MusicEventType::SWEEP_CHANGE:   return "SWEEP";
        case MusicEventType::CHANNEL_MUTE:   return "MUTE";
        case MusicEventType::DMC_TRIGGER:    return "DMC_TRIG";
        case MusicEventType::NOISE_EVENT:    return "NOISE_CFG";
        case MusicEventType::FRAME_END:      return "FRAME_END";
        default: return "?";
    }
}

// Collect ALL APU writes and music events, then dump them
int main(int argc, char** argv) {
    const char* filepath = nullptr;
    int max_frames = 300;       // Default: trace 300 frames (~5 seconds NTSC)
    int song_num = 0;            // 0-indexed (0 = first song)
    bool show_raw_writes = false;
    bool show_all_events = true;
    bool verbose = false;
    int silence_threshold = -1;  // -1 = disabled; N = auto-stop after N silent frames

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("NSF CPU Emulator with APU Event Extraction\n\n");
            printf("Usage: %s [options] <file.nsf>\n\n", argv[0]);
            printf("Options:\n");
            printf("  -n N        Song number (0-indexed, default: 0 = first song)\n");
            printf("  -f N        Max frames to trace (default: 300 = ~5 sec)\n");
            printf("  -s N        Auto-stop after N consecutive silent frames\n");
            printf("              (0 = no APU writes). Overrides -f limit.\n");
            printf("  --raw       Also print raw APU register writes\n");
            printf("  --summary   Show only summary, not per-event listing\n");
            printf("  -v          Verbose output\n");
            printf("  --json      Output music events as JSON\n");
            return 0;
        } else if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) {
            song_num = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-f") == 0 && i + 1 < argc) {
            max_frames = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--raw") == 0) {
            show_raw_writes = true;
        } else if (strcmp(argv[i], "--summary") == 0) {
            show_all_events = false;
        } else if (strcmp(argv[i], "-d") == 0) {
            NsfBus::set_debug(true);
        } else if (strcmp(argv[i], "-v") == 0) {
            verbose = true;
        } else if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) {
            silence_threshold = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--json") == 0) {
            // JSON mode handled below
        } else if (argv[i][0] != '-') {
            filepath = argv[i];
        }
    }

    if (!filepath) {
        fprintf(stderr, "Usage: %s <file.nsf>\n", argv[0]);
        return 1;
    }

    // ============================================================
    // Load NSF file
    // ============================================================
    FILE* f = fopen(filepath, "rb");
    if (!f) { fprintf(stderr, "Cannot open: %s\n", filepath); return 1; }

    NsfHeader header;
    fread(&header, sizeof(NsfHeader), 1, f);

    if (memcmp(header.magic, NSF_MAGIC, 5) != 0) {
        fprintf(stderr, "Not a valid NSF file\n");
        fclose(f);
        return 1;
    }

    // Read ROM data
    fseek(f, 0, SEEK_END);
    size_t file_size = ftell(f);
    size_t rom_size = file_size - sizeof(NsfHeader);
    std::vector<uint8_t> rom_data(rom_size);
    fseek(f, sizeof(NsfHeader), SEEK_SET);
    fread(rom_data.data(), 1, rom_size, f);
    fclose(f);

    // Use default NTSC speed if header value is unreasonable
    int frame_rate_hz = 60;
    int frame_interval_us = header.ntsc_speed;
    if (frame_interval_us < 100 || frame_interval_us > 100000) {
        frame_interval_us = 16666; // ~60 Hz
    }
    frame_rate_hz = (int)(1000000.0 / frame_interval_us + 0.5);

    printf("+====================================================+\n");
    printf("|   NSF CPU Emulator -- Music Event Extraction        |\n");
    printf("+====================================================+\n\n");
    printf("File:   %s\n", filepath);
    printf("Song:   %s\n", header.song_name);
    printf("Artist: %s\n", header.artist);
    printf("Track:  %d / %d (playing #%d)\n", song_num + 1, header.total_songs, song_num + 1);
    printf("Init:   $%04X   Play: $%04X   Load: $%04X\n",
           header.init_addr, header.play_addr, header.load_addr);
    printf("Frames to trace: %d  (~%.1f sec at %d Hz)\n",
           max_frames, max_frames * 1000.0 / frame_rate_hz, frame_rate_hz);
    if (silence_threshold >= 0) {
        printf("Auto-stop:        after %d silent frames (~%.1f sec)\n",
               silence_threshold, silence_threshold * 1000.0 / frame_rate_hz);
    }
    printf("\n");

    // ============================================================
    // Set up CPU and bus
    // ============================================================
    NsfBus bus;
    bus.load_nsf(rom_data.data(), rom_size, header.load_addr);
    bus.set_bankswitch_init(header.bankswitch);

    ApuStateTracker tracker;

    // Set up APU trace callback
    bus.set_apu_callback([&tracker](const ApuWriteEvent& ev) {
        // We process later in batch; callback can be used for real-time processing
    });

    Cpu6502 cpu;
    cpu.set_read_callback([&bus](uint16_t addr) { return bus.read(addr); });
    cpu.set_write_callback([&bus](uint16_t addr, uint8_t data) { bus.write(addr, data); });

    // Reset CPU (reads vectors from $FFFC/$FFFD)
    cpu.reset();

    // ============================================================
    // Initialize song
    // ============================================================
    printf("Initializing song %d...\n", song_num + 1);

    // Push fake return address → RTS returns to $FFF0 sentinel
    cpu.set_SP(0xFD);
    cpu.push(0xFF);
    cpu.push(0xEF);   // RTS → PC = $FFEF + 1 = $FFF0
    cpu.set_A((uint8_t)song_num);
    cpu.set_X(0);
    cpu.set_PC(header.init_addr);

    {
        uint32_t init_cycles = 0;
        uint32_t limit = 500000;
        while (init_cycles < limit) {
            if (cpu.get_PC() >= 0xFFF0) break;
            cpu.clock();
            init_cycles++;
        }
        printf("  Init took %u CPU cycles\n", init_cycles);
    }

    // ============================================================
    // Run play loop and collect ALL events
    // ============================================================
    printf("Running play loop for %d frames...\n", max_frames);

    std::vector<MusicEvent> all_music_events;
    int silent_frames = 0;  // consecutive frames with zero APU writes

    for (int frame = 0; frame < max_frames; frame++) {
        bus.begin_frame(frame);

        // Call play_addr like a JSR: push fake return address, set PC
        // $FFF0 → after RTS, PC = $FFF1
        cpu.push(0xFF);  // high byte
        cpu.push(0xEF);  // low byte (-1 so RTS's +1 lands on $FFF0)
        cpu.set_PC(header.play_addr);

        // Run until PC reaches sentinel or cycle limit
        uint32_t play_cycles = 0;
        uint32_t limit = 50000;
        while (play_cycles < limit) {
            if (cpu.get_PC() >= 0xFFF0) break; // hit sentinel
            cpu.clock();
            play_cycles++;
        }

        bus.end_frame();

        // Count APU writes for this frame
        int frame_writes = 0;
        for (auto& w : bus.trace()) {
            if (w.frame == frame) {
                frame_writes++;
                auto events = tracker.process_write(w, frame_rate_hz);
                for (auto& e : events) {
                    all_music_events.push_back(e);
                }
            }
        }

        // Track silent frames for auto-stop
        if (frame_writes == 0) {
            silent_frames++;
        } else {
            silent_frames = 0;
        }

        // Frame boundary
        auto fb_events = tracker.process_frame_boundary(frame, frame_rate_hz);
        for (auto& e : fb_events) {
            all_music_events.push_back(e);
        }

        if (verbose && frame % 60 == 0) {
            printf("  Frame %d... cycles=%u writes=%d\n", frame, play_cycles, frame_writes);
        }

        // Auto-stop check: break if silence threshold reached
        if (silence_threshold >= 0 && silent_frames >= silence_threshold) {
            printf("  Auto-stopped at frame %d: %d consecutive silent frames\n",
                   frame, silent_frames);
            break;
        }
    }

    printf("Done. Total APU writes captured: %zu\n", bus.trace().size());
    printf("Total music events generated:   %zu\n", all_music_events.size());

    // ============================================================
    // Post-process: compute actual note durations from NOTE_ON intervals
    // ============================================================
    // For each channel, the time between consecutive NOTE_ON events
    // is the first note's actual duration.  This is far more accurate
    // than the hardware length counter, which many NSF engines ignore.
    {
        int last_idx[5] = {-1, -1, -1, -1, -1};  // per-channel index of last NOTE_ON
        for (size_t i = 0; i < all_music_events.size(); i++) {
            auto& e = all_music_events[i];
            if (e.type == MusicEventType::NOTE_ON) {
                int ch = (int)e.channel;
                if (last_idx[ch] >= 0) {
                    auto& prev = all_music_events[last_idx[ch]];
                    // Store actual duration in ms (overwrites hardware len)
                    double dur_ms = e.time_ms - prev.time_ms;
                    prev.length_index = (int)(dur_ms + 0.5);
                }
                // Mark current as "still ringing" until next NOTE_ON
                e.length_index = -1;
                last_idx[ch] = (int)i;
            }
        }
    }

    printf("\n");

    // ============================================================
    // Output music events
    // ============================================================
    if (show_all_events) {
        printf("+------+-----------+----------+----------+--------+---------+--------------------------+\n");
        printf("|                              Music Event List                                        |\n");
        printf("+------+-----------+----------+----------+--------+---------+--------------------------+\n");
        printf("|Frame | Time(ms)  | Channel  | Event    | Note   | Freq(Hz)| Details                  |\n");
        printf("+------+-----------+----------+----------+--------+---------+--------------------------+\n");

        for (auto& e : all_music_events) {
            if (e.type == MusicEventType::FRAME_END) continue; // skip frame markers

            char note_str[8] = "---";
            char freq_str[16] = "---";
            char detail[64] = "";

            if (e.midi_note >= 0) {
                snprintf(note_str, sizeof(note_str), "%s", midi_to_name(e.midi_note).c_str());
            }
            if (e.frequency > 0) {
                snprintf(freq_str, sizeof(freq_str), "%.1f", e.frequency);
            }

            if (e.type == MusicEventType::NOTE_ON) {
                if (e.channel == ChannelType::NOISE) {
                    snprintf(detail, sizeof(detail), "period=%d mode=%s vol=%d",
                             e.noise_period, e.noise_mode ? "short" : "long", e.volume);
                } else if (e.length_index >= 0) {
                    snprintf(detail, sizeof(detail), "timer=%d dur=%-4dms vol=%d",
                             e.timer, e.length_index, e.volume);
                } else {
                    snprintf(detail, sizeof(detail), "timer=%d dur=?     vol=%d",
                             e.timer, e.volume);
                }
                if (e.channel == ChannelType::PULSE_1 || e.channel == ChannelType::PULSE_2) {
                    snprintf(detail + strlen(detail), sizeof(detail) - strlen(detail),
                             " duty=%d", e.duty);
                }
            } else if (e.type == MusicEventType::VOLUME_CHANGE) {
                snprintf(detail, sizeof(detail), "vol=%d %s", e.volume,
                         e.constant_volume ? "fixed" : "env");
            } else if (e.type == MusicEventType::DUTY_CHANGE) {
                snprintf(detail, sizeof(detail), "duty=%d", e.duty);
            } else if (e.type == MusicEventType::SWEEP_CHANGE) {
                snprintf(detail, sizeof(detail), "period=%d neg=%d shift=%d",
                         e.sweep_period, e.sweep_negative, e.sweep_shift);
            } else if (e.type == MusicEventType::DMC_TRIGGER) {
                snprintf(detail, sizeof(detail), "addr=$%04X len=%d rate=%d loop=%d",
                         e.dmc_sample_addr, e.dmc_sample_len, e.dmc_rate, e.dmc_loop);
            } else if (e.type == MusicEventType::NOISE_EVENT) {
                snprintf(detail, sizeof(detail), "period=%d mode=%s",
                         e.noise_period, e.noise_mode ? "short" : "long");
            }

            printf("|%5d | %8.1f  | %-8s | %-8s | %6s | %7s | %-24s |\n",
                   e.frame, e.time_ms,
                   channel_name(e.channel),
                   event_type_name(e.type),
                   note_str, freq_str, detail);
        }

        printf("+------+-----------+----------+----------+--------+---------+--------------------------+\n");
    }

    // ============================================================
    // Summary
    // ============================================================
    printf("\n+====================================================+\n");
    printf("|              Channel Summary                       |\n");
    printf("+====================================================+\n\n");

    // Count notes per channel
    int note_counts[5] = {};
    int vol_changes[5] = {};
    double min_freq[5], max_freq[5];
    for (int i = 0; i < 5; i++) { min_freq[i] = 1e9; max_freq[i] = 0; }

    for (auto& e : all_music_events) {
        int ci = (int)e.channel;
        if (e.type == MusicEventType::NOTE_ON) {
            note_counts[ci]++;
            if (e.frequency > 0 && e.channel != ChannelType::NOISE) {
                if (e.frequency < min_freq[ci]) min_freq[ci] = e.frequency;
                if (e.frequency > max_freq[ci]) max_freq[ci] = e.frequency;
            }
        }
        if (e.type == MusicEventType::VOLUME_CHANGE) {
            vol_changes[ci]++;
        }
    }

    for (int i = 0; i < 5; i++) {
        ChannelType ct = (ChannelType)i;
        printf("  %-10s: %4d notes, %3d volume changes",
               channel_name(ct), note_counts[i], vol_changes[i]);
        if (ct != ChannelType::NOISE && ct != ChannelType::DMC && note_counts[i] > 0) {
            printf(",  range: %s (%5.1f Hz) — %s (%5.1f Hz)",
                   midi_to_name(freq_to_midi(min_freq[i])).c_str(), min_freq[i],
                   midi_to_name(freq_to_midi(max_freq[i])).c_str(), max_freq[i]);
        }
        printf("\n");
    }

    // ============================================================
    // Raw APU writes (if requested)
    // ============================================================
    if (show_raw_writes && !bus.trace().empty()) {
        printf("\n+------+--------+------------------------------------+\n");
        printf("|        Raw APU Register Writes (first 100)         |\n");
        printf("+------+--------+------------------------------------+\n");
        printf("|Frame | Cycle  | Address -> Value                   |\n");
        printf("+------+--------+------------------------------------+\n");

        int show = std::min((int)bus.trace().size(), 100);
        for (int i = 0; i < show; i++) {
            auto& w = bus.trace()[i];
            printf("|%5d | %6d | $%04X -> $%02X                        |\n",
                   w.frame, w.cycle, w.address, w.value);
        }
        if (bus.trace().size() > 100) {
            printf("|  ... (%zu more writes)                             |\n",
                   bus.trace().size() - 100);
        }
        printf("+------+--------+------------------------------------+\n");
    }

    return 0;
}
