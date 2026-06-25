#ifndef NSF_BUS_H
#define NSF_BUS_H

#include <cstdint>
#include <vector>
#include <string>
#include <functional>

// ============================================================
// APU Register Write Event (raw trace)
// ============================================================

struct ApuWriteEvent {
    int      frame;        // Which frame (play() call) this occurred in
    int      cycle;        // CPU cycle within the frame
    uint16_t address;      // APU register address ($4000–$4017)
    uint8_t  value;        // Value written
    uint8_t  prev_value;   // Previous register value (for change detection)
};

// ============================================================
// Musical Event (interpreted from APU writes)
// ============================================================

enum class MusicEventType {
    NOTE_ON,        // A note starts playing
    NOTE_OFF,       // A note stops
    VOLUME_CHANGE,  // Volume/envelope changed
    DUTY_CHANGE,    // Duty cycle changed
    SWEEP_CHANGE,   // Sweep parameters changed
    CHANNEL_MUTE,   // Channel disabled via $4015
    DMC_TRIGGER,    // DMC sample triggered
    NOISE_EVENT,    // Noise channel configuration
    FRAME_END,      // End of a play() call (frame boundary)
};

enum class ChannelType {
    PULSE_1,
    PULSE_2,
    TRIANGLE,
    NOISE,
    DMC,
};

struct MusicEvent {
    MusicEventType type;
    ChannelType    channel;
    int            frame;         // Frame number
    int            cycle;         // CPU cycle within frame
    double         time_ms;       // Absolute time in ms

    // Note-specific
    double         frequency;     // Hz (0 for noise/DMC)
    int            midi_note;     // MIDI note number (-1 if none)
    int            timer;         // Raw 11-bit timer value
    int            length_index;  // Length counter index (0-31)

    // Volume
    int            volume;        // 0–15 (or 0–127 for DMC)
    bool           constant_volume;
    int            envelope_period;

    // Duty
    int            duty;          // 0–3 (pulse only)

    // Sweep
    bool           sweep_enabled;
    int            sweep_period;
    bool           sweep_negative;
    int            sweep_shift;

    // Noise
    int            noise_period;  // Period index 0–15
    int            noise_mode;    // 0=long, 1=short

    // DMC
    int            dmc_rate;
    int            dmc_sample_addr;
    int            dmc_sample_len;
    bool           dmc_loop;

    // Raw register value
    uint16_t       register_addr;
    uint8_t        register_value;
};

// ============================================================
// NSF Bus — Memory bus with APU write tracing
// ============================================================

class NsfBus {
public:
    // Callback for APU writes (called every time CPU writes to $4000–$4017)
    using ApuWriteCallback = std::function<void(const ApuWriteEvent&)>;

    NsfBus();

    // Load NSF ROM data into bus
    void load_nsf(const uint8_t* rom_data, size_t rom_size, uint16_t load_addr);
    void set_bankswitch_init(const uint8_t banks[8]);

    // CPU bus interface
    uint8_t read(uint16_t addr);
    void    write(uint16_t addr, uint8_t data);

    // Tracing control
    void set_apu_callback(ApuWriteCallback cb) { apu_cb = std::move(cb); }
    void begin_frame(int frame_num);
    void end_frame();

    // Access trace data
    const std::vector<ApuWriteEvent>& trace() const { return apu_trace; }

    // Debug
    static void set_debug(bool on);

private:
    // RAM (2KB, mirrored to $0000–$1FFF)
    uint8_t ram[0x800];

    // ROM (load_addr to $FFFF)
    std::vector<uint8_t> rom;
    uint16_t load_addr;
    int max_bank;  // Number of 4KB banks

    // Bankswitch: 8 registers, each selects a 4KB bank for a CPU window
    // bank_reg[0] → $8000-$8FFF, bank_reg[1] → $9000-$9FFF, ..., bank_reg[7] → $F000-$FFFF
    // Default: bank_reg[i] = i (linear mapping)
    uint8_t bank_reg[8];

    // APU register shadow (current values)
    uint8_t apu_reg[0x18]; // $4000–$4017

    // Tracing
    ApuWriteCallback apu_cb;
    std::vector<ApuWriteEvent> apu_trace;
    int current_frame;
    int current_cycle;
};

// ============================================================
// APU State Tracker — Converts raw writes into music events
// ============================================================

class ApuStateTracker {
public:
    ApuStateTracker();

    // Process a raw APU write event, returns any generated music events
    std::vector<MusicEvent> process_write(const ApuWriteEvent& ev, int frame_rate_hz = 60);

    // Called at each frame boundary to detect channel timeouts
    std::vector<MusicEvent> process_frame_boundary(int frame, int frame_rate_hz = 60);

    // Get current channel state (for debugging)
    void print_state() const;

private:
    // Per-channel state
    struct PulseState {
        bool active = false;
        int  timer = 0;
        int  length_index = 0;
        int  duty = 0;
        int  volume = 0;
        bool constant_volume = false;
        int  envelope_period = 0;
        bool sweep_enabled = false;
        int  sweep_period = 0;
        bool sweep_negative = false;
        int  sweep_shift = 0;
        int  frames_active = 0;
        int  last_midi_note = -1;  // dedup: only emit NOTE_ON on change
    };

    struct TriangleState {
        bool active = false;
        int  timer = 0;
        int  length_index = 0;
        int  linear_counter = 0;
        bool length_halt = false;
        int  frames_active = 0;
        int  last_midi_note = -1;
    };

    struct NoiseState {
        bool active = false;
        int  period = 0;
        int  mode = 0;
        int  length_index = 0;
        int  volume = 0;
        bool constant_volume = false;
        int  envelope_period = 0;
        int  frames_active = 0;
        int  last_period = -1;
        int  last_mode = -1;
    };

    struct DmcState {
        bool active = false;
        int  rate = 0;
        int  sample_addr = 0;
        int  sample_len = 0;
        bool loop = false;
        int  direct_load = 0;
    };

    PulseState     pulse[2];
    TriangleState  triangle;
    NoiseState     noise;
    DmcState       dmc;

    // Helper to detect changes
    static bool timer_changed(const ApuWriteEvent& ev, int& prev_timer_low);
    double timer_to_freq(int timer, int divisor = 16) const;
    int    freq_to_midi(double freq) const;
};

#endif // NSF_BUS_H
