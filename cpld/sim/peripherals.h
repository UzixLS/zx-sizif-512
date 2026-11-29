#pragma once

#include "timing.h"

#include <deque>
#include <vector>

enum Joy : uint16_t {
    J_UP = 1,
    J_DOWN = 2,
    J_LEFT = 4,
    J_RIGHT = 8,
    J_B = 16,
    J_C = 32,
    J_A = 64,
    J_X = 128,
    J_Y = 256,
    J_Z = 512,
    J_START = 1024,
    J_MODE = 2048
};

// A keyboard device transmits Set 2 bytes. The existing RTL is the receiver.
class Ps2Keyboard {
public:
    bool clock = true;
    bool data = true;
    void enqueue(const std::vector<uint8_t>& bytes);
    void update(Time now);

    Time next_event() const {
        return deadline;
    }

    void reset();

private:
    std::deque<uint8_t> queue;
    Time deadline = Never;
    unsigned bit = 0;
    uint16_t packet = 0;
    bool active = false;
};

// External Sega six-button pad plus the board's 74HC165 (inverted Q output).
class SegaPort {
public:
    bool connected = true;
    uint16_t buttons = 0;
    bool shift_out = false;
    void update(Time now, bool select, bool shift_clock, bool parallel_load);
    uint8_t parallel(Time now, bool select) const;

private:
    bool old_select = false;
    bool old_clock = false;
    Time last_select = 0;
    unsigned rises = 0;
    uint8_t shift = 0xff;
};
