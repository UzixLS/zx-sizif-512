#pragma once

#include "timing.h"

#include <vector>

// Asynchronous 512Kx8 SRAM or SST39SF flash, including output bus ownership.
class Memory {
public:
    Memory(MemoryTiming timing, TimingMonitor& monitor, size_t size = 524288);
    MemoryTiming timing;
    std::vector<uint8_t> bytes;
    uint8_t output = 0xff;
    bool driving = false;
    bool valid = false;
    bool dirty = false;
    void update(Time now, uint32_t address, bool ce_n, bool oe_n, bool we_n, uint8_t data);
    Time next_event() const;
    void sampled(Time now, const char* signal);
    void load(const std::filesystem::path& rom);
    void load_state(const std::filesystem::path& state);
    void save_state(const std::filesystem::path& state);
    uint64_t source_hash = 0;
    size_t physical_size = 524288;
    Time busy_until = Never;

private:
    TimingMonitor& monitor;
    std::string device;
    uint32_t address = 0;
    uint32_t write_address = 0;
    uint32_t pending_address = 0;
    uint8_t data = 0xff;
    uint8_t pending_data = 0xff;
    bool initialized = false;
    bool ce_n = true;
    bool oe_n = true;
    bool we_n = true;
    bool reading = false;
    bool writing = false;
    bool id_mode = false;
    bool toggle = false;
    unsigned sequence = 0;
    unsigned operation = 0;

    Time addr_changed = 0;
    Time data_changed = 0;
    Time ce_changed = 0;
    Time oe_changed = 0;
    Time write_started = 0;
    Time write_ended = 0;
    Time addr_hold_until = 0;
    Time data_hold_until = 0;
    Time oe_hold_until = 0;
    Time output_at = Never;
    Time release_at = Never;
    Time enable_at = Never;
    Time id_ready = 0;
    uint8_t pending_output = 0xff;

    void write_byte(Time now, uint32_t address, uint8_t data);
    uint8_t read_byte(uint32_t address);
    void finish_operation();
};
