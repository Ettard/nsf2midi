#include "midi_writer.h"
#include <cstdio>
#include <cstring>
#include <algorithm>

MidiWriter::MidiWriter()
    : frame_rate_(60)
    , tempo_bpm_(60)
    , ticks_per_beat_(60)
    , us_per_beat_(1000000)  // 60 BPM → 1 tick = 1 frame @ 60Hz
{
}

void MidiWriter::set_frame_rate(int rate_hz) {
    frame_rate_ = rate_hz;
    ticks_per_beat_ = rate_hz;  // 1 tick = 1 frame
    us_per_beat_ = 60 * 1000000 / tempo_bpm_;
}

void MidiWriter::set_tempo_bpm(int bpm) {
    tempo_bpm_ = bpm;
    us_per_beat_ = 60 * 1000000 / bpm;
}

void MidiWriter::add_note_on(int tick, int channel, int note, int velocity) {
    MidiEvent ev;
    ev.tick = tick;
    ev.channel = channel;
    ev.type = 0x9;
    ev.note = note;
    ev.velocity = velocity;
    events_.push_back(ev);
}

void MidiWriter::add_note_off(int tick, int channel, int note, int velocity) {
    MidiEvent ev;
    ev.tick = tick;
    ev.channel = channel;
    ev.type = 0x8;
    ev.note = note;
    ev.velocity = velocity;
    events_.push_back(ev);
}

void MidiWriter::add_program_change(int tick, int channel, int program) {
    MidiEvent ev;
    ev.tick = tick;
    ev.channel = channel;
    ev.type = 0xC;
    ev.note = program;
    ev.velocity = 0;
    events_.push_back(ev);
}

void MidiWriter::add_control_change(int tick, int channel, int controller, int value) {
    MidiEvent ev;
    ev.tick = tick;
    ev.channel = channel;
    ev.type = 0xB;
    ev.note = controller;
    ev.velocity = value;
    events_.push_back(ev);
}

// ============================================================
// Variable-length quantity encoding (MIDI standard)
// 7 bits per byte, MSB = continuation flag
// ============================================================
void MidiWriter::write_var_len(std::vector<uint8_t>& buf, uint32_t value) {
    if (value == 0) {
        buf.push_back(0);
        return;
    }
    uint8_t bytes[4];
    int n = 0;
    while (value > 0) {
        bytes[n++] = value & 0x7F;
        value >>= 7;
    }
    // Write in reverse, with continuation bit on all except the last
    for (int i = n - 1; i >= 0; i--) {
        uint8_t b = bytes[i];
        if (i > 0) b |= 0x80;  // continuation bit
        buf.push_back(b);
    }
}

void MidiWriter::write_uint32_be(std::vector<uint8_t>& buf, uint32_t value) {
    buf.push_back((value >> 24) & 0xFF);
    buf.push_back((value >> 16) & 0xFF);
    buf.push_back((value >> 8)  & 0xFF);
    buf.push_back(value & 0xFF);
}

void MidiWriter::write_uint16_be(std::vector<uint8_t>& buf, uint16_t value) {
    buf.push_back((value >> 8) & 0xFF);
    buf.push_back(value & 0xFF);
}

void MidiWriter::write_uint8(std::vector<uint8_t>& buf, uint8_t value) {
    buf.push_back(value);
}

// Sort events by tick, putting Note Off before Note On at same tick
bool MidiWriter::sort_and_dedupe() {
    std::stable_sort(events_.begin(), events_.end(),
        [](const MidiEvent& a, const MidiEvent& b) {
            if (a.tick != b.tick) return a.tick < b.tick;
            // Note Off (0x8) before Note On (0x9) at same tick
            if (a.type != b.type) return a.type < b.type;
            return a.channel < b.channel;
        });
    return true;
}

void MidiWriter::write_event(std::vector<uint8_t>& buf, const MidiEvent& ev, int& last_tick) {
    // Delta time
    int delta = ev.tick - last_tick;
    if (delta < 0) delta = 0;
    write_var_len(buf, delta);
    last_tick = ev.tick;

    uint8_t status = (ev.type << 4) | (ev.channel & 0x0F);
    buf.push_back(status);
    buf.push_back(ev.note & 0x7F);
    buf.push_back(ev.velocity & 0x7F);
}

bool MidiWriter::write(const std::string& filepath) {
    if (events_.empty()) return false;

    sort_and_dedupe();

    FILE* f = fopen(filepath.c_str(), "wb");
    if (!f) return false;

    std::vector<uint8_t> track_data;
    int last_tick = 0;

    // Track setup: tempo meta event
    {
        // FF 51 03 tt tt tt
        int t = us_per_beat_;
        track_data.push_back(0x00); // delta=0
        track_data.push_back(0xFF); // meta
        track_data.push_back(0x51); // tempo
        track_data.push_back(0x03); // length
        track_data.push_back((t >> 16) & 0xFF);
        track_data.push_back((t >> 8)  & 0xFF);
        track_data.push_back(t & 0xFF);
        last_tick = 0;
    }

    // Track name meta event (optional, but good practice)
    {
        const char* name = "NSF to MIDI";
        int len = (int)strlen(name);
        track_data.push_back(0x00);
        track_data.push_back(0xFF);
        track_data.push_back(0x03); // track name
        write_var_len(track_data, len);
        for (int i = 0; i < len; i++) track_data.push_back(name[i]);
    }

    // Write all events
    for (auto& ev : events_) {
        write_event(track_data, ev, last_tick);
    }

    // End of track
    {
        track_data.push_back(0x00); // delta=0
        track_data.push_back(0xFF);
        track_data.push_back(0x2F);
        track_data.push_back(0x00);
    }

    // ============================================================
    // Write MIDI file header
    // ============================================================
    uint8_t header[14];
    int pos = 0;
    memcpy(header + pos, "MThd", 4); pos += 4;
    header[pos++] = 0; header[pos++] = 0; header[pos++] = 0; header[pos++] = 6; // length
    header[pos++] = 0; header[pos++] = 0; // format 0
    header[pos++] = 0; header[pos++] = 1; // 1 track
    header[pos++] = (ticks_per_beat_ >> 8) & 0xFF;
    header[pos++] = ticks_per_beat_ & 0xFF;
    fwrite(header, 1, pos, f);

    // "MTrk" chunk
    uint8_t trk_header[8];
    pos = 0;
    memcpy(trk_header + pos, "MTrk", 4); pos += 4;
    trk_header[pos++] = (track_data.size() >> 24) & 0xFF;
    trk_header[pos++] = (track_data.size() >> 16) & 0xFF;
    trk_header[pos++] = (track_data.size() >> 8)  & 0xFF;
    trk_header[pos++] = track_data.size() & 0xFF;
    fwrite(trk_header, 1, pos, f);
    fwrite(track_data.data(), 1, track_data.size(), f);

    fclose(f);
    return true;
}
