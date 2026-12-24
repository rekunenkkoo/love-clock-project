// The turning heart, packed. 49 pictures = a quarter of a circle; the other pictures are their mirror images.
// How it is packed: see tools/make_heart.cpp. How it is unpacked: drawHeart() in love_clock.ino.
#pragma once
#include <stdint.h>
const int HEART_FRAMES = 96;
extern const uint32_t heartStart[];
extern const uint8_t heartData[];
