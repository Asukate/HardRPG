// src/vita-key-alias.h: keyboard-only games keep every key RPG Maker gives a button, and a
// script that asks for several keys of one button gets one press, not two.
#include "vita-key-alias.h"
#include <cstdio>
#include <cstdlib>
#include <map>
#include <vector>

struct Btn { enum { Down = 2, Left = 4, Right = 6, Up = 8, A = 11, B = 12, C = 13, L = 17, R = 18 }; };
typedef hardrpg::VitaKeyAliases<Btn> Keys;
static int n;
#define CHECK(x) do { ++n; if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

// Essentials' own reader: goes through a button's keys, stops at the first one that is down,
// and counts a press when that key was not down the last time it was asked.
static int presses(int rgss, std::vector<unsigned> list, int button) {
    Keys k; std::map<unsigned, bool> was; int count = 0;
    for (int frame = 0; frame < 20; ++frame) {
        const bool held = frame >= 5 && frame < 12;
        for (unsigned key : list) {
            const bool ours = k.button(key, rgss, false) == button; // asked every frame
            const bool down = held && ours;
            const bool edge = down && !was[key];
            was[key] = down;
            if (edge) { ++count; break; }
        }
    }
    return count;
}

int main() {
    // a game that asks for one key only: each of them works, on every RGSS version
    for (int rgss : {1, 2, 3}) {
        for (unsigned key : {0x0du, 0x20u, (unsigned)'C'}) CHECK(Keys().button(key, rgss, false) == Btn::C);
        for (unsigned key : {0x1bu, (unsigned)'X', 0x60u}) CHECK(Keys().button(key, rgss, false) == Btn::B);
        for (unsigned key : {0x10u, 0xa0u, 0xa1u}) CHECK(Keys().button(key, rgss, false) == Btn::A);
        CHECK(Keys().button('Z', rgss, false) == (rgss == 1 ? Btn::A : Btn::C));
        CHECK(Keys().button(0x25, rgss, false) == Btn::Left && Keys().button(0x28, rgss, false) == Btn::Down);
        CHECK(Keys().button('W', rgss, false) == 0 && Keys().button(0, rgss, false) == 0);
        // several keys of one button, in any order: one press
        CHECK(presses(rgss, {'C', 0x0d, 0x20}, Btn::C) == 1);
        CHECK(presses(rgss, {0x20, 'C'}, Btn::C) == 1);
        CHECK(presses(rgss, {'X', 0x1b}, Btn::B) == 1);
        CHECK(presses(rgss, {0x0d}, Btn::C) == 1);
        // whole keyboard: all of them, whatever was asked before
        Keys k; k.button(0x0d, rgss, false);
        CHECK(k.button(0x20, rgss, true) == Btn::C && k.button('C', rgss, true) == Btn::C && k.button(0x0d, rgss, true) == Btn::C);
        CHECK(k.button(0x20, rgss, false) == 0);
    }
    std::printf("vita-key-alias: %d checks passed\n", n);
}
