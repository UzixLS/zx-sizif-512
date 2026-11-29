#include "frontend.h"
#include "peripherals.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <map>
#include <set>
#include <stdexcept>
#include <string>

namespace {
constexpr const char* title = "Sizif-512";
constexpr const char* controls =
    " | Ctrl+F2 reset | F3 pause | F5 Magic | Ctrl+F10 quit | F11 fullscreen";

struct Binding {
    SDL_Scancode scancode;
    const char* name;
    uint8_t row;
    uint8_t column;
};

// Physical Spectrum matrix: bit 0 is the key nearest the outside edge.
constexpr Binding bindings[] = {
    {SDL_SCANCODE_Z, "Z", 0, 1},
    {SDL_SCANCODE_X, "X", 0, 2},
    {SDL_SCANCODE_C, "C", 0, 3},
    {SDL_SCANCODE_V, "V", 0, 4},
    {SDL_SCANCODE_A, "A", 1, 0},
    {SDL_SCANCODE_S, "S", 1, 1},
    {SDL_SCANCODE_D, "D", 1, 2},
    {SDL_SCANCODE_F, "F", 1, 3},
    {SDL_SCANCODE_G, "G", 1, 4},
    {SDL_SCANCODE_Q, "Q", 2, 0},
    {SDL_SCANCODE_W, "W", 2, 1},
    {SDL_SCANCODE_E, "E", 2, 2},
    {SDL_SCANCODE_R, "R", 2, 3},
    {SDL_SCANCODE_T, "T", 2, 4},
    {SDL_SCANCODE_1, "1", 3, 0},
    {SDL_SCANCODE_2, "2", 3, 1},
    {SDL_SCANCODE_3, "3", 3, 2},
    {SDL_SCANCODE_4, "4", 3, 3},
    {SDL_SCANCODE_5, "5", 3, 4},
    {SDL_SCANCODE_0, "0", 4, 0},
    {SDL_SCANCODE_9, "9", 4, 1},
    {SDL_SCANCODE_8, "8", 4, 2},
    {SDL_SCANCODE_7, "7", 4, 3},
    {SDL_SCANCODE_6, "6", 4, 4},
    {SDL_SCANCODE_P, "P", 5, 0},
    {SDL_SCANCODE_O, "O", 5, 1},
    {SDL_SCANCODE_I, "I", 5, 2},
    {SDL_SCANCODE_U, "U", 5, 3},
    {SDL_SCANCODE_Y, "Y", 5, 4},
    {SDL_SCANCODE_RETURN, "ENTER", 6, 0},
    {SDL_SCANCODE_L, "L", 6, 1},
    {SDL_SCANCODE_K, "K", 6, 2},
    {SDL_SCANCODE_J, "J", 6, 3},
    {SDL_SCANCODE_H, "H", 6, 4},
    {SDL_SCANCODE_SPACE, "SPACE", 7, 0},
    {SDL_SCANCODE_M, "M", 7, 2},
    {SDL_SCANCODE_N, "N", 7, 3},
    {SDL_SCANCODE_B, "B", 7, 4},
};

constexpr uint8_t caps = 0;
constexpr uint8_t symbol = 7 * 5 + 1;

struct Chord {
    uint8_t first;
    uint8_t second = 255;
};

std::runtime_error sdl_error(const char* operation) {
    return std::runtime_error(std::string(operation) + ": " + SDL_GetError());
}

std::string normalize(std::string name) {
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    return name;
}

Chord parse_key(const std::string& name) {
    for (const auto& binding : bindings) {
        if (name == binding.name) {
            return {static_cast<uint8_t>(binding.row * 5 + binding.column)};
        }
    }
    if (name == "CAPS" || name == "CAPSSHIFT" || name == "SHIFT") {
        return {caps};
    }
    if (name == "SYMBOL" || name == "SYMBOLSHIFT" || name == "CTRL") {
        return {symbol};
    }
    if (name == "RETURN") {
        return {6 * 5};
    }
    if (name == "LEFT") {
        return {caps, 3 * 5 + 4};
    }
    if (name == "DOWN") {
        return {caps, 4 * 5 + 4};
    }
    if (name == "UP") {
        return {caps, 4 * 5 + 3};
    }
    if (name == "RIGHT") {
        return {caps, 4 * 5 + 2};
    }
    if (name == "BACKSPACE" || name == "DELETE") {
        return {caps, 4 * 5};
    }
    if (name == "BREAK" || name == "ESCAPE") {
        return {caps, 7 * 5};
    }
    if (name == "TAB") {
        return {caps, symbol};
    }
    if (name == "CAPSLOCK") {
        return {caps, 3 * 5 + 1};
    }
    if (name == "PLUS" || name == "+") {
        return {symbol, 6 * 5 + 2};
    }
    if (name == "MINUS" || name == "-") {
        return {symbol, 6 * 5 + 3};
    }
    if (name == "EQUALS" || name == "=") {
        return {symbol, 6 * 5 + 1};
    }
    if (name == "COMMA" || name == ",") {
        return {symbol, 7 * 5 + 3};
    }
    if (name == "PERIOD" || name == ".") {
        return {symbol, 7 * 5 + 2};
    }
    if (name == "SLASH" || name == "/") {
        return {symbol, 0 * 5 + 4};
    }
    if (name == "ASTERISK" || name == "*") {
        return {symbol, 7 * 5 + 4};
    }
    if (name == "SEMICOLON" || name == ";") {
        return {symbol, 5 * 5 + 1};
    }
    if (name == "COLON" || name == ":") {
        return {symbol, 0 * 5 + 1};
    }
    if (name == "QUOTE" || name == "\"") {
        return {symbol, 5 * 5};
    }
    if (name == "APOSTROPHE" || name == "'") {
        return {symbol, 4 * 5 + 3};
    }
    throw std::invalid_argument("Unknown Spectrum key: " + name);
}

void press(uint8_t rows[8], uint8_t key) {
    rows[key / 5] &= static_cast<uint8_t>(~(1u << (key % 5)));
}

void press(uint8_t rows[8], Chord chord) {
    press(rows, chord.first);
    if (chord.second != 255) {
        press(rows, chord.second);
    }
}

uint16_t ps2_code(SDL_Scancode sc) {
    static const std::map<SDL_Scancode, uint16_t> codes{{SDL_SCANCODE_A, 0x1c},
        {SDL_SCANCODE_B, 0x32},
        {SDL_SCANCODE_C, 0x21},
        {SDL_SCANCODE_D, 0x23},
        {SDL_SCANCODE_E, 0x24},
        {SDL_SCANCODE_F, 0x2b},
        {SDL_SCANCODE_G, 0x34},
        {SDL_SCANCODE_H, 0x33},
        {SDL_SCANCODE_I, 0x43},
        {SDL_SCANCODE_J, 0x3b},
        {SDL_SCANCODE_K, 0x42},
        {SDL_SCANCODE_L, 0x4b},
        {SDL_SCANCODE_M, 0x3a},
        {SDL_SCANCODE_N, 0x31},
        {SDL_SCANCODE_O, 0x44},
        {SDL_SCANCODE_P, 0x4d},
        {SDL_SCANCODE_Q, 0x15},
        {SDL_SCANCODE_R, 0x2d},
        {SDL_SCANCODE_S, 0x1b},
        {SDL_SCANCODE_T, 0x2c},
        {SDL_SCANCODE_U, 0x3c},
        {SDL_SCANCODE_V, 0x2a},
        {SDL_SCANCODE_W, 0x1d},
        {SDL_SCANCODE_X, 0x22},
        {SDL_SCANCODE_Y, 0x35},
        {SDL_SCANCODE_Z, 0x1a},
        {SDL_SCANCODE_1, 0x16},
        {SDL_SCANCODE_2, 0x1e},
        {SDL_SCANCODE_3, 0x26},
        {SDL_SCANCODE_4, 0x25},
        {SDL_SCANCODE_5, 0x2e},
        {SDL_SCANCODE_6, 0x36},
        {SDL_SCANCODE_7, 0x3d},
        {SDL_SCANCODE_8, 0x3e},
        {SDL_SCANCODE_9, 0x46},
        {SDL_SCANCODE_0, 0x45},
        {SDL_SCANCODE_RETURN, 0x5a},
        {SDL_SCANCODE_SPACE, 0x29},
        {SDL_SCANCODE_LSHIFT, 0x12},
        {SDL_SCANCODE_RSHIFT, 0x59},
        {SDL_SCANCODE_LCTRL, 0x14},
        {SDL_SCANCODE_RCTRL, 0xe014},
        {SDL_SCANCODE_LALT, 0x11},
        {SDL_SCANCODE_RALT, 0xe011},
        {SDL_SCANCODE_LEFT, 0xe06b},
        {SDL_SCANCODE_RIGHT, 0xe074},
        {SDL_SCANCODE_UP, 0xe075},
        {SDL_SCANCODE_DOWN, 0xe072},
        {SDL_SCANCODE_BACKSPACE, 0x66},
        {SDL_SCANCODE_DELETE, 0xe071},
        {SDL_SCANCODE_ESCAPE, 0x76},
        {SDL_SCANCODE_TAB, 0x0d},
        {SDL_SCANCODE_CAPSLOCK, 0x58},
        {SDL_SCANCODE_MINUS, 0x4e},
        {SDL_SCANCODE_EQUALS, 0x55},
        {SDL_SCANCODE_BACKSLASH, 0x5d},
        {SDL_SCANCODE_LEFTBRACKET, 0x54},
        {SDL_SCANCODE_RIGHTBRACKET, 0x5b},
        {SDL_SCANCODE_SEMICOLON, 0x4c},
        {SDL_SCANCODE_APOSTROPHE, 0x52},
        {SDL_SCANCODE_GRAVE, 0x0e},
        {SDL_SCANCODE_COMMA, 0x41},
        {SDL_SCANCODE_PERIOD, 0x49},
        {SDL_SCANCODE_SLASH, 0x4a},
        {SDL_SCANCODE_PAGEUP, 0xe07d},
        {SDL_SCANCODE_PAGEDOWN, 0xe07a},
        {SDL_SCANCODE_F1, 0x05},
        {SDL_SCANCODE_F2, 0x06},
        {SDL_SCANCODE_F5, 0x03},
        {SDL_SCANCODE_F10, 0x09},
        {SDL_SCANCODE_F12, 0x07},
        {SDL_SCANCODE_KP_0, 0x70},
        {SDL_SCANCODE_KP_1, 0x69},
        {SDL_SCANCODE_KP_2, 0x72},
        {SDL_SCANCODE_KP_3, 0x7a},
        {SDL_SCANCODE_KP_4, 0x6b},
        {SDL_SCANCODE_KP_5, 0x73},
        {SDL_SCANCODE_KP_6, 0x74},
        {SDL_SCANCODE_KP_7, 0x6c},
        {SDL_SCANCODE_KP_8, 0x75},
        {SDL_SCANCODE_KP_9, 0x7d},
        {SDL_SCANCODE_KP_PERIOD, 0x71},
        {SDL_SCANCODE_KP_ENTER, 0xe05a},
        {SDL_SCANCODE_KP_PLUS, 0x79},
        {SDL_SCANCODE_KP_MINUS, 0x7b},
        {SDL_SCANCODE_KP_MULTIPLY, 0x7c},
        {SDL_SCANCODE_KP_DIVIDE, 0xe04a}};
    auto found = codes.find(sc);
    return found == codes.end() ? 0 : found->second;
}

uint16_t joy_code(SDL_Scancode sc) {
    switch (sc) {
    case SDL_SCANCODE_KP_8:
        return J_UP;
    case SDL_SCANCODE_KP_2:
        return J_DOWN;
    case SDL_SCANCODE_KP_4:
        return J_LEFT;
    case SDL_SCANCODE_KP_6:
        return J_RIGHT;
    case SDL_SCANCODE_KP_7:
        return J_UP | J_LEFT;
    case SDL_SCANCODE_KP_9:
        return J_UP | J_RIGHT;
    case SDL_SCANCODE_KP_1:
        return J_DOWN | J_LEFT;
    case SDL_SCANCODE_KP_3:
        return J_DOWN | J_RIGHT;
    case SDL_SCANCODE_KP_5:
        return J_A;
    case SDL_SCANCODE_KP_0:
        return J_B;
    case SDL_SCANCODE_KP_PERIOD:
        return J_C;
    case SDL_SCANCODE_KP_DIVIDE:
        return J_X;
    case SDL_SCANCODE_KP_MULTIPLY:
        return J_Y;
    case SDL_SCANCODE_KP_MINUS:
        return J_Z;
    case SDL_SCANCODE_KP_ENTER:
        return J_START;
    case SDL_SCANCODE_KP_PLUS:
        return J_MODE;
    default:
        return 0;
    }
}

uint16_t named_joy(const std::string& name) {
    static const std::map<std::string, uint16_t> names{{"JOY_UP", J_UP},
        {"JOY_DOWN", J_DOWN},
        {"JOY_LEFT", J_LEFT},
        {"JOY_RIGHT", J_RIGHT},
        {"JOY_A", J_A},
        {"JOY_B", J_B},
        {"JOY_C", J_C},
        {"JOY_X", J_X},
        {"JOY_Y", J_Y},
        {"JOY_Z", J_Z},
        {"JOY_START", J_START},
        {"JOY_MODE", J_MODE}};
    auto it = names.find(name);
    return it == names.end() ? 0 : it->second;
}

uint16_t named_function(const std::string& name) {
    if (name == "F1") {
        return 0x05;
    }
    if (name == "F2") {
        return 0x06;
    }
    if (name == "F5") {
        return 0x03;
    }
    if (name == "F10") {
        return 0x09;
    }
    if (name == "F12") {
        return 0x07;
    }
    return 0;
}
} // namespace

