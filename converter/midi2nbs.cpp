// ============================================================
// midi2nbs — Convert Standard MIDI File to Minecraft NBS
//
// Reads .mid, maps channels/layers, programs/instruments,
// notes/keys, and tempo.  Percussion (ch 10) maps to
// NBS drum instruments by General MIDI drum map.
//
// Build:
//   g++ -std=c++11 -O2 midi2nbs.cpp midi_reader.cpp nbs_writer.cpp \
//       -o midi2nbs
// ============================================================

#include "midi_reader.h"
#include "nbs_writer.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>

// ============================================================
// GM program → NBS instrument mapping (0–127 → 0–15)
// ============================================================

static int gm_to_nbs_instrument(int program) {
    // Grouped by GM instrument family
    if (program >= 0  && program <= 7)   return 0;   // Piano → Harp
    if (program >= 8  && program <= 15)  return 8;   // Chromatic Perc → Xylophone
    if (program >= 16 && program <= 23)  return 12;  // Organ → Bit/Square
    if (program >= 24 && program <= 31)  return 7;   // Guitar → Guitar
    if (program >= 32 && program <= 39)  return 1;   // Bass → Double Bass
    if (program >= 40 && program <= 47)  return 0;   // Strings → Harp
    if (program >= 48 && program <= 55)  return 0;   // Ensemble → Harp
    if (program >= 56 && program <= 63)  return 11;  // Brass → Didgeridoo
    if (program >= 64 && program <= 71)  return 6;   // Reed → Flute
    if (program >= 72 && program <= 79)  return 6;   // Pipe → Flute
    if (program >= 80 && program <= 87)  return 12;  // Synth Lead → Bit/Square
    if (program >= 88 && program <= 95)  return 14;  // Synth Pad → Pling
    if (program >= 96 && program <= 103) return 12;  // Synth FX → Bit
    if (program >= 104 && program <= 111) return 13; // Ethnic → Banjo
    if (program >= 112 && program <= 119) return 5;  // Percussive → Bell
    if (program >= 120 && program <= 127) return 12; // Sound FX → Bit
    return 0; // fallback
}

// GM percussion map: MIDI note → NBS instrument
static int gm_perc_to_nbs(int midi_note) {
    // Bass drums
    if (midi_note == 35 || midi_note == 36) return 2;  // Acoustic/Electric Bass Drum
    // Snare drums
    if (midi_note == 38 || midi_note == 40) return 3;  // Acoustic/Electric Snare
    if (midi_note == 37) return 4;  // Side Stick → Click
    // Hi-hats
    if (midi_note == 42 || midi_note == 44) return 4;  // Closed/Pedal Hi-hat → Click
    if (midi_note == 46) return 4;  // Open Hi-hat → Click
    // Cymbals
    if (midi_note == 49 || midi_note == 52 || midi_note == 55 || midi_note == 57)
        return 5;  // Crash/Splash/China/Ride → Bell
    // Toms
    if (midi_note >= 41 && midi_note <= 50) return 2;  // Toms → Bass Drum
    // Cowbell
    if (midi_note == 56) return 10; // Cowbell
    // Claves, Woodblock
    if (midi_note == 75 || midi_note == 76) return 4; // Claves → Click
    // Default: try Bass Drum for low notes, Snare for high
    if (midi_note <= 50) return 2;
    return 3;
}

// Pick a reasonable NBS key for a percussion note
static int perc_key(int midi_note) {
    if (midi_note <= 40) return 20;  // Bass range: F#1
    if (midi_note <= 55) return 40;  // Mid range:  F#2
    return 50;                        // High range: F#3
}

