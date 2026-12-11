#ifndef T1_TEX_H
#define T1_TEX_H

#include "T1_stdint.h"

#include "T1_types_public.h"

// A T1Tex packs the array index in 5 bits, the slice in 11: caps at most 32, 2048
#define T1_TEXARRAYS_CAP 29
// WebGPU guarantees only 256 layers an array
#define T1_TEX_SLICES_CAP 256
#define T1_A8_TEXARRAY 28
#if T1_A8_TEXARRAY != T1_TEXARRAYS_CAP - 1
#error "T1_A8_TEXARRAY is the last texture array"
#endif
#define T1_TEX_STR_(x) #x
#define T1_TEX_STR(x) T1_TEX_STR_(x)
s16 T1_tex_to_array_i(T1Tex tex);
s16 T1_tex_to_slice_i(T1Tex tex);
void T1_tex_set_array_i(T1Tex * recip, s16 newval);

void T1_tex_set_slice_i(T1Tex * recip, s16 newval);

#endif // T1_TEX_H
