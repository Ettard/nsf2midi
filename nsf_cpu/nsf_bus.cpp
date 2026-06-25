#include "nsf_bus.h"
#include <cmath>
#include <cstdio>
#include <cstring>

// ============================================================
// NSF Bus Implementation
// ============================================================

NsfBus::NsfBus() {
    memset(ram, 0, sizeof(ram));
    memset(apu_reg, 0, sizeof(apu_reg));
    load_addr = 0;
    max_bank = 0;
    current_frame = 0;
    current_cycle = 0;
    // Default: linear mapping (bank_reg[i] = i)
    for (int i = 0; i < 8; i++) bank_reg[i] = (uint8_t)i;
}

void NsfBus::load_nsf(const uint8_t* rom_data, size_t rom_size, uint16_t load_addr_) {
    load_addr = load_addr_;
    // Fill ROM area starting at load_addr
    size_t map_size = 0x10000 - load_addr;
    rom.assign(map_size, 0x00);
    size_t copy_size = rom_size < map_size ? rom_size : map_size;
    memcpy(rom.data(), rom_data, copy_size);

    // Calculate max banks (4KB each)
    max_bank = (int)rom.size() / 0x1000;
    if (max_bank < 1) max_bank = 1;
    if (max_bank > 256) max_bank = 256;

    // Default: linear bank mapping
    for (int i = 0; i < 8; i++) bank_reg[i] = (uint8_t)(i % max_bank);
}

void NsfBus::set_bankswitch_init(const uint8_t banks[8]) {
    // Only override linear mapping if the NSF provides explicit bank values
    bool has_custom_banks = false;
    for (int i = 0; i < 8; i++) {
        if (banks[i] != 0 || (i >= max_bank && banks[i] != i)) {
            has_custom_banks = true;
            break;
        }
    }
    if (has_custom_banks) {
        memcpy(bank_reg, banks, 8);
    }
}

uint8_t NsfBus::read(uint16_t addr) {
    // RAM: $0000–$1FFF (2KB mirrored)
    if (addr < 0x2000) {
        return ram[addr & 0x07FF];
    }
    // PPU registers: $2000–$3FFF — NSF doesn't use, return 0
    if (addr < 0x4000) {
        return 0x00;
    }
    // APU registers: $4000–$4015 (mostly write-only, $4015 is readable)
    if (addr == 0x4015) {
        return apu_reg[0x15];
    }
    if (addr <= 0x4017) {
        return apu_reg[addr - 0x4000];
    }
    // Bankswitch area: $5FF8–$5FFF
    if (addr >= 0x5FF8 && addr <= 0x5FFF) {
        return bank_reg[addr - 0x5FF8];
    }
    // ROM: $8000–$FFFF with bankswitching
    // Each 4KB window has its own bank register
    // bank_reg[0..7] map to $8000-$8FFF, $9000-$9FFF, ..., $F000-$FFFF
    if (addr >= 0x8000) {
        int window = (addr - 0x8000) / 0x1000;  // 0..7
        int bank = bank_reg[window] & (max_bank - 1);
        if (max_bank < 1) bank = 0;

        int window_offset = (addr - 0x8000) & 0x0FFF;  // offset within 4KB window
        int rom_offset = (bank * 0x1000) + window_offset;
        if (rom_offset >= 0 && rom_offset < (int)rom.size())
            return rom[rom_offset];
        return 0x00;
    }
    // WRAM: $6000–$7FFF (optional, return 0 if not used)
    if (addr >= 0x6000 && addr < load_addr) {
        return 0x00;
    }
    // Unmapped
    return 0x00;
}

static bool debug_trace = false;
static int debug_max = 200;

void NsfBus::set_debug(bool on) { debug_trace = on; }