struct Frontend::Impl {
    bool initialized = false;
    bool fullscreen = false;
    bool last_paused = false;
    std::string speed = "--%";
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    SDL_Texture* texture = nullptr;
    int texture_width = 0;
    int texture_height = 0;
    std::array<bool, SDL_SCANCODE_COUNT> held{};
    std::map<std::string, Chord> injected;
    std::set<std::string> special;
    bool ps2 = false;
    bool joy_enabled = true;
    bool magic = false;
    uint16_t joy = 0;
    std::set<uint16_t> transmitted;
    std::vector<uint8_t> ps2_bytes;

    void sync_ps2_keys();

    void update_title() {
        const auto text = std::string(last_paused ? "[PAUSED] " : "") + title + " | " +
                          (last_paused ? "0%" : speed) + controls;
        if (!SDL_SetWindowTitle(window, text.c_str())) {
            throw sdl_error("SDL_SetWindowTitle");
        }
    }

    ~Impl() {
        if (texture) {
            SDL_DestroyTexture(texture);
        }
        if (renderer) {
            SDL_DestroyRenderer(renderer);
        }
        if (window) {
            SDL_DestroyWindow(window);
        }
        if (initialized) {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
        }
    }
};

void Frontend::Impl::sync_ps2_keys() {
    if (!ps2) {
        return;
    }

    std::set<uint16_t> current;
    for (unsigned i = 0; i < held.size(); ++i) {
        auto sc = SDL_Scancode(i);
        auto code = ps2_code(sc);
        if (held[i] && !(joy_enabled && joy_code(sc)) && code) {
            current.insert(code);
        }
    }
    const auto add_matrix = [&](uint8_t key) {
        if (key == caps) {
            current.insert(0x12);
        } else if (key == symbol) {
            current.insert(0x14);
        } else {
            for (const auto& b : bindings) {
                if (b.row * 5 + b.column == key) {
                    current.insert(ps2_code(b.scancode));
                }
            }
        }
    };
    for (const auto& [name, chord] : injected) {
        (void)name;
        add_matrix(chord.first);
        if (chord.second != 255) {
            add_matrix(chord.second);
        }
    }
    for (const auto& name : special) {
        auto code = named_function(name);
        if (code) {
            current.insert(code);
        }
    }
    if (special.count("MAGIC")) {
        current.insert(0x03);
    }
    const auto emit = [&](uint16_t code, bool release) {
        if (code > 255) {
            ps2_bytes.push_back(0xe0);
        }
        if (release) {
            ps2_bytes.push_back(0xf0);
        }
        ps2_bytes.push_back(uint8_t(code));
    };
    for (auto code : transmitted) {
        if (!current.count(code)) {
            emit(code, true);
        }
    }
    for (auto code : current) {
        if (!transmitted.count(code)) {
            emit(code, false);
        }
    }
    transmitted = std::move(current);
}

