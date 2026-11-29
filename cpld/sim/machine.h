#pragma once

#include "Vsizif.h"
#include "verilated.h"
#if VM_TRACE
#include "verilated_vcd_c.h"
#endif
#include "memory.h"
#include "peripherals.h"
#include "sdcard.h"
#include "audio.h"

#include <array>
#include <functional>
#include <memory>
#include <queue>

struct Options {
    std::filesystem::path rom;
    std::filesystem::path keys;
    std::filesystem::path screenshot;
    std::filesystem::path dump_ram;
    std::filesystem::path trace;
    std::filesystem::path sd_image;
    std::filesystem::path flash_state;
    std::filesystem::path audio_wav;
    std::filesystem::path timing_report;
    std::filesystem::path state_root;

    uint64_t frames = 0;
    uint64_t trace_start = 0;
    uint64_t trace_frames = 1;
    unsigned scale = 2;
    unsigned cpu_grade = 20;
    unsigned sram_grade = 55;
    unsigned flash_grade = 70;
    unsigned rom_set = 0;

    bool headless = false;
    bool unlimited = false;
    bool pattern = false;
    bool cmos = true;
    bool ps2 = false;
    bool joystick = true;
    bool sd_readonly = false;
    bool no_flash_state = false;
    bool mute = false;
    bool strict = false;
};

class Machine {
public:
    static constexpr unsigned Width = 352;
    static constexpr unsigned Height = 288;
    explicit Machine(const Options& options);
    ~Machine();
    VerilatedContext context;
    Vsizif model;
    TimingMonitor monitor;
    CpuTiming cpu_timing;
    Memory ram;
    Memory flash;
    Ps2Keyboard ps2;
    SegaPort sega;
    SdCard sd;
    Audio audio;
    std::vector<uint32_t> pixels;
    uint64_t frame = 0;
    void advance_frame(const std::function<bool()>& poll = {});
    // Input setters settle immediately. The scheduler relies on this when
    // skipping a redundant pre-clock evaluation; do not write model inputs directly.
    void reset();
    void set_keys(const uint8_t rows[8],
        bool magic,
        uint16_t joystick,
        const std::vector<uint8_t>& ps2_bytes);
    void save_outputs();
    void finish();

    Time now() const {
        return context.time();
    }

private:
    Options options;
#if VM_TRACE
    std::unique_ptr<VerilatedVcdC> trace;
    bool tracing = false;
    bool trace_closed = false;
#endif
    bool finished = false;

    struct PinEvent {
        Time time;
        CpuPin pin;
        unsigned value;
        uint64_t order;

        bool operator<(const PinEvent& other) const {
            return time != other.time ? time > other.time : order > other.order;
        }
    };

    std::priority_queue<PinEvent> pins;
    std::array<unsigned, 8> raw{};
    std::array<uint64_t, 8> applied_order{};
    uint64_t pin_order = 0;
    unsigned delayed_data = CpuDataHighZ;
    Time master_at = 0;
    Time master_fraction = 0;
    Time reset_release = Never;
    Time clock_rise = 0;
    Time clock_fall = 0;
    Time data_changed = 0;
    Time int_changed = 0;
    Time reset_changed = 0;
    Time nmi_fall = 0;
    CpuResetPulse reset_pulse;
    bool previous_int = true;
    bool previous_reset = false;
    bool previous_nmi = true;
    bool last_ram_latch = false;
    bool last_up_latch = false;
    unsigned previous_x = 0;
    unsigned previous_y = 0;

    void step();
    void settle();
    void schedule_pins();
    void apply_pin(CpuPin pin, unsigned value);
    void sample_video();
    void pattern();
    void control_trace();
};
