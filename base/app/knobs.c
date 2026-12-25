/* Panel knob decoders (ADC averages -> TEMPO / GROUP / MODE).
 * Formulas from firmware 1.3.7: FUN_08007908 (tempo), FUN_0800798C (group), 0x08007820 (mode).
 * SPDX-License-Identifier: MPL-2.0
 */
#include "td3.h"

uint16_t td3_decode_bpm(uint32_t v)
{
    if (v < 0x1e) return 40;
    if (v < 0x7f0) return (uint16_t)(40u + (v * 80u) / 2002u);
    return (uint16_t)(120u + ((v - 0x7f0u) * 180u) / 2033u);
}

uint8_t td3_decode_group(uint32_t v)
{
    if (v < 0x300u) return 0;
    if (v < 0x500u) return 1;
    if (v < 0x6ffu) return 2;
    if (v < 0x8feu) return 3;
    if (v < 0xafdu) return 4;
    if (v < 0xcfcu) return 5;
    return 6;
}

uint8_t td3_decode_mode(uint32_t v)
{
    if (v < 0x4a0u) return TD3_MODE_PATTERN_WRITE;
    if (v < 0x7a0u) return TD3_MODE_PATTERN_PLAY;
    if (v < 0xb00u) return TD3_MODE_TRACK_PLAY;
    return TD3_MODE_TRACK_WRITE;
}
