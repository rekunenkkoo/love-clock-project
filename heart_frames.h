// 96 ready pictures of the heart turning half a circle (then it looks the same again).
// Each picture = 108 rows. A row = first column | length << 8, then its pixels.
// Each pixel  = light (7 bits) | shine (5 bits) | alpha (4 bits, soft edges). The clock adds the colour.
#pragma once
#include <stdint.h>
const int HEART_FRAMES = 96;
extern const uint32_t heartStart[];
extern const uint16_t heartData[];
