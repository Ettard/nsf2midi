#ifndef MIDI_READER_H
#define MIDI_READER_H

#include <cstdint>
#include <vector>
#include <string>

// ============================================================
// Minimal MIDI file reader — no dependencies
//
// Reads Standard MIDI File format 0 and 1.
// Extracts note-on/note-off pairs with computed durations.
// ============================================================

struct MidiNote {
    int tick;       // absolute tick
    int channel;    // 0–15
    int note;       // 0–127
    int velocity;   // 0–127
    int duration;   // ticks until note-off
};

struct MidiTrack {
    std::vector<MidiNote> notes;
    int    program;        // first program change encountered
    std::string name;      // track name (from meta event)
};

class MidiReader {
public:
    MidiReader();

    bool read(const std::string& filepath);

    int  ticks_per_beat()    const { return division_; }
    int  tempo_us_per_beat() const { return tempo_; }
    int  format()            const { return format_; }
    const std::vector<MidiTrack>& tracks() const { return tracks_; }

    // Convert tick to ms (approximately, ignoring tempo changes)
    double tick_to_ms(int tick) const;

private:
    int  format_;
    int  ntrks_;
    int  division_;
    int  tempo_;  // μs per beat (default 500000 = 120 BPM)
    std::vector<MidiTrack> tracks_;

    // Parsing helpers
    uint32_t read_var_len(const uint8_t*& p, const uint8_t* end);
    uint32_t read_uint32_be(const uint8_t* p);
    uint16_t read_uint16_be(const uint8_t* p);

    void parse_track(const uint8_t* data, size_t len, MidiTrack& track);
};

#endif // MIDI_READER_H
