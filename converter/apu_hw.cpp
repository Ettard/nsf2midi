#include "apu_hw.h"
#include <cmath>
#include <cstdio>

// ============================================================
// NES APU Length Counter Table
// Index: bits 7-3 of $4003/$4007/$400B/$400F
// ============================================================
const uint8_t ApuHardware::LENGTH_TABLE[32] = {
    0x0A, 0xFE, 0x14, 0x02, 0x28, 0x04, 0x50, 0x06,
    0xA0, 0x08, 0x3C, 0x0A, 0x0E, 0x0C, 0x1A, 0x0E,
    0x0C, 0x10, 0x18, 0x12, 0x30, 0x14, 0x60, 0x16,
    0xC0, 0x18, 0x48, 0x1A, 0x10, 0x1C, 0x20, 0x1E
};

// ============================================================
// Clock constants
// ============================================================
static const double CPU_CLOCK = 1789773.0;

// ============================================================
// Channel reset
// ============================================================
void ApuHardware::PulseChannel::reset() {
    enabled = false;
    timer_raw = 0;
    timer = 0;
    duty = 0;
    volume = 0;
    constant_volume = false;
    env_period = 0;
    env_loop = false;
    env_divider = 0;
    env_decay = 15;
    env_start = false;
    len_counter = 0;
    len_halt = false;
    sweep_enabled = false;
    sweep_period = 0;
    sweep_negate = false;
    sweep_shift = 0;
    sweep_divider = 0;
    sweep_reload = false;
    sweep_mute = false;
}

void ApuHardware::TriangleChannel::reset() {
    enabled = false;
    timer = 0;
    len_counter = 0;
    len_halt = false;
    linear_counter = 0;
    linear_halt = false;
    linear_reload = 0;
}

void ApuHardware::NoiseChannel::reset() {
    enabled = false;
    period = 0;
    mode = 0;
    volume = 0;
    constant_volume = false;
    env_period = 0;
    env_loop = false;
    env_divider = 0;
    env_decay = 15;
    env_start = false;
    len_counter = 0;
    len_halt = false;
}

// ============================================================
// Constructor
// ============================================================
ApuHardware::ApuHardware() {
    pulse[0].reset();
    pulse[1].reset();
    triangle.reset();
    noise.reset();
    enable_pulse1 = false;
    enable_pulse2 = false;
    enable_triangle = false;
    enable_noise = false;
    enable_dmc = false;
    frame_irq_enable = false;
}

