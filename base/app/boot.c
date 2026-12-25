/* Blank-EEPROM boot initialisation (stock FUN_0800ACFC / FUN_08006E98 / FUN_0800AC78).
 *
 * The stock firmware fills the 64 pattern blocks with random material seeded from
 * SysTick/unique-id timing, then writes the default settings block when the magic byte
 * at 0x3080 is not 0xA5.  Clean-room code uses a deterministic xorshift32 seed so the
 * result is reproducible; the exact random bytes differ from a hardware first boot.
 */
#include "td3.h"
#include <string.h>

static const uint8_t k_default_settings[TD3_SETTINGS_BYTES] = {
    0xa5, 0x00, 0x00, 0x0c, 0x02, 0x02, 0xff, 0x00, 0x01, 0x60, 0x02, 0x00
};

static uint32_t rng_next(uint32_t *s)
{
    uint32_t x = *s ? *s : 0x6d2b79f5u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

static void gen_pattern(uint8_t *p, uint32_t *rng)
{
    memset(p, 0, 0x38);
    p[0] = 0; /* pattern flag */

    uint32_t r = rng_next(rng);
    unsigned steps = (r % 5u == 0u) ? 12u : 16u;
    p[0x31] = (steps == 12u) ? 1u : 0u;
    p[0x32] = (uint8_t)steps;

    /* Pitches: C..C' (0x0c..0x30), with occasional octave/fifth neighbour moves. */
    uint8_t root = (uint8_t)(0x0c + (rng_next(rng) % 25u));
    for (unsigned i = 0; i < 16; i++) {
        int n = root;
        uint32_t m = rng_next(rng);
        if (i && (m % 5u == 0u)) {
            if (m & 1u) n += 7;
            else n -= 5;
        }
        if (n < 0x0c) n = 0x0c;
        if (n > 0x30) n = 0x30;
        p[1 + i] = (uint8_t)n;
        p[0x11 + i] = (uint8_t)((rng_next(rng) % 5u) < 2u); /* accent */
        p[0x21 + i] = (uint8_t)((rng_next(rng) % 7u) == 0u); /* slide */
    }

    uint16_t mask = 0, rest = 0;
    for (unsigned i = 0; i < steps; i++) {
        mask |= (uint16_t)(1u << i);
        if (i != 0 && (rng_next(rng) % 5u) == 0u) rest |= (uint16_t)(1u << i);
    }
    /* Step 0 always starts a note (no rest), and never leave a pattern mask empty. */
    mask |= 1u;
    rest &= (uint16_t)~1u;
    p[0x33] = 0;
    p[0x34] = (uint8_t)(mask & 0xffu);
    p[0x35] = (uint8_t)(mask >> 8);
    p[0x36] = (uint8_t)(rest & 0xffu);
    p[0x37] = (uint8_t)(rest >> 8);
}

int td3_boot_init_eeprom(uint8_t *eeprom, size_t len, uint32_t seed)
{
    if (!eeprom || len < TD3_SETTINGS_ADDR + TD3_SETTINGS_BYTES) return -1;
    if (eeprom[TD3_SETTINGS_ADDR] == 0xa5) return 0; /* already initialised */

    uint32_t rng = seed ? seed : 0x13579bdfu;
    for (unsigned i = 0; i < 64u; i++)
        gen_pattern(eeprom + i * 0x40u, &rng);

    memcpy(eeprom + TD3_SETTINGS_ADDR, k_default_settings, TD3_SETTINGS_BYTES);
    return 1;
}