void NsfBus::write(uint16_t addr, uint8_t data) {
    current_cycle++;

    if (debug_trace && current_cycle <= debug_max) {
        printf("  [W] $%04X ← $%02X (f=%d c=%d)\n",
               addr, data, current_frame, current_cycle);
    }

    // RAM: $0000–$1FFF
    if (addr < 0x2000) {
        ram[addr & 0x07FF] = data;
        return;
    }
    // PPU registers: $2000–$3FFF — mostly ignored in NSF
    if (addr < 0x4000) {
        return;
    }
    // APU registers: $4000–$4017
    if (addr >= 0x4000 && addr <= 0x4017) {
        uint8_t reg_idx = addr - 0x4000;
        uint8_t prev = apu_reg[reg_idx];
        apu_reg[reg_idx] = data;

        // Trace the write
        ApuWriteEvent ev;
        ev.frame = current_frame;
        ev.cycle = current_cycle;
        ev.address = addr;
        ev.value = data;
        ev.prev_value = prev;

        apu_trace.push_back(ev);

        if (apu_cb) {
            apu_cb(ev);
        }
        return;
    }
    // Bankswitch registers: $5FF8–$5FFF
    if (addr >= 0x5FF8 && addr <= 0x5FFF) {
        bank_reg[addr - 0x5FF8] = data;
        return;
    }
    // ROM area ($8000–$FFFF): bankswitch by writing to ROM addresses
    // Each address maps to a bank register via its 4KB window
    if (addr >= 0x8000) {
        int window = (addr - 0x8000) / 0x1000;  // 0..7
        bank_reg[window] = data;
        if (debug_trace) {
            printf("  [BANK] $%04X ← $%02X → bank[%d]=%d (max=%d)\n",
                   addr, data, window, data, max_bank - 1);
        }
        return;
    }
    // Other areas (WRAM $6000–$7FFF) — read-only unless mapped, ignore
}

void NsfBus::begin_frame(int frame_num) {
    current_frame = frame_num;
    current_cycle = 0;
}

void NsfBus::end_frame() {
    // Nothing special to do
}

// ============================================================
// APU State Tracker Implementation
//
// ** 已归档 ** — 寄存器追踪方案已被证明不可行（见 converter/nsf2midi.cpp
//    头部的详细分析）。此代码保留作为参考。
// ============================================================

ApuStateTracker::ApuStateTracker() {
    pulse[0] = PulseState{};
    pulse[1] = PulseState{};
    triangle = TriangleState{};
    noise = NoiseState{};
    dmc = DmcState{};
}

// CPU frequency (NTSC) = 1.789773 MHz
static const double CPU_FREQ = 1789773.0;

double ApuStateTracker::timer_to_freq(int timer, int divisor) const {
    if (timer <= 0) return 0;
    return CPU_FREQ / (divisor * (timer + 1));
}

int ApuStateTracker::freq_to_midi(double freq) const {
    if (freq <= 0) return -1;
    // MIDI note 69 = A4 = 440 Hz
    double midi = 12.0 * log2(freq / 440.0) + 69.0;
    return (int)round(midi);
}