// ============================================================
// Register write handler
// ============================================================
void ApuHardware::write(uint16_t addr, uint8_t value) {
    switch (addr) {

    // --- Pulse 1 ($4000–$4003) ---
    case 0x4000:
        pulse[0].duty = (value >> 6) & 3;
        pulse[0].len_halt = (value & 0x20) != 0;
        pulse[0].env_loop = (value & 0x20) != 0;
        pulse[0].constant_volume = (value & 0x10) != 0;
        pulse[0].env_period = value & 0x0F;
        if (pulse[0].constant_volume) {
            pulse[0].volume = value & 0x0F;
        }
        break;

    case 0x4001:
        pulse[0].sweep_enabled = (value & 0x80) != 0;
        pulse[0].sweep_period   = (value >> 4) & 7;
        pulse[0].sweep_negate   = (value & 0x08) != 0;
        pulse[0].sweep_shift    = value & 0x07;
        pulse[0].sweep_reload   = true;
        break;

    case 0x4002:
        pulse[0].timer_raw = (pulse[0].timer_raw & 0x700) | value;
        pulse[0].timer = pulse[0].timer_raw;
        break;

    case 0x4003:
        pulse[0].timer_raw = (pulse[0].timer_raw & 0xFF) | ((value & 0x07) << 8);
        pulse[0].timer = pulse[0].timer_raw;
        // Initialize length counter
        {
            int idx = (value >> 3) & 0x1F;
            pulse[0].len_counter = LENGTH_TABLE[idx];
        }
        // Start envelope
        pulse[0].env_start = true;
        // Reset sweep
        pulse[0].sweep_reload = true;
        // Update duty
        pulse[0].duty = (pulse[0].duty); // unchanged by $4003
        break;

    // --- Pulse 2 ($4004–$4007) ---
    case 0x4004:
        pulse[1].duty = (value >> 6) & 3;
        pulse[1].len_halt = (value & 0x20) != 0;
        pulse[1].env_loop = (value & 0x20) != 0;
        pulse[1].constant_volume = (value & 0x10) != 0;
        pulse[1].env_period = value & 0x0F;
        if (pulse[1].constant_volume) {
            pulse[1].volume = value & 0x0F;
        }
        break;

    case 0x4005:
        pulse[1].sweep_enabled = (value & 0x80) != 0;
        pulse[1].sweep_period   = (value >> 4) & 7;
        pulse[1].sweep_negate   = (value & 0x08) != 0;
        pulse[1].sweep_shift    = value & 0x07;
        pulse[1].sweep_reload   = true;
        break;

    case 0x4006:
        pulse[1].timer_raw = (pulse[1].timer_raw & 0x700) | value;
        pulse[1].timer = pulse[1].timer_raw;
        break;

    case 0x4007:
        pulse[1].timer_raw = (pulse[1].timer_raw & 0xFF) | ((value & 0x07) << 8);
        pulse[1].timer = pulse[1].timer_raw;
        {
            int idx = (value >> 3) & 0x1F;
            pulse[1].len_counter = LENGTH_TABLE[idx];
        }
        pulse[1].env_start = true;
        pulse[1].sweep_reload = true;
        break;

    // --- Triangle ($4008, $400A, $400B) ---
    case 0x4008:
        triangle.linear_halt = (value & 0x80) != 0;
        triangle.linear_reload = value & 0x7F;
        break;

    case 0x400A:
        triangle.timer = (triangle.timer & 0x700) | value;
        break;

    case 0x400B:
        triangle.timer = (triangle.timer & 0xFF) | ((value & 0x07) << 8);
        {
            int idx = (value >> 3) & 0x1F;
            triangle.len_counter = LENGTH_TABLE[idx];
        }
        triangle.len_halt = true; // writing $400B sets halt flag for linear counter reload
        break;

    // --- Noise ($400C, $400E, $400F) ---
    case 0x400C:
        noise.len_halt = (value & 0x20) != 0;
        noise.env_loop = (value & 0x20) != 0;
        noise.constant_volume = (value & 0x10) != 0;
        noise.env_period = value & 0x0F;
        if (noise.constant_volume) {
            noise.volume = value & 0x0F;
        }
        break;

    case 0x400E:
        noise.mode = (value & 0x80) ? 1 : 0;
        noise.period = value & 0x0F;
        break;

    case 0x400F:
        {
            int idx = (value >> 3) & 0x1F;
            noise.len_counter = LENGTH_TABLE[idx];
        }
        noise.env_start = true;
        break;

    // --- Channel enable ($4015) ---
    case 0x4015:
        enable_pulse1   = (value & 0x01) != 0;
        enable_pulse2   = (value & 0x02) != 0;
        enable_triangle = (value & 0x04) != 0;
        enable_noise    = (value & 0x08) != 0;
        enable_dmc      = (value & 0x10) != 0;
        if (!enable_pulse1)   { pulse[0].len_counter = 0; }
        if (!enable_pulse2)   { pulse[1].len_counter = 0; }
        if (!enable_triangle) { triangle.len_counter = 0; }
        if (!enable_noise)    { noise.len_counter = 0; }
        break;

    // --- Frame counter ($4017) ---
    case 0x4017:
        frame_irq_enable = (value & 0x40) ? false : true;
        // Bit 7 = 5-step mode flag (ignored for now — we always run 4-step)
        break;

    default:
        break;
    }
}

// ============================================================
// Clock one full frame (60Hz) — 2 half-frames + 4 quarter-frames
// ============================================================
void ApuHardware::clock_frame() {
    // 4-step frame sequencer (standard NTSC):
    //   Step 0: quarter-frame (envelope + linear counter)
    //   Step 1: half-frame (length counter + sweep) + quarter-frame
    //   Step 2: quarter-frame
    //   Step 3: half-frame + quarter-frame
    // Frames alternate between "quarter" and "half+quarter"

    // Approximate: 2 rounds of half+quarter, 2 rounds of quarter-only
    clock_quarter_frame();  // step 0
    clock_half_frame();     // step 1
    clock_quarter_frame();  // step 1
    clock_quarter_frame();  // step 2
    clock_half_frame();     // step 3
    clock_quarter_frame();  // step 3
}

// ============================================================
// Half-frame clock (120Hz): length counter + sweep
// ============================================================
void ApuHardware::clock_half_frame() {
    // Length counters (pulse + noise)
    clock_length_counter(pulse[0]);
    clock_length_counter(pulse[1]);

    {
        // Triangle length counter
        if (!triangle.len_halt && triangle.len_counter > 0) {
            triangle.len_counter--;
        }
    }

    {
        // Noise length counter
        if (!noise.len_halt && noise.len_counter > 0) {
            noise.len_counter--;
        }
    }

    // Sweep units (pulse only)
    clock_sweep(pulse[0], 0);
    clock_sweep(pulse[1], 1);
}

// ============================================================
// Quarter-frame clock (240Hz): envelope + linear counter
// ============================================================
void ApuHardware::clock_quarter_frame() {
    // Envelope (pulse + noise)
    clock_envelope(pulse[0]);
    clock_envelope(pulse[1]);
    clock_envelope(noise);

    // Linear counter (triangle)
    clock_linear_counter();
}

