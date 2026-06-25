#ifndef NBS_WRITER_H
#define NBS_WRITER_H

#include <cstdint>
#include <vector>
#include <string>

// ============================================================
// Minimal NBS (Note Block Studio) file writer — no dependencies
//
// Writes OpenNBS v5 format. Binary, little-endian.
// 1 tick = 1 frame at the given tick rate.
// ============================================================

struct NbsNote {
    int tick;        // absolute tick
    int layer;       // 0-based layer index
    int instrument;  // 0–15 vanilla, 16+ custom
    int key;         // 0–87 (MIDI note - 33)
    int velocity;    // 0–100 (0 = default)
    int panning;     // 0–200 (100 = center)
    int pitch;       // cents × 100 (0 = default)
};

struct NbsLayer {
    std::string name;
    int  volume;     // 0–100
    int  stereo;     // 0=right, 100=center, 200=left
    bool locked;     // v4+
};

class NbsWriter {
public:
    NbsWriter();

    // Song metadata
    void set_title(const std::string& s)  { title_ = s; }
    void set_author(const std::string& s) { author_ = s; }
    void set_original_author(const std::string& s) { orig_author_ = s; }

    // Tick rate: ticks_per_second (e.g. 60 for 1 tick = 1 frame @ 60Hz)
    void set_ticks_per_second(int tps);

    // Add layers before adding notes (determines count)
    int  add_layer(const std::string& name, int volume = 100, int stereo = 100);

    // Add a note
    void add_note(int tick, int layer, int instrument, int key,
                  int velocity = 0, int panning = 100, int pitch = 0);

    // Write .nbs file
    bool write(const std::string& filepath);

private:
    std::string  title_;
    std::string  author_;
    std::string  orig_author_;
    int          ticks_per_sec_;
    int          vanilla_instruments_;  // default 16
    std::vector<NbsLayer> layers_;
    std::vector<NbsNote>  notes_;

    void write_string(std::vector<uint8_t>& buf, const std::string& s);
    void write_int16(std::vector<uint8_t>& buf, int16_t v);
    void write_int32(std::vector<uint8_t>& buf, int32_t v);
    void write_int8(std::vector<uint8_t>& buf, int8_t v);
};

#endif // NBS_WRITER_H