Frontend::Frontend(bool enabled, int scale)
    : impl_(std::make_unique<Impl>()) {
    if (!enabled) {
        return;
    }
    if (scale < 1 || scale > 8) {
        throw std::invalid_argument("Window scale must be between 1 and 8");
    }
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        throw sdl_error("SDL_InitSubSystem");
    }
    impl_->initialized = true;
    if (!SDL_CreateWindowAndRenderer(title,
            352 * scale,
            288 * scale,
            SDL_WINDOW_RESIZABLE,
            &impl_->window,
            &impl_->renderer)) {
        throw sdl_error("SDL_CreateWindowAndRenderer");
    }
    if (!SDL_SetRenderDrawColor(impl_->renderer, 0, 0, 0, 255)) {
        throw sdl_error("SDL_SetRenderDrawColor");
    }
    // Main owns the 50 Hz emulation pacing. Avoid tying it to monitor refresh.
    SDL_SetRenderVSync(impl_->renderer, 0);
    impl_->update_title();
}

Frontend::~Frontend() = default;

void Frontend::set_speed(double percent) {
    if (!impl_->initialized) {
        return;
    }
    const auto speed = std::to_string(static_cast<int>(percent + 0.5)) + "%";
    if (speed != impl_->speed) {
        impl_->speed = speed;
        impl_->update_title();
    }
}