// ============================================================
// Length counter clock
// ============================================================
void ApuHardware::clock_length_counter(PulseChannel& ch) {
    if (!ch.len_halt && ch.len_counter > 0) {
        ch.len_counter--;
    }
}

// ============================================================
// Envelope clock
// ============================================================
// Template for both PulseChannel and NoiseChannel
static void clock_envelope_impl(
    int& volume, bool constant_volume,
    int env_period, bool env_loop,
    int& env_divider, int& env_decay,
    bool& env_start)
{
    if (env_start) {
        env_start = false;
        env_decay = 15;
        env_divider = env_period;
        return;
    }

    if (env_divider > 0) {
        env_divider--;
        return;
    }

    // Divider reached 0 — decay one step
    env_divider = env_period;

    if (env_decay > 0) {
        env_decay--;
    } else if (env_loop) {
        env_decay = 15;  // restart decay
    }

    if (!constant_volume) {
        volume = env_decay;
    }
}

void ApuHardware::clock_envelope(PulseChannel& ch) {
    clock_envelope_impl(
        ch.volume, ch.constant_volume,
        ch.env_period, ch.env_loop,
        ch.env_divider, ch.env_decay,
        ch.env_start);
}

void ApuHardware::clock_envelope(NoiseChannel& ch) {
    clock_envelope_impl(
        ch.volume, ch.constant_volume,
        ch.env_period, ch.env_loop,
        ch.env_divider, ch.env_decay,
        ch.env_start);
}

// ============================================================
// Sweep clock (pulse only)
// ============================================================
void ApuHardware::clock_sweep(PulseChannel& ch, int /*ch_index*/) {
    if (ch.sweep_mute) return;

    // Handle reload
    if (ch.sweep_reload) {
        ch.sweep_divider = ch.sweep_period;
        ch.sweep_reload = false;
        return;
    }

    if (ch.sweep_divider > 0) {
        ch.sweep_divider--;
        return;
    }

    // Divider reached 0 — update timer
    ch.sweep_divider = ch.sweep_period;

    if (!ch.sweep_enabled || ch.sweep_shift == 0) return;

    // Calculate target timer
    int delta = ch.timer_raw >> ch.sweep_shift;
    int target;
    if (ch.sweep_negate) {
        // Pulse 2 uses one's complement negate (slightly different)
        target = ch.timer_raw - delta - 1;
    } else {
        target = ch.timer_raw + delta;
    }

    // Check for overflow (> 11-bit)
    if (target > 0x7FF) {
        ch.sweep_mute = true;
        return;
    }

    if (target < 0) {
        ch.sweep_mute = true;
        return;
    }

    // Update both raw and current timer
    ch.timer_raw = target;
    ch.timer = target;

    // Recalculate overflow (second iteration mutes if still > $7FF)
    {
        int delta2 = ch.timer_raw >> ch.sweep_shift;
        int target2;
        if (ch.sweep_negate) {
            target2 = ch.timer_raw - delta2 - 1;
        } else {
            target2 = ch.timer_raw + delta2;
        }
        if (target2 > 0x7FF) {
            ch.sweep_mute = true;
        }
    }
}

// ============================================================
// Linear counter clock (triangle)
// ============================================================
void ApuHardware::clock_linear_counter() {
    // $400B write sets "reload flag" (len_halt=true)
    // On next quarter-frame: reload linear_counter from linear_reload
    if (triangle.len_halt) {
        triangle.linear_counter = triangle.linear_reload;
        triangle.len_halt = false;  // Clear reload flag after use
    } else if (!triangle.linear_halt) {
        // If not halted by $4008 bit7, decrement
        if (triangle.linear_counter > 0) {
            triangle.linear_counter--;
        }
    }
    // If linear_halt ($4008 bit7) is set: counter stays at reload value (don't decrement)
}

// ============================================================
// Gating checks (VirtuaNES APU_INTERNAL::GetFreq conditions)
// ============================================================

bool ApuHardware::is_gated_pulse(int ch_idx) const {
    const PulseChannel& ch = pulse[ch_idx];
    bool en = (ch_idx == 0) ? enable_pulse1 : enable_pulse2;

    // 1. Channel not enabled ($4015)
    if (!en) return true;

    // 2. Length counter expired (★ most critical)
    if (ch.len_counter <= 0) return true;

    // 3. Frequency below audible threshold (timer < 8)
    if (ch.timer < 8) return true;

    // 4. Sweep pushed frequency out of range
    if (ch.sweep_mute) return true;

    // 5. Volume is zero (post-envelope)
    if (ch.volume <= 0) return true;

    return false;
}

