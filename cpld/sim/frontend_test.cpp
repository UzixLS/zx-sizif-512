#include "frontend.h"
#include "peripherals.h"

#include <SDL3/SDL.h>

#include <array>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

struct Input {
    uint8_t rows[8]{};
    bool quit = false;
    bool reset = false;
    bool paused = false;

    void poll(Frontend& frontend) {
        frontend.poll(rows, quit, reset, paused);
    }

    bool pressed(int row, int column) const {
        return !(rows[row] & (1u << column));
    }

    void require_released() const {
        for (const auto row : rows) {
            require(row == 0x1f, "A released key remains pressed");
        }
    }
};

void event(SDL_EventType type, SDL_Scancode code = SDL_SCANCODE_UNKNOWN, bool repeat = false) {
    SDL_Event value{};
    value.type = type;
    value.key.scancode = code;
    value.key.down = type == SDL_EVENT_KEY_DOWN;
    value.key.repeat = repeat;
    if (!SDL_PushEvent(&value)) {
        throw std::runtime_error(SDL_GetError());
    }
}

void check_headless() {
    require(SDL_WasInit(0) == 0, "SDL was initialized before the test");
    Frontend frontend(false);
    Input input;
    input.poll(frontend);
    input.require_released();
    require(SDL_WasInit(0) == 0, "Headless frontend initialized SDL");

    // Two independent sources hold Caps Shift. Releasing the arrow must not
    // release the explicit modifier, nor leave the arrow's number key down.
    frontend.key("caps", true);
    frontend.key("LEFT", true);
    input.poll(frontend);
    require(input.pressed(0, 0) && input.pressed(3, 4), "LEFT must be Caps Shift + 5");
    frontend.key("LEFT", false);
    input.poll(frontend);
    require(input.pressed(0, 0) && !input.pressed(3, 4), "Overlapping modifier released too early");
    frontend.key("CAPS", false);

    // This is the actual chord needed for PRINT 2+2: Symbol Shift + K.
    frontend.key("PLUS", true);
    frontend.key("P", true);
    frontend.key("2", true);
    input.poll(frontend);
    require(input.pressed(7, 1) && input.pressed(6, 2), "PLUS must be Symbol Shift + K");
    require(input.pressed(5, 0) && input.pressed(3, 1), "P/2 matrix rows are incorrect");
    require(!input.pressed(0, 0), "PLUS unexpectedly pressed Caps Shift");

    bool rejected = false;
    try {
        frontend.key("NOT_A_SPECTRUM_KEY", true);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    require(rejected, "An invalid scripted key was silently accepted");
    frontend.release_keys();
    input.poll(frontend);
    input.require_released();
    frontend.present(nullptr, 0, 0); // Disabled video requires no image or SDL.
    require(SDL_WasInit(0) == 0, "Headless input/presentation initialized SDL");
}

void check_sdl() {
    require(SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy"), "Cannot choose dummy video driver");
    require(SDL_SetHint(SDL_HINT_RENDER_DRIVER, "software"), "Cannot choose software renderer");
    Frontend frontend(true, 1);
    Input input;
    input.poll(frontend); // Drain initial window events before synthetic input.

    std::vector<uint32_t> pixels(352 * 288, 0xffff0000);
    frontend.present(pixels.data(), 352, 288);
    std::vector<uint32_t> raster(448 * 320, 0xff00ff00);
    frontend.present(raster.data(), 448, 320);
    frontend.present(pixels.data(), 352, 288);

    event(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_LSHIFT);
    event(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_LEFT);
    input.poll(frontend);
    require(input.pressed(0, 0) && input.pressed(3, 4), "Physical LEFT chord is incorrect");
    event(SDL_EVENT_KEY_UP, SDL_SCANCODE_LEFT);
    input.poll(frontend);
    require(input.pressed(0, 0) && !input.pressed(3, 4), "Physical modifier overlap is incorrect");

    event(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_EQUALS);
    input.poll(frontend);
    require(input.pressed(7, 1) && input.pressed(6, 2) && !input.pressed(0, 0),
        "PC Shift + '=' must produce '+' without Caps Shift");

    // Focus loss clears the physical keys but leaves deterministic scripted
    // input intact. Scripts must not depend on host window focus.
    frontend.key("P", true);
    event(SDL_EVENT_WINDOW_FOCUS_LOST);
    input.poll(frontend);
    require(input.rows[5] == 0x1e, "Focus loss discarded scripted P");
    for (int row = 0; row < 8; ++row) {
        if (row != 5) {
            require(input.rows[row] == 0x1f, "Focus loss left a physical key pressed");
        }
    }
    frontend.key("P", false);
    input.poll(frontend);
    input.require_released();

    event(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_LCTRL);
    event(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_RCTRL);
    event(SDL_EVENT_KEY_UP, SDL_SCANCODE_LCTRL);
    input.poll(frontend);
    require(input.pressed(7, 1), "Releasing left Ctrl released still-held right Ctrl");
    event(SDL_EVENT_KEY_UP, SDL_SCANCODE_RCTRL);
    input.poll(frontend);
    input.require_released();

    event(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_F3);
    event(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_F3, true);
    event(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_LCTRL);
    event(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_F2);
    input.poll(frontend);
    require(input.paused && input.reset, "Pause/reset controls failed or repeated pause toggled");
    input.poll(frontend);
    require(!input.reset && input.paused, "Reset is not a pulse or pause was lost");
    event(SDL_EVENT_KEY_UP, SDL_SCANCODE_LCTRL);
    event(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_PAUSE);
    input.poll(frontend);
    require(!input.paused, "Pause key did not resume");

    event(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_ESCAPE);
    input.poll(frontend);
    require(
        input.pressed(0, 0) && input.pressed(7, 0) && !input.quit, "Escape must be Spectrum BREAK");
    event(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_LCTRL);
    event(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_F10);
    input.poll(frontend);
    require(input.quit, "F10 did not request exit");
}

void check_ps2_joystick() {
    Frontend frontend(true, 1);
    frontend.configure(true, true);
    Input input;
    input.poll(frontend);
    frontend.take_ps2();
    event(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_LEFT);
    input.poll(frontend);
    input.require_released();
    require(frontend.take_ps2() == std::vector<uint8_t>({0xe0, 0x6b}), "Extended Set 2 make");
    event(SDL_EVENT_WINDOW_FOCUS_LOST);
    input.poll(frontend);
    require(frontend.take_ps2() == std::vector<uint8_t>({0xe0, 0xf0, 0x6b}),
        "Focus loss extended break");
    for (auto code :
        {SDL_SCANCODE_F1, SDL_SCANCODE_F2, SDL_SCANCODE_F5, SDL_SCANCODE_F10, SDL_SCANCODE_F12}) {
        event(SDL_EVENT_KEY_DOWN, code);
        input.poll(frontend);
        require(
            !input.quit && !input.reset && !input.paused, "Hardware F key consumed by simulator");
        require(frontend.take_ps2().size() == 1, "Hardware F key make missing");
        event(SDL_EVENT_KEY_UP, code);
        input.poll(frontend);
        auto packet = frontend.take_ps2();
        require(packet.size() == 2 && packet[0] == 0xf0, "F key break");
    }
    const std::vector<std::pair<SDL_Scancode, uint16_t>> keys{{SDL_SCANCODE_KP_8, J_UP},
        {SDL_SCANCODE_KP_2, J_DOWN},
        {SDL_SCANCODE_KP_4, J_LEFT},
        {SDL_SCANCODE_KP_6, J_RIGHT},
        {SDL_SCANCODE_KP_7, J_UP | J_LEFT},
        {SDL_SCANCODE_KP_9, J_UP | J_RIGHT},
        {SDL_SCANCODE_KP_1, J_DOWN | J_LEFT},
        {SDL_SCANCODE_KP_3, J_DOWN | J_RIGHT},
        {SDL_SCANCODE_KP_5, J_A},
        {SDL_SCANCODE_KP_0, J_B},
        {SDL_SCANCODE_KP_PERIOD, J_C},
        {SDL_SCANCODE_KP_DIVIDE, J_X},
        {SDL_SCANCODE_KP_MULTIPLY, J_Y},
        {SDL_SCANCODE_KP_MINUS, J_Z},
        {SDL_SCANCODE_KP_ENTER, J_START},
        {SDL_SCANCODE_KP_PLUS, J_MODE}};
    for (bool ps2 : {true, false}) {
        frontend.configure(ps2, true);
        for (auto [code, buttons] : keys) {
            event(SDL_EVENT_KEY_DOWN, code);
            input.poll(frontend);
            require(frontend.joystick() == buttons, "NumPad joystick mapping");
            input.require_released();
            require(frontend.take_ps2().empty(), "NumPad leaked to PS2");
            event(SDL_EVENT_WINDOW_FOCUS_LOST);
            input.poll(frontend);
            require(frontend.joystick() == 0, "Focus loss left joystick pressed");
        }
    }
    frontend.configure(true, false);
    event(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_KP_ENTER);
    input.poll(frontend);
    require(frontend.joystick() == 0 && frontend.take_ps2() == std::vector<uint8_t>({0xe0, 0x5a}),
        "Disabled joystick must release NumPad to PS2");
    frontend.release_keys();
    input.poll(frontend);
    frontend.take_ps2();
    frontend.key("MAGIC", true);
    input.poll(frontend);
    require(!frontend.magic() && frontend.take_ps2() == std::vector<uint8_t>({0x03}),
        "PS2 Magic script must use F5");
}

void check_ps2_event_order() {
    Frontend frontend(true, 1);
    frontend.configure(true, true);
    Input input;
    input.poll(frontend);
    frontend.take_ps2();

    event(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_A);
    event(SDL_EVENT_KEY_UP, SDL_SCANCODE_A);
    input.poll(frontend);
    input.require_released();
    require(frontend.take_ps2() == std::vector<uint8_t>({0x1c, 0xf0, 0x1c}),
        "A short tap in one poll must send both make and break");

    event(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_LEFT);
    event(SDL_EVENT_KEY_UP, SDL_SCANCODE_LEFT);
    input.poll(frontend);
    require(frontend.take_ps2() == std::vector<uint8_t>({0xe0, 0x6b, 0xe0, 0xf0, 0x6b}),
        "An extended short tap must preserve both E0 packets");

    event(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_B);
    event(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_A);
    event(SDL_EVENT_KEY_UP, SDL_SCANCODE_A);
    event(SDL_EVENT_KEY_UP, SDL_SCANCODE_B);
    input.poll(frontend);
    require(frontend.take_ps2() == std::vector<uint8_t>({0x32, 0x1c, 0xf0, 0x1c, 0xf0, 0x32}),
        "PS2 packets must preserve SDL event order");

    event(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_A);
    event(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_A, true);
    event(SDL_EVENT_WINDOW_FOCUS_LOST);
    input.poll(frontend);
    require(frontend.take_ps2() == std::vector<uint8_t>({0x1c, 0xf0, 0x1c}),
        "Focus loss must release a key pressed earlier in the same poll");

    frontend.key("A", true);
    input.poll(frontend);
    require(frontend.take_ps2() == std::vector<uint8_t>({0x1c}), "Scripted make missing");
    event(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_A);
    event(SDL_EVENT_KEY_UP, SDL_SCANCODE_A);
    input.poll(frontend);
    require(frontend.take_ps2().empty(), "Physical release must preserve a scripted held key");
    frontend.key("A", false);
    input.poll(frontend);
    require(frontend.take_ps2() == std::vector<uint8_t>({0xf0, 0x1c}), "Scripted break missing");

    event(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_KP_9);
    event(SDL_EVENT_KEY_UP, SDL_SCANCODE_KP_9);
    input.poll(frontend);
    require(frontend.take_ps2().empty(), "A NumPad tap must stay in the joystick port");

    event(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_LCTRL);
    event(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_F2);
    event(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_F2, true);
    event(SDL_EVENT_KEY_UP, SDL_SCANCODE_F2);
    event(SDL_EVENT_KEY_UP, SDL_SCANCODE_LCTRL);
    input.poll(frontend);
    require(input.reset, "Ctrl+F2 must still reset");
    require(frontend.take_ps2() == std::vector<uint8_t>({0x14, 0xf0, 0x14}),
        "A host shortcut or its repeat must not send hardware F2");
}
} // namespace

int main() {
    try {
        check_headless();
        check_sdl();
        check_ps2_joystick();
        check_ps2_event_order();
        require(SDL_WasInit(0) == 0, "Frontend did not release SDL subsystems");
        std::cout
            << "PASS: headless keyboard, shared modifiers, SDL input/focus/controls and rendering\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