int main(int argc, char** argv) {
    const char* infile  = nullptr;
    const char* outfile = nullptr;
    int tick_rate = 20;   // NBS ticks per second (standard)

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("midi2nbs — Convert Standard MIDI File to Minecraft NBS\n\n");
            printf("Usage: %s [options] <input.mid> [-o output.nbs]\n\n", argv[0]);
            printf("Options:\n");
            printf("  -t N        NBS ticks per second (default: 20)\n");
            printf("  -o FILE     Output .nbs file\n");
            printf("  -h          This help\n");
            return 0;
        } else if (strcmp(argv[i], "-t") == 0 && i + 1 < argc) {
            tick_rate = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            outfile = argv[++i];
        } else if (argv[i][0] != '-') {
            infile = argv[i];
        }
    }

    if (!infile) {
        fprintf(stderr, "Usage: %s <input.mid> [-o output.nbs]\n", argv[0]);
        return 1;
    }
    if (!outfile) {
        static char buf[512];
        snprintf(buf, sizeof(buf), "%s.nbs", infile);
        outfile = buf;
    }

    // ============================================================
    // Read MIDI
    // ============================================================
    MidiReader reader;
    if (!reader.read(infile)) {
        fprintf(stderr, "Failed to read MIDI file: %s\n", infile);
        return 1;
    }

    auto& tracks = reader.tracks();
    int ntrks = (int)tracks.size();
    printf("midi2nbs: %s → %s\n", infile, outfile);
    printf("  Format: %d, Tracks: %d, Division: %d, Tempo: %d BPM\n",
           reader.format(), ntrks, reader.ticks_per_beat(),
           60000000 / reader.tempo_us_per_beat());

    // ============================================================
    // Compute tick conversion
    // ============================================================
    // MIDI:  1 tick = tempo_us / division  microseconds
    // NBS:   1 tick = 1,000,000 / tick_rate  microseconds
    double tick_ratio = (reader.tempo_us_per_beat() * (double)tick_rate)
                      / (reader.ticks_per_beat() * 1000000.0);

    int total_nbs_notes = 0;

    // Scan for active channels
    bool ch_used[16] = {};
    bool ch_is_percussion[16] = {};
    int  ch_program[16] = {};
    for (int i = 0; i < 16; i++) ch_program[i] = -1;

    // First pass: collect channel info from tracks
    for (auto& trk : tracks) {
        for (auto& n : trk.notes) {
            ch_used[n.channel] = true;
            if (ch_program[n.channel] < 0 && trk.program >= 0)
                ch_program[n.channel] = trk.program;
        }
    }
    ch_is_percussion[9] = true;  // GM convention: channel 10 = percussion

    // ============================================================
    // Set up NBS writer
    // ============================================================
    NbsWriter nbs;
    nbs.set_ticks_per_second(tick_rate);

    // Build layer mapping: MIDI channel → NBS layer index
    int layer_map[16];
    for (int ch = 0; ch < 16; ch++) layer_map[ch] = -1;

    int nlayers = 0;
    for (int ch = 0; ch < 16; ch++) {
        if (!ch_used[ch]) continue;

        const char* name;
        if (ch == 9) {
            name = "Percussion";
        } else {
            static char buf[32];
            const char* inst = "Piano";
            int prog = ch_program[ch];
            if (prog >= 0 && prog <= 7)       inst = "Piano";
            else if (prog >= 8 && prog <= 15) inst = "Chromatic";
            else if (prog >= 16 && prog <= 23) inst = "Organ";
            else if (prog >= 24 && prog <= 31) inst = "Guitar";
            else if (prog >= 32 && prog <= 39) inst = "Bass";
            else if (prog >= 40 && prog <= 47) inst = "Strings";
            else if (prog >= 56 && prog <= 63) inst = "Brass";
            else if (prog >= 64 && prog <= 79) inst = "Woodwind";
            else if (prog >= 80 && prog <= 87) inst = "Synth";
            snprintf(buf, sizeof(buf), "Ch%d %s", ch + 1, inst);
            name = buf;
        }
        layer_map[ch] = nbs.add_layer(name);
        nlayers++;
    }

    printf("  Active channels: %d  →  %d NBS layers\n",
           nlayers, nlayers);

    // ============================================================
    // Convert notes
    // ============================================================
    int skipped_out_of_range = 0;

    for (auto& trk : tracks) {
        for (auto& n : trk.notes) {
            int lay = layer_map[n.channel];
            if (lay < 0) continue;  // unused channel

            int instrument;
            int key;
            int vel = (n.velocity * 100) / 127;  // scale 0–127 → 0–100
            if (vel < 1)  vel = 1;
            if (vel > 100) vel = 100;

            if (ch_is_percussion[n.channel]) {
                instrument = gm_perc_to_nbs(n.note);
                key        = perc_key(n.note);
            } else {
                instrument = gm_to_nbs_instrument(ch_program[n.channel]);
                key = n.note - 33;  // MIDI → NBS
                if (key < 0)  { key = 0;  skipped_out_of_range++; }
                if (key > 87) { key = 87; skipped_out_of_range++; }
            }

            int tick = (int)(n.tick * tick_ratio + 0.5);
            nbs.add_note(tick, lay, instrument, key, vel);
            total_nbs_notes++;
        }
    }

    // ============================================================
    // Write
    // ============================================================
    if (!nbs.write(outfile)) {
        fprintf(stderr, "Failed to write: %s\n", outfile);
        return 1;
    }

    printf("Done. NBS file: %s\n", outfile);
    printf("  Total notes:  %d\n", total_nbs_notes);
    printf("  Out-of-range: %d (clamped)\n", skipped_out_of_range);
    printf("  Tick rate:    %d ticks/sec\n", tick_rate);

    return 0;
}
