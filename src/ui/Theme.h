// overhead's palette (its screens' ensureColors(): settings_screen.cpp,
// wifi_screen.cpp, location_screen.cpp), as RGB565 constants.
#pragma once

#include <stdint.h>

namespace theme {

constexpr uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) {
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

constexpr uint16_t BG = rgb(0x10, 0x14, 0x18);
constexpr uint16_t WHITE = rgb(0xFF, 0xFF, 0xFF);
constexpr uint16_t GREY = rgb(0xBB, 0xBB, 0xBB);
constexpr uint16_t DIM = rgb(0x88, 0x91, 0x9B);
constexpr uint16_t BTN = rgb(0x2C, 0x3E, 0x50);
constexpr uint16_t ON = rgb(0x27, 0xAE, 0x60);
constexpr uint16_t OFF = rgb(0x30, 0x36, 0x3D);
constexpr uint16_t TRACK = rgb(0x30, 0x36, 0x3D);
constexpr uint16_t KNOB = rgb(0x29, 0x80, 0xB9);
constexpr uint16_t BORDER = rgb(0x44, 0x44, 0x44);
constexpr uint16_t ERROR = rgb(0xFF, 0x4D, 0x4D);
constexpr uint16_t AMBER = rgb(0xF3, 0x9C, 0x12);
// A button with nothing behind it for now: outlined, its label in this (overhead's radar
// colorDisabled), so it reads as there but unavailable.
constexpr uint16_t GREYED = rgb(0x4A, 0x55, 0x50);

}  // namespace theme
