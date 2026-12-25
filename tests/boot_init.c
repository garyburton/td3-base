#include "td3.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EE_LEN 65536u

static int fail(const char *m) { fprintf(stderr, "DIFF boot_init: %s\n", m); return 1; }

int main(void)
{
    static uint8_t ee[EE_LEN], ee2[EE_LEN];
    memset(ee, 0xff, sizeof ee);

    int r = td3_boot_init_eeprom(ee, sizeof ee, 0x12345678u);
    if (r != 1) return fail("blank init return");

    static const uint8_t def[TD3_SETTINGS_BYTES] = {
        0xa5, 0x00, 0x00, 0x0c, 0x02, 0x02, 0xff, 0x00, 0x01, 0x60, 0x02, 0x00
    };
    if (memcmp(ee + TD3_SETTINGS_ADDR, def, TD3_SETTINGS_BYTES) != 0)
        return fail("default settings block");
    for (unsigned i = TD3_SETTINGS_ADDR + TD3_SETTINGS_BYTES; i < 0x3100u; i++)
        if (ee[i] != 0xff) return fail("bytes after settings modified");
    for (unsigned i = 0x1000u; i < 0x16ffu; i++)
        if (ee[i] != 0xff) return fail("track area modified");

    for (unsigned b = 0; b < 64u; b++) {
        const uint8_t *p = ee + b * 0x40u;
        if (p[0] != 0) return fail("pattern flag");
        if (p[0x31] > 1) return fail("triplet");
        unsigned steps = p[0x32];
        if (steps != 12u && steps != 16u) return fail("steps");
        if (!((steps == 12u && p[0x31] == 1u) || (steps == 16u && p[0x31] == 0u)))
            return fail("triplet/steps pairing");
        if (p[0x33] != 0) return fail("byte33");
        for (unsigned i = 1; i <= 16u; i++)
            if (p[i] < 0x0cu || p[i] > 0x30u) return fail("pitch range");
        for (unsigned i = 0x11u; i <= 0x30u; i++)
            if (p[i] > 1u) return fail("accent/slide bit");
        uint16_t mask = (uint16_t)(p[0x34] | ((uint16_t)p[0x35] << 8));
        uint16_t rest = (uint16_t)(p[0x36] | ((uint16_t)p[0x37] << 8));
        if ((mask & 1u) == 0u || (rest & 1u) != 0u) return fail("step 0 note");
        for (unsigned i = 0; i < 64u; i++)
            if (p[i] != 0xff && i >= 0x38u) return fail("trailing pattern bytes");
        if (p[0x38] != 0xff || p[0x3f] != 0xff) return fail("trailing bytes modified");
    }

    memcpy(ee2, ee, sizeof ee);
    if (td3_boot_init_eeprom(ee2, sizeof ee2, 0x12345678u) != 0)
        return fail("re-init return");
    if (memcmp(ee, ee2, sizeof ee) != 0) return fail("non-idempotent");

    memset(ee2, 0xff, sizeof ee2);
    if (td3_boot_init_eeprom(ee2, sizeof ee2, 0x12345678u) != 1)
        return fail("re-init blank return");
    if (memcmp(ee, ee2, sizeof ee) != 0) return fail("determinism");
    memset(ee2, 0xff, sizeof ee2);
    if (td3_boot_init_eeprom(ee2, sizeof ee2, 0x87654321u) != 1)
        return fail("alt seed return");
    if (memcmp(ee, ee2, sizeof ee) == 0) return fail("seed independence");

    puts("MATCH boot_init");
    return 0;
}
