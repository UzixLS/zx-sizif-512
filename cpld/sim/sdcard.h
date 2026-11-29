#pragma once

#include "timing.h"

#include <array>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <vector>

class SdCard {
public:
    bool present = false;
    bool readonly = false;
    bool miso = true;
    uint64_t reads = 0;
    uint64_t writes = 0;
    void open(const std::filesystem::path&, bool read_only);
    void pins(Time time, bool cs, bool clock, bool mosi);

    void pins(bool cs, bool clock, bool mosi) {
        pins(time + ns(100), cs, clock, mosi);
    }

    void update(Time now);

    Time next_event() const {
        return busy_until;
    }

    // Byte interface is also used by protocol unit tests (SPI uses it verbatim).
    uint8_t exchange(uint8_t byte);
    void deselect();
    static uint16_t crc16(const uint8_t*, size_t);
    static uint8_t crc7(const uint8_t*, size_t);

private:
    std::fstream file;
    uint64_t size = 0;
    uint64_t sectors = 0;
    bool high_capacity = false;
    bool idle = true;
    bool app = false;
    bool crc_enabled = false;
    bool old_cs = true;
    bool old_clock = false;
    bool read_multiple = false;
    bool write_multiple = false;
    bool waiting_token = false;
    uint8_t rx = 0;
    uint8_t tx = 0xff;
    uint8_t status = 0;
    unsigned bit = 0;
    uint32_t sector = 0;
    Time time = 0;
    Time busy_until = Never;
    std::vector<uint8_t> command;
    std::vector<uint8_t> write_data;
    std::deque<uint8_t> output;
    uint8_t next_byte();
    void receive(uint8_t byte);
    void execute();
    void read_block();
    void write_block();
    void data_packet(const uint8_t*, size_t);
    std::array<uint8_t, 16> csd() const;
};
