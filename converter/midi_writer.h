#ifndef MIDI_WRITER_H
#define MIDI_WRITER_H

#include <cstdint>
#include <vector>
#include <string>

// ============================================================
// Minimal MIDI file writer — no dependencies
//
// Writes Standard MIDI File format 0 (single track, multi-channel).
// Tick = frame number (division = frame_rate so 1 tick = 1 frame).
// ============================================================

struct MidiEvent {
    int      tick;       // absolute tick (frame number)
    uint8_t  channel;    // 0–15
    uint8_t  type;       // 0x9=NoteOn, 0x8=NoteOff, 0xC=ProgramChange
    uint8_t  note;       // 0–127 or 0–127 for program
    uint8_t  velocity;   // 0–127
};

class MidiWriter {
public:
    MidiWriter();

    // Set output parameters
    void set_frame_rate(int rate_hz);  // typically 50 or 60
    void set_tempo_bpm(int bpm);       // default 60 (1 tick = 1 frame @ 60Hz)

    // Add a MIDI event
    void add_note_on (int tick, int channel, int note, int velocity);
    void add_note_off(int tick, int channel, int note, int velocity);
    void add_program_change(int tick, int channel, int program);
    void add_control_change(int tick, int channel, int controller, int value);

    // Write complete .mid file
    bool write(const std::string& filepath);

    // Access raw events for debugging
    const std::vector<MidiEvent>& events() const { return events_; }

private:
    int frame_rate_;
    int tempo_bpm_;
    int ticks_per_beat_;   // = frame_rate, so 1 tick = 1 frame
    int us_per_beat_;      // computed from tempo_bpm
    std::vector<MidiEvent> events_;

    void write_var_len(std::vector<uint8_t>& buf, uint32_t value);
    void write_uint32_be(std::vector<uint8_t>& buf, uint32_t value);
    void write_uint16_be(std::vector<uint8_t>& buf, uint16_t value);
    void write_uint8(std::vector<uint8_t>& buf, uint8_t value);
    void write_event(std::vector<uint8_t>& buf, const MidiEvent& ev, int& last_tick);
    bool sort_and_dedupe();
};

#endif // MIDI_WRITER_H
