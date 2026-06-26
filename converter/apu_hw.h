#ifndef APU_HW_H
#define APU_HW_H

#include <cstdint>

// ============================================================
// Lightweight NES APU Hardware Simulator
//
// Simulates the autonomous hardware behaviors that affect audio
// output but produce NO CPU register writes:
//   - Length Counter: auto-decrements, silences channel at 0
//   - Envelope: auto-decays volume from 15→0
//   - Sweep: auto-modifies pulse timer (pitch bend)
//   - Linear Counter (triangle): auto-decrements, silences at 0
//
// Reference: VirtuaNES APU_INTERNAL::GetFreq() gating conditions
// ============================================================

class ApuHardware {
public:
    ApuHardware();

    // Process one APU register write ($4000–$4017)
    void write(uint16_t addr, uint8_t value);

    // Run hardware clocks for one frame (60Hz)
    // Internally clocks: 2 half-frames (120Hz) + 4 quarter-frames (240Hz)
    void clock_frame();

    // --- Gating interface (VirtuaNES GetFreq equivalent) ---
    // Returns frequency in Hz, or 0 if channel is gated (silent)
    // ch: 0=Pulse1, 1=Pulse2, 2=Triangle, 3=Noise
    double get_freq(int ch) const;

    // Returns current volume 0–15 (post-envelope), or 0 if gated
    int get_volume(int ch) const;

    // Returns raw 11-bit timer value (post-sweep for pulse)
    int get_timer(int ch) const;

    // Returns MIDI note number, or -1 if gated
    int get_midi_note(int ch) const;

    // Convenience: get both freq and volume in one call
    // returns true if channel is sounding (ungated)
    bool get_channel_state(int ch, double& freq, int& volume) const;

    // Debug
    void print_state() const;

    // Freq→MIDI conversion (static, shared)
    static int freq_to_midi(double freq);
    static double timer_to_freq(int timer, int ch);

private:
    // Length counter lookup table (indexed by $4003/$4007 bits 7-3)
    static const uint8_t LENGTH_TABLE[32];

    // --- Internal state structures ---

    struct PulseChannel {
        bool enabled;        // from $4015 write
        int  timer_raw;      // last written to $4002/$4003 (pre-sweep)
        int  timer;          // current output timer (post-sweep)
        int  duty;           // 0–3
        int  volume;         // 0–15, current post-envelope level
        bool constant_volume; // $4000 bit4 (envelope halt)
        int  env_period;     // $4000 bits 3-0
        bool env_loop;       // $4000 bit5
        int  env_divider;    // counts down from period
        int  env_decay;      // decay level counter (15→0)
        bool env_start;      // start flag (set on $4003 write)

        // Length counter
        int  len_counter;    // counts down, silences at 0
        bool len_halt;       // $4000 bit5 (also halts length counter)

        // Sweep
        bool sweep_enabled;  // $4001 bit7
        int  sweep_period;   // $4001 bits 6-4
        bool sweep_negate;   // $4001 bit3
        int  sweep_shift;    // $4001 bits 2-0
        int  sweep_divider;  // counts down from period
        bool sweep_reload;   // reload flag
        bool sweep_mute;     // true when target timer > $7FF

        void reset();
    };

    struct TriangleChannel {
        bool enabled;        // from $4015
        int  timer;          // last written to $400A/$400B
        int  len_counter;    // length counter
        bool len_halt;       // $4008 bit7
        int  linear_counter; // linear counter (decrements each frame)
        bool linear_halt;    // $4008 bit7
        int  linear_reload;  // $4008 bits 6-0

        void reset();
    };

    struct NoiseChannel {
        bool enabled;
        int  period;         // 0–15 (noise period index)
        int  mode;           // 0=long, 1=short
        int  volume;         // 0–15, post-envelope
        bool constant_volume;
        int  env_period;
        bool env_loop;
        int  env_divider;
        int  env_decay;
        bool env_start;

        int  len_counter;
        bool len_halt;

        void reset();
    };

    PulseChannel    pulse[2];
    TriangleChannel triangle;
    NoiseChannel    noise;

    // $4015 channel enable bits
    bool    enable_pulse1;
    bool    enable_pulse2;
    bool    enable_triangle;
    bool    enable_noise;
    bool    enable_dmc;
    bool    frame_irq_enable;   // $4017 bit6 (5-step mode)

    // Internal helpers
    void clock_half_frame();    // 120Hz: length counter + sweep
    void clock_quarter_frame(); // 240Hz: envelope + linear counter
    void clock_length_counter(PulseChannel& ch);
    void clock_envelope(PulseChannel& ch);
    void clock_envelope(NoiseChannel& ch);
    void clock_sweep(PulseChannel& ch, int ch_index);
    void clock_linear_counter();

    // Gating checks (VirtuaNES conditions)
    bool is_gated_pulse(int ch_idx) const;
    bool is_gated_triangle() const;
    bool is_gated_noise() const;
};

#endif // APU_HW_H
