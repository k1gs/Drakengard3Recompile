/* Only narrow a texture read when every reference in the compiler's SM5
 * disassembly is a literal 2D sample with an explicit result mask. */
#ifndef PORT_RENDERER_SAMPLE_CHANNELS_H
#define PORT_RENDERER_SAMPLE_CHANNELS_H

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static unsigned port_sampled_channels(const char* assembly, unsigned unit)
{
    const char opcode[] = "sample_indexable(texture2d)(float,float,float,float) ";
    const char declaration[] = "dcl_resource_texture2d (float,float,float,float) ";
    int profile = 0, declared = 0, returned = 0;
    unsigned mask = 0;
    if (!assembly || unit >= 16) return 15;

    while (*assembly) {
        size_t len = strcspn(assembly, "\n");
        const char* line = assembly;
        assembly += len;
        if (*assembly) ++assembly;
        while (len && isspace((unsigned char)*line)) { ++line; --len; }
        while (len && isspace((unsigned char)line[len - 1])) --len;
        if (!len || (len >= 2 && !memcmp(line, "//", 2))) continue;
        if (len == 6 && !memcmp(line, "ps_5_0", 6)) { profile = 1; continue; }
        if (len == 3 && !memcmp(line, "ret", 3)) { returned = 1; continue; }
        if (!profile || len >= 512) return 15;

        char instruction[512];
        memcpy(instruction, line, len);
        instruction[len] = 0;
        for (const char* reg = instruction; (reg = strchr(reg, 't')) != NULL; ++reg) {
            if (reg != instruction && (isalnum((unsigned char)reg[-1]) || reg[-1] == '_')) continue;
            if (reg[1] == '[') return 15;
            if (!isdigit((unsigned char)reg[1])) continue;
            char* suffix;
            unsigned long index = strtoul(reg + 1, &suffix, 10);
            if (*suffix == '[') return 15; /* A relative operand can name any unit. */
            if (index != unit) continue;
            if (!strncmp(instruction, declaration, sizeof(declaration) - 1) &&
                reg == instruction + sizeof(declaration) - 1 && !*suffix) {
                declared = 1;
                continue;
            }
            if (strncmp(instruction, opcode, sizeof(opcode) - 1)) return 15;
            const char* dst = instruction + sizeof(opcode) - 1;
            if ((*dst != 'r' && *dst != 'o') || !isdigit((unsigned char)dst[1])) return 15;
            ++dst;
            while (isdigit((unsigned char)*dst)) ++dst;
            if (*dst++ != '.') return 15;
            unsigned lanes = 0;
            const char* components = "xyzw";
            while (*dst && *dst != ',') {
                const char* component = strchr(components, *dst++);
                if (!component) return 15;
                lanes |= 1u << (unsigned)(component - components);
            }
            if (!lanes || *dst != ',') return 15;
            const char* coord_end = strchr(dst + 1, ',');
            if (!coord_end || coord_end + 2 != reg || coord_end[1] != ' ') return 15;
            /* Nonidentity resource swizzles remain fully observable. */
            if (strncmp(suffix, ".xyzw, s", 8) || !isdigit((unsigned char)suffix[8])) return 15;
            const char* end = suffix + 8;
            while (isdigit((unsigned char)*end)) ++end;
            if (*end) return 15;
            mask |= lanes;
        }
    }
    return declared && returned && mask ? mask : 15;
}
#endif
