#include "../port/renderer/shaders/sample_channels.h"
#include <stdio.h>

#define SHADER(body) "ps_5_0\ndcl_resource_texture2d (float,float,float,float) t0\n" body "\nret\n"
#define SAMPLE "sample_indexable(texture2d)(float,float,float,float) "

int main(void)
{
    static const struct {
        const char* shader;
        unsigned expected;
    } cases[] = {
        {SHADER(SAMPLE "r1.xyz, r0.zwzz, t0.xyzw, s0"), 7},
        {SHADER(SAMPLE "r1.w, r0.xyxx, t0.xyzw, s1"), 8},
        {SHADER(SAMPLE "r1.x, r0.xyxx, t0.xyzw, s0\n"
                SAMPLE "r2.w, r0.xyxx, t0.xyzw, s0"), 9},
        {SHADER(SAMPLE "r1.xyz, r0.zwzz, t0.wxyz, s0"), 15},
        {SHADER(SAMPLE "r1.xyz, r0.zwzz, t0.xyzw, s0\n"
                "gather4 r1.xyzw, r0.xyxx, t0.w, s0"), 15},
        {SHADER(SAMPLE "r1.xyz, r0.zwzz, t0.xyzw, s0\n"
                "ld r2.xyzw, r3.xyzw, t[r4.x].xyzw"), 15},
        {SHADER(SAMPLE "r1.xyz, r0.zwzz, t10.xyzw, s0"), 15},
        {SHADER("// sample r1.xyz, r0.xyxx, t0.xyzw, s0"), 15},
        {SHADER(SAMPLE "r1.xyz, r0.zwzz, t0.xyzw, s0\n"
                SAMPLE "r2.w, r0.zwzz, t10.xyzw, s1"), 7},
        {NULL, 15},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        unsigned result = port_sampled_channels(cases[i].shader, 0);
        if (result != cases[i].expected) {
            fprintf(stderr, "Case %zu returned %u, expected %u\n", i, result, cases[i].expected);
            return 1;
        }
    }
    puts("10 shader channel checks passed");
    return 0;
}
