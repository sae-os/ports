#include <aquamarine/backend/Saeos.hpp>
#include <array>

using namespace Aquamarine;
using namespace Hyprutils::Memory;
using namespace Hyprutils::Math;

// Set 1 scancodes, with bit 8 for the E0 prefix, to evdev key codes. Without the prefix they are equal.
static uint32_t toEvdev(uint32_t scancode) {
    if (!(scancode & 0x100))
        return scancode & 0x7f;

    switch (scancode & 0x7f) {
        case 0x10: return 165; // KEY_PREVIOUSSONG
        case 0x19: return 163; // KEY_NEXTSONG
        case 0x1c: return 96;  // KEY_KPENTER
        case 0x1d: return 97;  // KEY_RIGHTCTRL
        case 0x20: return 113; // KEY_MUTE
        case 0x22: return 164; // KEY_PLAYPAUSE
        case 0x24: return 166; // KEY_STOPCD
        case 0x2e: return 114; // KEY_VOLUMEDOWN
        case 0x30: return 115; // KEY_VOLUMEUP
        case 0x35: return 98;  // KEY_KPSLASH
        case 0x37: return 99;  // KEY_SYSRQ
        case 0x38: return 100; // KEY_RIGHTALT
        case 0x47: return 102; // KEY_HOME
        case 0x48: return 103; // KEY_UP
        case 0x49: return 104; // KEY_PAGEUP
        case 0x4b: return 105; // KEY_LEFT
        case 0x4d: return 106; // KEY_RIGHT
        case 0x4f: return 107; // KEY_END
        case 0x50: return 108; // KEY_DOWN
        case 0x51: return 109; // KEY_PAGEDOWN
        case 0x52: return 110; // KEY_INSERT
        case 0x53: return 111; // KEY_DELETE
        case 0x5b: return 125; // KEY_LEFTMETA
        case 0x5c: return 126; // KEY_RIGHTMETA
        case 0x5d: return 127; // KEY_COMPOSE
        default: return 0;
    }
}

const std::string& Aquamarine::CSaeosKeyboard::getName() {
    static const std::string NAME = "saeos-keyboard";
    return NAME;
}

const std::string& Aquamarine::CSaeosPointer::getName() {
    static const std::string NAME = "saeos-pointer";
    return NAME;
}

void Aquamarine::CSaeosBackend::handleKey(uint64_t when, uint32_t scancode, bool pressed) {
    const uint32_t KEY = toEvdev(scancode);
    if (!KEY || !keyboard)
        return;

    // The keyboard repeats held keys, but consumers repeat keys themselves.
    if (pressed ? !keyboard->pressed.emplace(KEY).second : !keyboard->pressed.erase(KEY))
        return;

    keyboard->events.key.emit(IKeyboard::SKeyEvent{.timeMs = (uint32_t)(when / 1000000), .key = KEY, .pressed = pressed});
}

void Aquamarine::CSaeosBackend::handlePointer(uint64_t when, int32_t dx, int32_t dy, uint32_t buttons) {
    static constexpr std::array<uint32_t, 3> CODES = {0x110, 0x111, 0x112}; // BTN_LEFT, BTN_RIGHT, BTN_MIDDLE

    if (!pointer)
        return;

    const uint32_t TIME    = when / 1000000;
    const uint32_t CHANGED = std::exchange(pointer->buttons, buttons) ^ buttons;

    if (dx || dy) {
        const Vector2D DELTA = {(double)dx, (double)dy};
        pointer->events.move.emit(IPointer::SMoveEvent{.timeMs = TIME, .delta = DELTA, .unaccel = DELTA});
    }

    for (size_t i = 0; i < CODES.size(); ++i) {
        if (CHANGED & (1U << i))
            pointer->events.button.emit(IPointer::SButtonEvent{.timeMs = TIME, .button = CODES[i], .pressed = (buttons & (1U << i)) != 0});
    }

    if (dx || dy || CHANGED)
        pointer->events.frame.emit();
}

void Aquamarine::CSaeosBackend::handlePosition(uint64_t when, uint32_t x, uint32_t y, uint32_t buttons) {
    if (!pointer)
        return;

    pointer->events.warp.emit(IPointer::SWarpEvent{.timeMs = (uint32_t)(when / 1000000), .absolute = {x / 65535.0, y / 65535.0}});
    if (pointer->buttons == buttons)
        pointer->events.frame.emit();
    else
        handlePointer(when, 0, 0, buttons);
}

// Releases went missing, so make them up.
void Aquamarine::CSaeosBackend::resetInput(uint64_t when) {
    if (keyboard) {
        for (const auto& k : std::exchange(keyboard->pressed, {})) {
            keyboard->events.key.emit(IKeyboard::SKeyEvent{.timeMs = (uint32_t)(when / 1000000), .key = k, .pressed = false});
        }
    }
    handlePointer(when, 0, 0, 0);
}
