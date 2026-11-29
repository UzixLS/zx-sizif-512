#include "peripherals.h"

void Ps2Keyboard::enqueue(const std::vector<uint8_t>& bytes) {
    const bool idle = queue.empty() && !active && deadline == Never;
    queue.insert(queue.end(), bytes.begin(), bytes.end());
    if (idle && !queue.empty()) {
        deadline = 0;
    }
}

void Ps2Keyboard::reset() {
    queue.clear();
    deadline = Never;
    clock = data = true;
    active = false;
    bit = 0;
}

void Ps2Keyboard::update(Time now) {
    if (deadline > now) {
        return;
    }
    if (!active) {
        if (queue.empty()) {
            deadline = Never;
            return;
        }
        auto value = queue.front();
        queue.pop_front();
        unsigned parity = 1;
        for (unsigned i = 0; i < 8; ++i) {
            parity ^= (value >> i) & 1;
        }
        packet = uint16_t((1u << 10) | (parity << 9) | (unsigned(value) << 1));
        bit = 0;
        active = true;
        clock = true;
        data = false;
        deadline = now + ns(40000);
        return;
    }
    clock = !clock;
    if (clock) {
        ++bit;
        if (bit == 11) {
            active = false;
            data = true;
            deadline = now + ns(100000);
            return;
        }
        data = (packet >> bit) & 1;
    }
    deadline = now + ns(40000);
}

uint8_t SegaPort::parallel(Time now, bool select) const {
    if (!connected) {
        return 0xff;
    }
    const unsigned phase = (now - last_select > ns(1500000)) ? 0 : rises;
    bool up = !(buttons & J_UP);
    bool down = !(buttons & J_DOWN);
    bool left = !(buttons & J_LEFT);
    bool right = !(buttons & J_RIGHT);
    bool b1 = !(buttons & J_B);
    bool b2 = !(buttons & J_C);
    if (!select) {
        left = right = false;
        b1 = !(buttons & J_A);
        b2 = !(buttons & J_START);
        if (phase == 2) {
            up = down = false;
        } else if (phase >= 3) {
            up = down = left = right = true;
        }
    } else if (phase == 3) {
        up = !(buttons & J_Z);
        down = !(buttons & J_Y);
        left = !(buttons & J_X);
        right = !(buttons & J_MODE);
    }
    // Bits are exactly the board mapping in top.sv. Tape input idle high.
    return uint8_t((right << 7) | (left << 6) | (down << 5) | (b1 << 4) | 8 | (up << 2) | 2 | b2);
}

void SegaPort::update(Time now, bool select, bool cp, bool pl) {
    if (now - last_select > ns(1500000)) {
        rises = 0;
    }
    if (select != old_select) {
        if (select) {
            ++rises;
        }
        last_select = now;
        old_select = select;
    }
    if (!pl) {
        shift = parallel(now, select);
    } else if (cp && !old_clock) {
        shift = uint8_t((shift << 1) | 1);
    }
    old_clock = cp;
    shift_out = !(shift & 0x80);
}
