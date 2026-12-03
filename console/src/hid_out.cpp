#include "hid_out.h"

#include <USB.h>
#include <USBHIDConsumerControl.h>
#include <USBHIDKeyboard.h>

namespace hid_out {
namespace {

USBHIDKeyboard s_kbd;
USBHIDConsumerControl s_cc;

}  // namespace

void begin() {
    s_kbd.begin();
    s_cc.begin();
    USB.productName("P2 Console");
    USB.manufacturerName("P1 project");
    USB.begin();
}

bool connected() { return static_cast<bool>(USB); }

bool press(const keymap::Action& a) {
    if (!connected()) return false;
    switch (a.kind) {
        case keymap::Kind::Key: return s_kbd.pressRaw(static_cast<uint8_t>(a.code)) != 0;
        case keymap::Kind::Consumer: return s_cc.press(a.code) != 0;
        default: return false;
    }
}

bool release(const keymap::Action& a) {
    if (!connected()) return false;
    switch (a.kind) {
        case keymap::Kind::Key: return s_kbd.releaseRaw(static_cast<uint8_t>(a.code)) != 0;
        case keymap::Kind::Consumer: return s_cc.release() != 0;
        default: return false;
    }
}

bool tap(const keymap::Action& a) {
    const bool ok = press(a);
    release(a);
    return ok;
}

void releaseAll() {
    if (!connected()) return;
    s_kbd.releaseAll();
    s_cc.release();
}

}  // namespace hid_out