void Frontend::key(const std::string& name, bool down) {
    const auto normalized = normalize(name);
    if (normalized == "MAGIC" || named_joy(normalized) || named_function(normalized)) {
        if (down) {
            impl_->special.insert(normalized);
        } else {
            impl_->special.erase(normalized);
        }
        return;
    }
    const auto chord = parse_key(normalized);
    if (down) {
        impl_->injected[normalized] = chord;
    } else {
        impl_->injected.erase(normalized);
    }
}

void Frontend::release_keys() {
    impl_->held.fill(false);
    impl_->injected.clear();
    impl_->special.clear();
}

void Frontend::configure(bool ps2, bool joystick) {
    impl_->ps2 = ps2;
    impl_->joy_enabled = joystick;
}

std::vector<uint8_t> Frontend::take_ps2() {
    std::vector<uint8_t> out;
    out.swap(impl_->ps2_bytes);
    return out;
}

uint16_t Frontend::joystick() const {
    return impl_->joy;
}

bool Frontend::magic() const {
    return impl_->magic;
}

void Frontend::poll(uint8_t rows[8], bool& quit, bool& reset, bool& paused) {
    reset = false;

    // Apply script changes before processing physical events. Sync after every
    // transition so a make and break in the same SDL queue are both transmitted.
    impl_->sync_ps2_keys();

    if (impl_->initialized) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
                quit = true;
            }
            if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
                impl_->held.fill(false);
                impl_->sync_ps2_keys();
            }
            if (event.type != SDL_EVENT_KEY_DOWN && event.type != SDL_EVENT_KEY_UP) {
                continue;
            }
            if (event.type == SDL_EVENT_KEY_DOWN && event.key.repeat) {
                continue;
            }
            const auto code = event.key.scancode;
            if (code >= 0 && static_cast<size_t>(code) < impl_->held.size()) {
                impl_->held[code] = event.type == SDL_EVENT_KEY_DOWN;
            }
            if (event.type != SDL_EVENT_KEY_DOWN) {
                impl_->sync_ps2_keys();
                continue;
            }
            switch (code) {
            case SDL_SCANCODE_F2:
                if (impl_->held[SDL_SCANCODE_LCTRL] || impl_->held[SDL_SCANCODE_RCTRL]) {
                    reset = true;
                    impl_->held[code] = false;
                }
                break;
            case SDL_SCANCODE_F3:
            case SDL_SCANCODE_PAUSE:
                paused = !paused;
                break;
            case SDL_SCANCODE_F10:
                if (impl_->held[SDL_SCANCODE_LCTRL] || impl_->held[SDL_SCANCODE_RCTRL]) {
                    quit = true;
                    impl_->held[code] = false;
                }
                break;
            case SDL_SCANCODE_F11:
                impl_->fullscreen = !impl_->fullscreen;
                if (!SDL_SetWindowFullscreen(impl_->window, impl_->fullscreen)) {
                    throw sdl_error("SDL_SetWindowFullscreen");
                }
                break;
            default:
                break;
            }
            impl_->sync_ps2_keys();
        }
        if (paused != impl_->last_paused) {
            impl_->last_paused = paused;
            impl_->speed = "--%";
            impl_->update_title();
        }
    }

    std::fill(rows, rows + 8, uint8_t{0x1f});
    impl_->joy = 0;
    if (impl_->joy_enabled) {
        for (unsigned i = 0; i < impl_->held.size(); ++i) {
            if (impl_->held[i]) {
                impl_->joy |= joy_code(SDL_Scancode(i));
            }
        }
        for (const auto& key : impl_->special) {
            impl_->joy |= named_joy(key);
        }
    }
    impl_->magic = !impl_->ps2 && (impl_->special.count("MAGIC") || impl_->held[SDL_SCANCODE_F5] ||
                                      impl_->special.count("F5"));
    const auto down = [this](SDL_Scancode code) {
        return impl_->held[code] && !(impl_->joy_enabled && joy_code(code));
    };
    if (impl_->ps2) {
        return;
    }
    for (const auto& binding : bindings) {
        if (down(binding.scancode)) {
            press(rows, binding.row * 5 + binding.column);
        }
    }
    const bool shift = down(SDL_SCANCODE_LSHIFT) || down(SDL_SCANCODE_RSHIFT);
    bool punctuation = false;
    const auto punct = [&](SDL_Scancode code, uint8_t normal, uint8_t shifted) {
        if (!down(code)) {
            return;
        }
        punctuation = true;
        press(rows, Chord{symbol, shift ? shifted : normal});
    };
    // PC punctuation produces Spectrum Symbol Shift chords. Consume PC Shift
    // for these keys so '+' does not also press Spectrum Caps Shift.
    punct(SDL_SCANCODE_MINUS, 6 * 5 + 3, 4 * 5);
    punct(SDL_SCANCODE_EQUALS, 6 * 5 + 1, 6 * 5 + 2);
    punct(SDL_SCANCODE_COMMA, 7 * 5 + 3, 2 * 5 + 3);
    punct(SDL_SCANCODE_PERIOD, 7 * 5 + 2, 2 * 5 + 4);
    punct(SDL_SCANCODE_SLASH, 0 * 5 + 4, 0 * 5 + 3);
    punct(SDL_SCANCODE_SEMICOLON, 5 * 5 + 1, 0 * 5 + 1);
    punct(SDL_SCANCODE_APOSTROPHE, 4 * 5 + 3, 5 * 5);
    if (shift && !punctuation) {
        press(rows, caps);
    }
    if (down(SDL_SCANCODE_LCTRL) || down(SDL_SCANCODE_RCTRL) || down(SDL_SCANCODE_LALT) ||
        down(SDL_SCANCODE_RALT)) {
        press(rows, symbol);
    }
    if (down(SDL_SCANCODE_KP_ENTER)) {
        press(rows, 6 * 5);
    }
    if (down(SDL_SCANCODE_LEFT)) {
        press(rows, Chord{caps, 3 * 5 + 4});
    }
    if (down(SDL_SCANCODE_DOWN)) {
        press(rows, Chord{caps, 4 * 5 + 4});
    }
    if (down(SDL_SCANCODE_UP)) {
        press(rows, Chord{caps, 4 * 5 + 3});
    }
    if (down(SDL_SCANCODE_RIGHT)) {
        press(rows, Chord{caps, 4 * 5 + 2});
    }
    if (down(SDL_SCANCODE_BACKSPACE) || down(SDL_SCANCODE_DELETE)) {
        press(rows, Chord{caps, 4 * 5});
    }
    if (down(SDL_SCANCODE_ESCAPE)) {
        press(rows, Chord{caps, 7 * 5});
    }
    if (down(SDL_SCANCODE_TAB)) {
        press(rows, Chord{caps, symbol});
    }
    if (down(SDL_SCANCODE_CAPSLOCK)) {
        press(rows, Chord{caps, 3 * 5 + 1});
    }
    if (down(SDL_SCANCODE_KP_PLUS)) {
        press(rows, Chord{symbol, 6 * 5 + 2});
    }
    if (down(SDL_SCANCODE_KP_MINUS)) {
        press(rows, Chord{symbol, 6 * 5 + 3});
    }
    if (down(SDL_SCANCODE_KP_MULTIPLY)) {
        press(rows, Chord{symbol, 7 * 5 + 4});
    }
    if (down(SDL_SCANCODE_KP_DIVIDE)) {
        press(rows, Chord{symbol, 0 * 5 + 4});
    }
    for (const auto& entry : impl_->injected) {
        press(rows, entry.second);
    }
}

