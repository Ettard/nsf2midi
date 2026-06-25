#include "nbs_writer.h"
#include <cstdio>
#include <cstring>
#include <algorithm>

NbsWriter::NbsWriter()
    : ticks_per_sec_(60)
    , vanilla_instruments_(16)
{
}

void NbsWriter::set_ticks_per_second(int tps) {
    ticks_per_sec_ = tps;
}

int NbsWriter::add_layer(const std::string& name, int volume, int stereo) {
    NbsLayer l;
    l.name   = name;
    l.volume = volume;
    l.stereo = stereo;
    l.locked = false;
    layers_.push_back(l);
    return (int)layers_.size() - 1;
}

void NbsWriter::add_note(int tick, int layer, int instrument, int key,
                          int velocity, int panning, int pitch) {
    NbsNote n;
    n.tick       = tick;
    n.layer      = layer;
    n.instrument = instrument;
    n.key        = key;
    n.velocity   = velocity;
    n.panning    = panning;
    n.pitch      = pitch;
    notes_.push_back(n);
}

// ============================================================
// Binary writers (little-endian)
// ============================================================

void NbsWriter::write_string(std::vector<uint8_t>& buf, const std::string& s) {
    int32_t len = (int32_t)s.size();
    write_int32(buf, len);
    for (char c : s) buf.push_back((uint8_t)c);
}

void NbsWriter::write_int16(std::vector<uint8_t>& buf, int16_t v) {
    buf.push_back(v & 0xFF);
    buf.push_back((v >> 8) & 0xFF);
}

void NbsWriter::write_int32(std::vector<uint8_t>& buf, int32_t v) {
    buf.push_back(v & 0xFF);
    buf.push_back((v >> 8)  & 0xFF);
    buf.push_back((v >> 16) & 0xFF);
    buf.push_back((v >> 24) & 0xFF);
}

void NbsWriter::write_int8(std::vector<uint8_t>& buf, int8_t v) {
    buf.push_back((uint8_t)v);
}

bool NbsWriter::write(const std::string& filepath) {
    // Sort notes by tick
    std::stable_sort(notes_.begin(), notes_.end(),
        [](const NbsNote& a, const NbsNote& b) {
            if (a.tick != b.tick) return a.tick < b.tick;
            return a.layer < b.layer;
        });

    // Compute song length in ticks
    int song_length = 0;
    for (auto& n : notes_)
        if (n.tick > song_length) song_length = n.tick;
    song_length++; // at least 1 tick past last note

    std::vector<uint8_t> buf;

    // ============================================================
    // Header (v1 format — widest compatibility with OpenNBS + original NBS)
    // ============================================================
    write_int16(buf, 0);       // length = 0 (new format marker)
    write_int8 (buf, 1);       // NBS version = 1
    write_int8 (buf, vanilla_instruments_);
    // v1 does not re-store song_length (added in v3)
    write_int16(buf, (int16_t)layers_.size());

    write_string(buf, title_.empty() ? "Untitled" : title_);
    write_string(buf, author_.empty() ? "nsf2nbs" : author_);
    write_string(buf, orig_author_.empty() ? "" : orig_author_);
    write_string(buf, "");  // description

    // tempo = ticks_per_second * 100
    write_int16(buf, (int16_t)(ticks_per_sec_ * 100));

    write_int8(buf, 0);   // auto-save off
    write_int8(buf, 1);   // auto-save duration (ignored)
    write_int8(buf, 4);   // time signature: 4/4
    write_int32(buf, 0);  // minutes spent
    write_int32(buf, 0);  // left clicks
    write_int32(buf, 0);  // right clicks
    write_int32(buf, (int32_t)notes_.size()); // note blocks added
    write_int32(buf, 0);  // note blocks removed
    write_string(buf, "");// MIDI file name (none)
    // v0: no loop fields

    // ============================================================
    // Note blocks (v0/v1 format: tick-jump + layer-jump encoding)
    // Both tick_jump and layer_jump are DELTA values (int16).
    // tick_jump=0 → same tick as previous group.
    // layer_jump=0 → same layer as previous note.
    // ============================================================
    {
        size_t i = 0;
        while (i < notes_.size()) {
            // Start new tick group: delta from previous group's tick
            int tick_jump = (i == 0) ? notes_[i].tick
                           : (notes_[i].tick - notes_[i-1].tick);
            if (tick_jump < 0) tick_jump = 0;
            write_int16(buf, (int16_t)tick_jump);

            // Write all notes at this tick
            int prev_layer = -1;
            int cur_tick = notes_[i].tick;
            while (i < notes_.size() && notes_[i].tick == cur_tick) {
                int layer_jump = (prev_layer < 0)
                    ? notes_[i].layer
                    : (notes_[i].layer - prev_layer);
                if (layer_jump < 0) layer_jump = 0;
                write_int16(buf, (int16_t)layer_jump);
                prev_layer = notes_[i].layer;
                write_int8(buf, (int8_t)notes_[i].instrument);
                write_int8(buf, (int8_t)notes_[i].key);
                i++;
            }
            // End this tick group: layer_jump=0
            write_int16(buf, 0);
        }
        // End all notes: tick_jump=0
        write_int16(buf, 0);
    }

    // ============================================================
    // Layers (v1: name + volume + panning. v4+: +lock before volume)
    // ============================================================
    for (auto& l : layers_) {
        write_string(buf, l.name);
        write_int8(buf, (int8_t)l.volume);
        write_int8(buf, (int8_t)l.stereo);  // consumed even in v1 (ignored)
    }

    // No custom instruments (count = 0)
    write_int8(buf, 0);

    // ============================================================
    // Write file
    // ============================================================
    FILE* f = fopen(filepath.c_str(), "wb");
    if (!f) return false;
    fwrite(buf.data(), 1, buf.size(), f);
    fclose(f);
    return true;
}
