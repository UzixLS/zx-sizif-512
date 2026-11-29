#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

using Time = uint64_t;
constexpr Time Never = UINT64_MAX / 2;

constexpr Time ns(uint64_t value) {
    return value * 1000;
}

struct MemoryTiming {
    unsigned grade;
    bool flash;
    // Read access and output enable/disable delays, in picoseconds.
    Time access;
    Time ce;
    Time oe;
    Time hold;
    Time low_z;
    Time high_z;
    Time write_z;
    Time ce_low_z;
    Time write_low_z;
    Time id_access;

    // External read/write cycle requirements, in picoseconds.
    Time cycle;
    Time write_cycle;
    Time write_pulse;
    Time write_high;
    Time address_setup;
    Time address_valid;
    Time address_hold;
    Time data_setup;
    Time data_hold;
    Time ce_write;
    Time oe_setup;
    Time oe_hold;
    std::map<std::string, Time> parameters() const;
    static MemoryTiming make(bool flash, unsigned grade);

    bool synthetic() const {
        return grade > 70;
    }

    std::string name() const;
};

enum class CpuPin { Address, Data, Rd, Wr, Mreq, Iorq, M1, Rfsh };
// Outside the byte range so a driven FF remains distinct from a floating bus.
constexpr unsigned CpuDataHighZ = 0x100;

struct CpuTiming {
    bool cmos;
    unsigned grade;
    // Maximum output delays, in picoseconds.
    Time address;
    Time data;
    Time data_float;
    Time mreq;
    Time rd;
    Time rd_other;
    Time wr;
    Time wr_io;
    Time iorq;
    Time iorq_release;
    Time iorq_ack;
    Time m1;
    Time rfsh;
    Time rfsh_release;

    // Clock and input timing requirements, in picoseconds.
    Time period;
    Time high;
    Time low;
    Time max_period;
    Time data_setup;
    Time data_hold;
    Time int_setup;
    Time nmi_pulse;
    Time reset_setup;

    Time data_setup_other = 0;
    Time int_hold = 0;
    Time reset_hold = 0;
    static CpuTiming make(bool cmos, unsigned grade);
    Time output_delay(CpuPin pin, unsigned value, bool clock_high) const;
    std::string name() const;
};

// Measure a reset pulse against the actual CPU clock, including stretched phases.
class CpuResetPulse {
public:
    void begin(Time now, Time last_clock_edge);
    void clock_edge(Time now);
    unsigned completed_cycles(Time now) const;

private:
    Time start = 0;
    Time phase_offset = 0;
    Time last_edge = 0;
    unsigned edges = 0;
};

struct TimingViolation : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class TimingMonitor {
public:
    struct Event {
        Time time;
        std::string device;
        std::string signal;
        Time required;
        Time actual;
        bool maximum;
        std::string unit = "ps";
    };

    bool strict = false;
    bool armed = true;
    uint64_t total = 0;
    std::map<std::string, uint64_t> counts;
    std::vector<Event> examples;
    void minimum(Time now,
        const std::string& device,
        const std::string& signal,
        Time actual,
        Time required,
        const char* unit = "ps");
    void maximum(
        Time now, const std::string& device, const std::string& signal, Time actual, Time required);
    void report(const std::filesystem::path& path,
        const CpuTiming& cpu,
        const MemoryTiming& ram,
        const MemoryTiming& rom) const;

private:
    void violation(Event event);
};
