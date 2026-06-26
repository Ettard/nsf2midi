#include "midi_writer.h"
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <cmath>

MidiWriter::MidiWriter()
    : tempo_bpm_(150)
    , ticks_per_beat_(480)
    , ticks_per_frame_(20)
    , frame_rate_(60)
    , us_per_beat_(400000)  // 150 BPM = 400000 us/beat
{
}

void MidiWriter::set_tempo_bpm(int bpm) {
    tempo_bpm_ = bpm;
    us_per_beat_ = (int)(60.0 * 1000000.0 / bpm + 0.5);
    // Recompute ticks_per_frame_
    ticks_per_frame_ = (int)(ticks_per_beat_ * bpm / (frame_rate_ * 60.0) + 0.5);
}

void MidiWriter::set_frame_rate(int hz) {
    frame_rate_ = hz;
    // ticks_per_frame = PPQ * BPM / (frame_rate * 60)
    ticks_per_frame_ = (int)(ticks_per_beat_ * tempo_bpm_ / (frame_rate_ * 60.0) + 0.5);
    if (ticks_per_frame_ < 1) ticks_per_frame_ = 1;
}

void MidiWriter::add_note_on(int tick, int channel, int note, int velocity) {
    events_.push_back({tick, (uint8_t)channel, 0x9, (uint8_t)note, (uint8_t)velocity});
}

void MidiWriter::add_note_off(int tick, int channel, int note, int velocity) {
    events_.push_back({tick, (uint8_t)channel, 0x8, (uint8_t)note, (uint8_t)velocity});
}

void MidiWriter::add_program_change(int tick, int channel, int program) {
    events_.push_back({tick, (uint8_t)channel, 0xC, (uint8_t)program, 0});
}

void MidiWriter::add_control_change(int tick, int channel, int controller, int value) {
    events_.push_back({tick, (uint8_t)channel, 0xB, (uint8_t)controller, (uint8_t)value});
}

// ============================================================
// Variable-length quantity encoding
// ============================================================

void MidiWriter::write_var_len(std::vector<uint8_t>& buf, uint32_t value) {
    if (value == 0) { buf.push_back(0); return; }
    uint8_t bytes[4]; int n = 0;
    while (value > 0) { bytes[n++] = value & 0x7F; value >>= 7; }
    for (int i = n - 1; i >= 0; i--) {
        uint8_t b = bytes[i];
        if (i > 0) b |= 0x80;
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

bool MidiWriter::sort_and_dedupe() {
    std::stable_sort(events_.begin(), events_.end(),
        [](const MidiEvent& a, const MidiEvent& b) {
            if (a.tick != b.tick) return a.tick < b.tick;
            if (a.type != b.type) return a.type < b.type;
            return a.channel < b.channel;
        });
    return true;
}

void MidiWriter::write_event(std::vector<uint8_t>& buf, const MidiEvent& ev, int& last_tick) {
    int delta = ev.tick - last_tick;
    if (delta < 0) delta = 0;
    write_var_len(buf, delta);
    last_tick = ev.tick;
    uint8_t status = (ev.type << 4) | (ev.channel & 0x0F);
    buf.push_back(status);
    buf.push_back(ev.note & 0x7F);
    // Program Change (0xC) and Channel Pressure (0xD) take only 1 data byte
    if (ev.type != 0xC && ev.type != 0xD)
        buf.push_back(ev.velocity & 0x7F);
}

bool MidiWriter::write(const std::string& filepath) {
    if (events_.empty()) return false;

    sort_and_dedupe();

    FILE* f = fopen(filepath.c_str(), "wb");
    if (!f) return false;

    std::vector<uint8_t> trk;
    int last_tick = 0;

    // Tempo meta
    {
        int t = us_per_beat_;
        trk.push_back(0x00);
        trk.push_back(0xFF); trk.push_back(0x51); trk.push_back(0x03);
        trk.push_back((t >> 16) & 0xFF);
        trk.push_back((t >> 8)  & 0xFF);
        trk.push_back(t & 0xFF);
        last_tick = 0;
    }

    // Track name
    {
        const char* name = "NSF to MIDI";
        int len = (int)strlen(name);
        trk.push_back(0x00); trk.push_back(0xFF); trk.push_back(0x03);
        write_var_len(trk, len);
        for (int i = 0; i < len; i++) trk.push_back(name[i]);
    }

    // Events
    for (auto& ev : events_) {
        write_event(trk, ev, last_tick);
    }

    // End of track
    trk.push_back(0x00); trk.push_back(0xFF); trk.push_back(0x2F); trk.push_back(0x00);

    // Header
    uint8_t hdr[14];
    int pos = 0;
    memcpy(hdr + pos, "MThd", 4); pos += 4;
    hdr[pos++] = 0; hdr[pos++] = 0; hdr[pos++] = 0; hdr[pos++] = 6;
    hdr[pos++] = 0; hdr[pos++] = 0;  // format 0
    hdr[pos++] = 0; hdr[pos++] = 1;  // 1 track
    hdr[pos++] = (ticks_per_beat_ >> 8) & 0xFF;
    hdr[pos++] = ticks_per_beat_ & 0xFF;
    fwrite(hdr, 1, pos, f);

    // Track
    uint8_t thdr[8];
    pos = 0;
    memcpy(thdr + pos, "MTrk", 4); pos += 4;
    thdr[pos++] = (trk.size() >> 24) & 0xFF;
    thdr[pos++] = (trk.size() >> 16) & 0xFF;
    thdr[pos++] = (trk.size() >> 8)  & 0xFF;
    thdr[pos++] = trk.size() & 0xFF;
    fwrite(thdr, 1, pos, f);
    fwrite(trk.data(), 1, trk.size(), f);

    fclose(f);
    return true;
}
