#pragma once
/* Which Vita button answers a Win32 virtual key, for games that read the keyboard
 * themselves (GetAsyncKeyState, GetKeyState, GetKeyboardState).
 *
 * RPG Maker's default layout gives a button several keys (Enter, Space, C and, from VX
 * on, Z confirm). A script that asks for each of them in turn and keeps an "it was
 * down" note per key fires twice when two of them answer one press: it stops at the
 * first key that is down, and the next key looks newly pressed a frame later. A script
 * that only ever asks for Space or Z needs that key to answer. So of the keys a game
 * has asked for one by one, only the first in the lists below answers for the button. A
 * read of the whole keyboard sees all of them change together and gets them all.
 * Letters a game may also use to walk (WASD, Q) are left out. */
#include <cstdint>

namespace hardrpg {

template <class Btn>
struct VitaKeyAliases {
    enum { kMax = 5 };
    struct Row { int button; unsigned char keys[kMax]; };

    /* The button this key stands for, 0 for none. whole: part of a whole keyboard read. */
    int button(unsigned int key, int rgss, bool whole)
    {
        const Row *r = rows(rgss);
        for (int i = 0; i < kRows; ++i)
            for (int k = 0; k < kMax && r[i].keys[k]; ++k)
                if (r[i].keys[k] == key) {
                    if (whole)
                        return r[i].button;
                    asked[i] |= (uint8_t)(1u << k);
                    return (asked[i] & ((1u << k) - 1)) ? 0 : r[i].button;
                }
        return 0;
    }

private:
    enum { kRows = 9 };
    uint8_t asked[kRows] = {};

    static const Row *rows(int rgss)
    {
        static const Row xp[kRows] = {
            {Btn::C, {0x0d, 0x20, 'C'}}, {Btn::B, {0x1b, 'X', 0x60}}, {Btn::A, {'Z', 0x10, 0xa0, 0xa1}},
            {Btn::L, {0x21}}, {Btn::R, {0x22}},
            {Btn::Left, {0x25}}, {Btn::Up, {0x26}}, {Btn::Right, {0x27}}, {Btn::Down, {0x28}}};
        static const Row vx[kRows] = {
            {Btn::C, {0x0d, 0x20, 'C', 'Z'}}, {Btn::B, {0x1b, 'X', 0x60}}, {Btn::A, {0x10, 0xa0, 0xa1}},
            {Btn::L, {0x21}}, {Btn::R, {0x22}},
            {Btn::Left, {0x25}}, {Btn::Up, {0x26}}, {Btn::Right, {0x27}}, {Btn::Down, {0x28}}};
        return rgss == 1 ? xp : vx;
    }
};

}