std::vector<MusicEvent> ApuStateTracker::process_write(const ApuWriteEvent& ev, int frame_rate_hz) {
    std::vector<MusicEvent> events;
    double time_ms = ev.frame * (1000.0 / frame_rate_hz) + ev.cycle * (1000.0 / CPU_FREQ);

    uint16_t addr = ev.address;
    uint8_t val = ev.value;

    auto make_event = [&](MusicEventType t, ChannelType ch) -> MusicEvent {
        MusicEvent me;
        me.type = t;
        me.channel = ch;
        me.frame = ev.frame;
        me.cycle = ev.cycle;
        me.time_ms = time_ms;
        me.frequency = 0;
        me.midi_note = -1;
        me.timer = 0;
        me.length_index = 0;
        me.volume = 0;
        me.constant_volume = false;
        me.envelope_period = 0;
        me.duty = 0;
        me.sweep_enabled = false;
        me.sweep_period = 0;
        me.sweep_negative = false;
        me.sweep_shift = 0;
        me.noise_period = 0;
        me.noise_mode = 0;
        me.dmc_rate = 0;
        me.dmc_sample_addr = 0;
        me.dmc_sample_len = 0;
        me.dmc_loop = false;
        me.register_addr = addr;
        me.register_value = val;
        return me;
    };

    // ============================================================
    // Pulse 1 ($4000–$4003) & Pulse 2 ($4004–$4007)
    // ============================================================
    auto handle_pulse = [&](int ch, uint16_t base) {
        PulseState& ps = pulse[ch];
        ChannelType ct = (ch == 0) ? ChannelType::PULSE_1 : ChannelType::PULSE_2;
        int reg = addr - base;

        switch (reg) {
        case 0: { // Duty / Volume / Envelope
            int new_duty = (val >> 6) & 3;
            bool new_const = (val >> 4) & 1;
            int new_vol = val & 0x0F;
            int new_env = val & 0x0F;

            if (new_duty != ps.duty) {
                auto me = make_event(MusicEventType::DUTY_CHANGE, ct);
                me.duty = new_duty;
                events.push_back(me);
            }

            if (new_const != ps.constant_volume || new_vol != ps.volume || new_env != ps.envelope_period) {
                auto me = make_event(MusicEventType::VOLUME_CHANGE, ct);
                me.volume = new_vol;
                me.constant_volume = new_const;
                me.envelope_period = new_env;
                events.push_back(me);
            }

            ps.duty = new_duty;
            ps.constant_volume = new_const;
            ps.volume = new_vol;
            ps.envelope_period = new_env;
            break;
        }
        case 1: { // Sweep
            ps.sweep_enabled = (val >> 7) & 1;
            ps.sweep_period  = (val >> 4) & 7;
            ps.sweep_negative = (val >> 3) & 1;
            ps.sweep_shift   = val & 7;

            if (ps.sweep_enabled) {
                auto me = make_event(MusicEventType::SWEEP_CHANGE, ct);
                me.sweep_enabled = true;
                me.sweep_period = ps.sweep_period;
                me.sweep_negative = ps.sweep_negative;
                me.sweep_shift = ps.sweep_shift;
                events.push_back(me);
            }
            break;
        }
        case 2: { // Timer Low
            ps.timer = (ps.timer & 0x700) | val;
            break;
        }
        case 3: { // Timer High + Length
            ps.timer = (ps.timer & 0xFF) | ((val & 7) << 8);
            ps.length_index = (val >> 3) & 0x1F;

            if (ps.timer >= 8 && ps.timer <= 0x7FF) {
                int midi = freq_to_midi(timer_to_freq(ps.timer, 16));
                // Only emit NOTE_ON when pitch actually changes
                if (midi != ps.last_midi_note) {
                    // End previous note if active
                    if (ps.active && ps.last_midi_note >= 0) {
                        auto off = make_event(MusicEventType::NOTE_OFF, ct);
                        off.midi_note = ps.last_midi_note;
                        events.push_back(off);
                    }
                    auto me = make_event(MusicEventType::NOTE_ON, ct);
                    me.frequency = timer_to_freq(ps.timer, 16);
                    me.midi_note = midi;
                    me.timer = ps.timer;
                    me.length_index = ps.length_index;
                    me.volume = ps.volume;
                    me.duty = ps.duty;
                    me.constant_volume = ps.constant_volume;
                    events.push_back(me);
                    ps.active = true;
                    ps.frames_active = 0;
                    ps.last_midi_note = midi;
                }
            }
            break;
        }
        }
    };

    if (addr >= 0x4000 && addr <= 0x4003)
        handle_pulse(0, 0x4000);
    else if (addr >= 0x4004 && addr <= 0x4007)
        handle_pulse(1, 0x4004);

    // ============================================================
    // Triangle ($4008–$400B)
    // ============================================================
    if (addr >= 0x4008 && addr <= 0x400B) {
        int reg = addr - 0x4008;
        switch (reg) {
        case 0: // Linear Counter
            triangle.linear_counter = val & 0x7F;
            triangle.length_halt = (val >> 7) & 1;
            break;
        case 2: // Timer Low
            triangle.timer = (triangle.timer & 0x700) | val;
            break;
        case 3: { // Timer High + Length
            triangle.timer = (triangle.timer & 0xFF) | ((val & 7) << 8);
            triangle.length_index = (val >> 3) & 0x1F;

            if (triangle.timer >= 4 && triangle.timer <= 0x7FF) {
                int midi = freq_to_midi(timer_to_freq(triangle.timer, 32));
                if (midi != triangle.last_midi_note) {
                    if (triangle.active && triangle.last_midi_note >= 0) {
                        auto off = make_event(MusicEventType::NOTE_OFF, ChannelType::TRIANGLE);
                        off.midi_note = triangle.last_midi_note;
                        events.push_back(off);
                    }
                    auto me = make_event(MusicEventType::NOTE_ON, ChannelType::TRIANGLE);
                    me.frequency = timer_to_freq(triangle.timer, 32);
                    me.midi_note = midi;
                    me.timer = triangle.timer;
                    me.length_index = triangle.length_index;
                    events.push_back(me);
                    triangle.active = true;
                    triangle.frames_active = 0;
                    triangle.last_midi_note = midi;
                }
            }
            break;
        }
        case 1: // Unused
            break;
        }
    }

    // ============================================================
    // Noise ($400C–$400F)
    // ============================================================
    if (addr >= 0x400C && addr <= 0x400F) {
        int reg = addr - 0x400C;
        switch (reg) {
        case 0: // Volume / Envelope
            noise.constant_volume = (val >> 4) & 1;
            noise.volume = val & 0x0F;
            noise.envelope_period = val & 0x0F;
            {
                auto me = make_event(MusicEventType::VOLUME_CHANGE, ChannelType::NOISE);
                me.volume = noise.volume;
                me.constant_volume = noise.constant_volume;
                me.envelope_period = noise.envelope_period;
                events.push_back(me);
            }
            break;
        case 2: // Period / Mode
            noise.period = val & 0x0F;
            noise.mode = (val >> 7) & 1;
            {
                auto me = make_event(MusicEventType::NOISE_EVENT, ChannelType::NOISE);
                me.noise_period = noise.period;
                me.noise_mode = noise.mode;
                events.push_back(me);
            }
            break;
        case 3: // Length Counter
            noise.length_index = (val >> 3) & 0x1F;
            {
                // Only emit NOTE_ON when period or mode changes
                if (noise.period != noise.last_period || noise.mode != noise.last_mode) {
                    if (noise.active) {
                        auto off = make_event(MusicEventType::NOTE_OFF, ChannelType::NOISE);
                        events.push_back(off);
                    }
                    auto me = make_event(MusicEventType::NOTE_ON, ChannelType::NOISE);
                    me.length_index = noise.length_index;
                    me.noise_period = noise.period;
                    me.noise_mode = noise.mode;
                    me.volume = noise.volume;
                    events.push_back(me);
                    noise.active = true;
                    noise.frames_active = 0;
                    noise.last_period = noise.period;
                    noise.last_mode = noise.mode;
                }
            }
            break;
        case 1: // Unused
            break;
        }
    }

    // ============================================================
    // DMC ($4010–$4013)
    // ============================================================
    if (addr >= 0x4010 && addr <= 0x4013) {
        int reg = addr - 0x4010;
        switch (reg) {
        case 0: // Rate / Loop / IRQ
            dmc.rate = val & 0x0F;
            dmc.loop = (val >> 6) & 1;
            break;
        case 1: // Direct Load
            dmc.direct_load = val & 0x7F;
            {
                auto me = make_event(MusicEventType::VOLUME_CHANGE, ChannelType::DMC);
                me.volume = dmc.direct_load;
                events.push_back(me);
            }
            break;
        case 2: // Sample Address
            dmc.sample_addr = 0xC000 + (val << 6);
            break;
        case 3: { // Sample Length
            dmc.sample_len = (val << 4) + 1;
            auto me = make_event(MusicEventType::DMC_TRIGGER, ChannelType::DMC);
            me.dmc_rate = dmc.rate;
            me.dmc_sample_addr = dmc.sample_addr;
            me.dmc_sample_len = dmc.sample_len;
            me.dmc_loop = dmc.loop;
            events.push_back(me);
            dmc.active = true;
            break;
        }
        }
    }

    // ============================================================
    // APU Status ($4015) — Channel enable/disable
    // ============================================================
    if (addr == 0x4015) {
        // Check which channels were enabled/disabled
        for (int ch = 0; ch < 4; ch++) {
            bool was_enabled = (ev.prev_value >> ch) & 1;
            bool now_enabled = (val >> ch) & 1;
            ChannelType ct;
            switch (ch) {
                case 0: ct = ChannelType::PULSE_1; break;
                case 1: ct = ChannelType::PULSE_2; break;
                case 2: ct = ChannelType::TRIANGLE; break;
                case 3: ct = ChannelType::NOISE; break;
                default: continue;
            }
            if (was_enabled && !now_enabled) {
                auto me = make_event(MusicEventType::NOTE_OFF, ct);
                events.push_back(me);
                if (ch == 0) pulse[0].active = false;
                if (ch == 1) pulse[1].active = false;
                if (ch == 2) triangle.active = false;
                if (ch == 3) noise.active = false;
            }
        }
        // DMC
        bool dmc_was = (ev.prev_value >> 4) & 1;
        bool dmc_now = (val >> 4) & 1;
        if (dmc_was && !dmc_now) {
            auto me = make_event(MusicEventType::NOTE_OFF, ChannelType::DMC);
            events.push_back(me);
            dmc.active = false;
        }
    }

    return events;
}