bool ApuHardware::is_gated_triangle() const {
    // 1. Channel not enabled
    if (!enable_triangle) return true;

    // 2. Length counter expired
    if (triangle.len_counter <= 0) return true;

    // 3. Linear counter expired
    if (triangle.linear_counter <= 0) return true;

    // 4. Frequency below threshold
    if (triangle.timer < 2) return true; // triangle min even lower than pulse

    // Triangle doesn't have volume control (always full volume in APU sense)
    return false;
}

bool ApuHardware::is_gated_noise() const {
    // 1. Channel not enabled
    if (!enable_noise) return true;

    // 2. Length counter expired
    if (noise.len_counter <= 0) return true;

    // 3. Volume is zero
    if (noise.volume <= 0) return true;

    // Noise always has "frequency" (period ≥ 0)
    return false;
}

// ============================================================
// Public state query interface
// ============================================================

double ApuHardware::get_freq(int ch) const {
    switch (ch) {
    case 0: {
        if (is_gated_pulse(0)) return 0.0;
        return CPU_CLOCK / (16.0 * (pulse[0].timer + 1));
    }
    case 1: {
        if (is_gated_pulse(1)) return 0.0;
        return CPU_CLOCK / (16.0 * (pulse[1].timer + 1));
    }
    case 2: {
        if (is_gated_triangle()) return 0.0;
        // NES standard: freq = cpu_clock / (32 * (timer + 1))
        return CPU_CLOCK / (32.0 * (triangle.timer + 1));
    }
    case 3: {
        // Noise: return non-zero "presence" indicator for drum hits
        // Actual frequency is determined by noise period, not a single pitch
        if (is_gated_noise()) return 0.0;
        return 1.0; // "sounding" indicator
    }
    default:
        return 0.0;
    }
}

int ApuHardware::get_volume(int ch) const {
    switch (ch) {
    case 0: return is_gated_pulse(0)    ? 0 : pulse[0].volume;
    case 1: return is_gated_pulse(1)    ? 0 : pulse[1].volume;
    case 2: return is_gated_triangle()  ? 0 : 15; // triangle is always full volume
    case 3: return is_gated_noise()     ? 0 : noise.volume;
    default: return 0;
    }
}

int ApuHardware::get_timer(int ch) const {
    switch (ch) {
    case 0: return pulse[0].timer;
    case 1: return pulse[1].timer;
    case 2: return triangle.timer;
    case 3: return noise.period;
    default: return 0;
    }
}

int ApuHardware::get_midi_note(int ch) const {
    double freq = get_freq(ch);
    if (freq < 1.0) return -1;
    return freq_to_midi(freq);
}

bool ApuHardware::get_channel_state(int ch, double& freq, int& volume) const {
    freq = get_freq(ch);
    volume = get_volume(ch);
    return freq > 0.0;
}

// ============================================================
// Freq ↔ MIDI conversion (VirtuaNES Freq2KeyTbl equivalent)
// ============================================================

int ApuHardware::freq_to_midi(double freq) {
    if (freq < 8.0) return -1;
    // A4 = 440Hz = MIDI 69
    int midi = (int)(12.0 * log(freq / 440.0) / log(2.0) + 69.0 + 0.5);
    if (midi < 0) midi = 0;
    if (midi > 127) midi = 127;
    return midi;
}

double ApuHardware::timer_to_freq(int timer, int ch) {
    if (ch == 2) {
        // NES standard: triangle freq = cpu_clock / (32 * (timer + 1))
        return CPU_CLOCK / (32.0 * (timer + 1));
    } else {
        // NES standard: pulse freq = cpu_clock / (16 * (timer + 1))
        return CPU_CLOCK / (16.0 * (timer + 1));
    }
}

// ============================================================
// Debug
// ============================================================
void ApuHardware::print_state() const {
    printf("APU Hardware State:\n");
    for (int i = 0; i < 2; i++) {
        const PulseChannel& ch = pulse[i];
        bool en = (i == 0) ? enable_pulse1 : enable_pulse2;
        bool gated = is_gated_pulse(i);
        printf("  P%d: en=%d t=$%03X len=%d/%d vol=%d duty=%d sw_en=%d sw_shift=%d sw_mute=%d gated=%d\n",
               i+1, en, ch.timer,
               ch.len_counter, ch.len_counter > 0 ? 1 : 0,
               ch.volume, ch.duty,
               ch.sweep_enabled, ch.sweep_shift, ch.sweep_mute,
               gated);
    }
    printf("  TRI: en=%d t=$%03X len=%d lin=%d gated=%d\n",
           enable_triangle, triangle.timer,
           triangle.len_counter, triangle.linear_counter,
           is_gated_triangle());
    printf("  NOI: en=%d per=%d mode=%d len=%d vol=%d gated=%d\n",
           enable_noise, noise.period, noise.mode,
           noise.len_counter, noise.volume,
           is_gated_noise());
}
