// Copyright (c) 2026 Dang Khoa. All rights reserved.
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace demo {
enum Scenario { NORMAL = 0, LOW_FL, HOT_RR };
struct Wheels { uint8_t p[4]; uint8_t t[4]; };
inline Wheels readings(Scenario s) {
    Wheels w = {{23, 24, 25, 26}, {30, 31, 32, 33}}; // FL FR RL RR
    if (s == LOW_FL) w.p[0] = 14;
    if (s == HOT_RR) w.t[3] = 90;
    return w;
}
inline size_t thaco(uint8_t *b, const Wheels &w, bool temperature, Scenario s) {
    b[0] = 0x55; b[1] = 0xaa;
    b[2] = temperature ? 0x77 : s == LOW_FL ? 0x14 : s == HOT_RR ? 0x84 : 0;
    b[3] = temperature ? 0x88 : 0x11;
    for (int i = 0; i < 4; ++i) b[4+i] = temperature ? w.t[i] : w.p[i];
    unsigned sum = 234; // app's unusual modulo-255 complement, PROTOCOL.md
    for (int i = 2; i < 8; ++i) sum += b[i];
    while (sum > 255) sum -= 255;
    b[8] = static_cast<uint8_t>(~sum);
    return 9;
}
inline size_t icar(uint8_t *b, const Wheels &w, unsigned slot) {
    if (slot >= 4) return 0;
    // iOS ICAR TPMS 1.1 routes fc0801 to its tyre update handler.
    b[0] = 0xfc; b[1] = 8; b[2] = 1; b[3] = slot+1; b[4] = 0;
    b[5] = w.p[slot]; b[6] = w.t[slot]; b[7] = 30; b[8] = 0; // iOS battery display input
    uint8_t sum = 0;
    for (int i = 0; i < 9; ++i) sum ^= b[i];
    b[9] = sum;
    return 10;
}
inline size_t mai(uint8_t *b, const Wheels &w, const uint8_t *macLE, Scenario s) {
    // 0x1234 is a TEST placeholder, not the real manufacturer's company ID.
    b[0] = 0x34; b[1] = 0x12;
    for (int i = 0; i < 6; ++i) b[2+i] = macLE[i];
    const unsigned slots[4] = {0, 1, 3, 2}; // APK order FL FR RR RL
    for (unsigned r = 0; r < 4; ++r) {
        unsigned k = slots[r], o = 8 + 4*r;
        b[o] = w.p[k]; b[o+1] = w.t[k]; b[o+2] = 0;
        b[o+3] = r;
        if (s == LOW_FL && k == 0) b[o+3] |= 0x10;
        if (s == HOT_RR && k == 3) b[o+3] |= 0x20;
    }
    return 24; // Fits in the primary advertisement, no scan response needed.
}
} // namespace demo