std::vector<MusicEvent> ApuStateTracker::process_frame_boundary(int frame, int frame_rate_hz) {
    std::vector<MusicEvent> events;
    double time_ms = frame * (1000.0 / frame_rate_hz);

    auto make_event = [&](MusicEventType t, ChannelType ch) -> MusicEvent {
        MusicEvent me;
        me.type = t;
        me.channel = ch;
        me.frame = frame;
        me.cycle = 0;
        me.time_ms = time_ms;
        me.frequency = 0;
        me.midi_note = -1;
        me.timer = 0;
        me.length_index = 0;
        me.volume = 0;
        me.constant_volume = false;
        me.duty = 0;
        return me;
    };

    // Track frame count for active channels
    if (pulse[0].active) pulse[0].frames_active++;
    if (pulse[1].active) pulse[1].frames_active++;
    if (triangle.active) triangle.frames_active++;
    if (noise.active) noise.frames_active++;

    auto me = make_event(MusicEventType::FRAME_END, ChannelType::PULSE_1);
    events.push_back(me);

    return events;
}

void ApuStateTracker::print_state() const {
    printf("=== APU State ===\n");
    for (int i = 0; i < 2; i++) {
        printf("Pulse %d: active=%d timer=%d duty=%d vol=%d const=%d len=%d sweep=%d\n",
               i+1, pulse[i].active, pulse[i].timer, pulse[i].duty,
               pulse[i].volume, pulse[i].constant_volume,
               pulse[i].length_index, pulse[i].sweep_enabled);
    }
    printf("Triangle: active=%d timer=%d len=%d linear=%d halt=%d\n",
           triangle.active, triangle.timer, triangle.length_index,
           triangle.linear_counter, triangle.length_halt);
    printf("Noise: active=%d period=%d mode=%d len=%d vol=%d\n",
           noise.active, noise.period, noise.mode,
           noise.length_index, noise.volume);
    printf("DMC: active=%d rate=%d addr=$%04X len=%d loop=%d\n",
           dmc.active, dmc.rate, dmc.sample_addr,
           dmc.sample_len, dmc.loop);
}
