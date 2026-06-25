#include "midi_reader.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <map>

MidiReader::MidiReader()
    : format_(0), ntrks_(0), division_(480), tempo_(500000)
{
}

double MidiReader::tick_to_ms(int tick) const {
    // ms = tick * (μs_per_beat / 1000) / ticks_per_beat
    return tick * (tempo_ / 1000.0) / division_;
}

// ============================================================
// Binary readers
// ============================================================

uint32_t MidiReader::read_var_len(const uint8_t*& p, const uint8_t* end) {
    uint32_t value = 0;
    for (int i = 0; i < 4 && p < end; i++) {
        uint8_t b = *p++;
        value = (value << 7) | (b & 0x7F);
        if (!(b & 0x80)) break;
    }
    return value;
}

uint32_t MidiReader::read_uint32_be(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16)
         | ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

uint16_t MidiReader::read_uint16_be(const uint8_t* p) {
    return ((uint16_t)p[0] << 8) | (uint16_t)p[1];
}

// ============================================================
// Track parsing
// ============================================================

void MidiReader::parse_track(const uint8_t* data, size_t len, MidiTrack& track) {
    const uint8_t* p   = data;
    const uint8_t* end = data + len;
    int  abs_tick  = 0;
    uint8_t running_status = 0;

    // Active notes: key = (channel << 8) | note, value = {tick, velocity}
    std::map<int, std::pair<int,int>> active;  // (ch,note) → (start_tick, velocity)

    while (p < end) {
        uint32_t delta = read_var_len(p, end);
        if (p >= end) break;
        abs_tick += delta;

        uint8_t status = *p;
        if (status & 0x80) {
            running_status = status;
            p++;
        } else {
            status = running_status;
        }

        uint8_t cmd = status & 0xF0;
        uint8_t ch  = status & 0x0F;

        if (cmd == 0x80 || cmd == 0x90) {
            // Note Off / Note On
            if (p + 1 >= end) break;
            uint8_t note     = *p++;
            uint8_t velocity = *p++;

            if (cmd == 0x90 && velocity > 0) {
                // Note On
                int key = (ch << 8) | note;
                active[key] = {abs_tick, velocity};
            } else {
                // Note Off (or Note On with velocity 0)
                int key = (ch << 8) | note;
                auto it = active.find(key);
                if (it != active.end()) {
                    MidiNote mn;
                    mn.tick     = it->second.first;
                    mn.channel  = ch;
                    mn.note     = note;
                    mn.velocity = it->second.second;
                    mn.duration = abs_tick - it->second.first;
                    track.notes.push_back(mn);
                    active.erase(it);
                }
            }
        } else if (cmd == 0xA0) {
            // Polyphonic Key Pressure (2 bytes, skip)
            if (p + 1 >= end) break;
            p += 2;
        } else if (cmd == 0xB0) {
            // Control Change (2 bytes, skip)
            if (p + 1 >= end) break;
            p += 2;
        } else if (cmd == 0xC0) {
            // Program Change (1 byte)
            if (p >= end) break;
            if (track.program < 0) track.program = *p;
            p++;
        } else if (cmd == 0xD0) {
            // Channel Pressure (1 byte, skip)
            if (p >= end) break;
            p++;
        } else if (cmd == 0xE0) {
            // Pitch Bend (2 bytes, skip)
            if (p + 1 >= end) break;
            p += 2;
        } else if (status == 0xFF) {
            // Meta event
            if (p >= end) break;
            uint8_t type = *p++;
            uint32_t metalen = read_var_len(p, end);
            if (p + metalen > end) break;

            if (type == 0x51 && metalen == 3) {
                // Tempo
                tempo_ = ((uint32_t)p[0] << 16)
                       | ((uint32_t)p[1] << 8)
                       | (uint32_t)p[2];
            } else if (type == 0x03) {
                // Track name
                track.name.assign((const char*)p, metalen);
            } else if (type == 0x2F) {
                // End of track
                p += metalen;
                break;
            }
            p += metalen;
        } else {
            // Unknown, skip 1 byte and retry
            p++;
        }
    }

    // Close any still-open notes (shouldn't happen in well-formed files)
    for (auto& kv : active) {
        MidiNote mn;
        mn.tick     = kv.second.first;
        mn.channel  = kv.first >> 8;
        mn.note     = kv.first & 0xFF;
        mn.velocity = kv.second.second;
        mn.duration = abs_tick - kv.second.first;
        if (mn.duration > 0) track.notes.push_back(mn);
    }

    if (track.program < 0) track.program = 0; // default piano
}

// ============================================================
// File reading
// ============================================================

bool MidiReader::read(const std::string& filepath) {
    FILE* f = fopen(filepath.c_str(), "rb");
    if (!f) return false;

    // Read entire file
    fseek(f, 0, SEEK_END);
    size_t size = ftell(f);
    fseek(f, 0, SEEK_SET);
    std::vector<uint8_t> data(size);
    fread(data.data(), 1, size, f);
    fclose(f);

    const uint8_t* p = data.data();
    const uint8_t* end = p + size;

    // "MThd" chunk
    if (p + 14 > end) return false;
    if (memcmp(p, "MThd", 4) != 0) return false;
    p += 4;
    uint32_t hdr_len = read_uint32_be(p); p += 4;
    if (hdr_len < 6) return false;
    format_ = read_uint16_be(p); p += 2;
    ntrks_  = read_uint16_be(p); p += 2;
    division_ = read_uint16_be(p); p += 2;

    // Skip extra header bytes if present
    if (hdr_len > 6) p += (hdr_len - 6);

    // Parse each track
    for (int t = 0; t < ntrks_; t++) {
        if (p + 8 > end) break;
        if (memcmp(p, "MTrk", 4) != 0) break;
        p += 4;
        uint32_t trk_len = read_uint32_be(p); p += 4;
        if (p + trk_len > end) break;

        MidiTrack track;
        track.program = -1;
        parse_track(p, trk_len, track);
        tracks_.push_back(track);
        p += trk_len;
    }

    return !tracks_.empty();
}
