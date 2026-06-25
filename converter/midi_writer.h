#ifndef MIDI_WRITER_H
#define MIDI_WRITER_H

#include <cstdint>
#include <vector>
#include <string>

// ============================================================
// Minimal MIDI file writer — no dependencies
//
// Writes Standard MIDI File format 0 (single track, multi-channel).
// Uses PPQ=480 with configurable tempo.  Frame timing converts
// to ticks at tick_rate ticks per frame.
// ============================================================

struct MidiEvent {
    int      tick;       // absolute tick
    uint8_t  channel;    // 0–15
    uint8_t  type;       // 0x9=NoteOn, 0x8=NoteOff, 0xC=ProgramChange
    uint8_t  note;       // 0–127
    uint8_t  velocity;   // 0–127
};

class MidiWriter {
public:
    MidiWriter();

    // Set output parameters
    void set_tempo_bpm(int bpm);    // default 150 (typical NES music tempo)
    void set_frame_rate(int hz);    // for computing ticks_per_frame

    // Add a MIDI event (tick = frame * ticks_per_frame)
    void add_note_on (int tick, int channel, int note, int velocity);
    void add_note_off(int tick, int channel, int note, int velocity);
    void add_program_change(int tick, int channel, int program);
    void add_control_change(int tick, int channel, int controller, int value);

    // Write complete .mid file
    bool write(const std::string& filepath);

    // Convert frame to MIDI tick
    int  frame_to_tick(int frame) const { return frame * ticks_per_frame_; }
    int  ms_to_ticks(int ms) const { return (int)(ms * ticks_per_frame_ * frame_rate_ / 1000.0 + 0.5); }
    int  ticks_per_frame() const { return ticks_per_frame_; }
    int  ticks_per_beat() const { return ticks_per_beat_; }

    const std::vector<MidiEvent>& events() const { return events_; }

private:
    int tempo_bpm_;
    int ticks_per_beat_;   // PPQ (default 480)
    int ticks_per_frame_;  // computed from tempo + frame_rate
    int frame_rate_;
    int us_per_beat_;
    std::vector<MidiEvent> events_;

    void write_var_len(std::vector<uint8_t>& buf, uint32_t value);
    void write_uint32_be(std::vector<uint8_t>& buf, uint32_t value);
    void write_uint16_be(std::vector<uint8_t>& buf, uint16_t value);
    void write_event(std::vector<uint8_t>& buf, const MidiEvent& ev, int& last_tick);
    bool sort_and_dedupe();
};

#endif // MIDI_WRITER_H