void Frontend::present(const uint32_t* pixels, int width, int height) {
    if (!impl_->initialized) {
        return;
    }
    if (!pixels || width <= 0 || height <= 0) {
        throw std::invalid_argument("Invalid video frame");
    }
    if (!impl_->texture || width != impl_->texture_width || height != impl_->texture_height) {
        if (impl_->texture) {
            SDL_DestroyTexture(impl_->texture);
        }
        impl_->texture = SDL_CreateTexture(
            impl_->renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, width, height);
        if (!impl_->texture) {
            throw sdl_error("SDL_CreateTexture");
        }
        impl_->texture_width = width;
        impl_->texture_height = height;
        if (!SDL_SetTextureScaleMode(impl_->texture, SDL_SCALEMODE_NEAREST) ||
            !SDL_SetTextureBlendMode(impl_->texture, SDL_BLENDMODE_NONE) ||
            !SDL_SetRenderLogicalPresentation(
                impl_->renderer, width, height, SDL_LOGICAL_PRESENTATION_LETTERBOX)) {
            throw sdl_error("SDL texture configuration");
        }
    }
    if (!SDL_UpdateTexture(impl_->texture, nullptr, pixels, width * sizeof(uint32_t)) ||
        !SDL_RenderClear(impl_->renderer) ||
        !SDL_RenderTexture(impl_->renderer, impl_->texture, nullptr, nullptr) ||
        !SDL_RenderPresent(impl_->renderer)) {
        throw sdl_error("SDL frame presentation");
    }
}
