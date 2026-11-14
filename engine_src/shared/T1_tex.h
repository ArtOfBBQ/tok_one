#ifndef T1_TEX_H
#define T1_TEX_H

#include "T1_stdint.h"

#include "T1_types_public.h"

/*
How T1 keeps textures, its own business: each T1Tex is a slice of a texture
array of images of one size, at most T1_TEXARRAYS_CAP arrays (each bound to
every pass, see T1_types_gpucpu.h) of T1_TEX_SLICES_CAP slices. A T1Tex packs
the array index (5 bits, so T1_TEXARRAYS_CAP <= 32) and the slice index (11
bits, so T1_TEX_SLICES_CAP <= 2048) into 16 bits
*/
#define T1_TEXARRAYS_CAP 29
// (WebGPU's guaranteed most layers an array: the same on every platform)
#define T1_TEX_SLICES_CAP 256
/*
The array the alpha-only textures (T1_tex_new_a8()) are in, the last: one
size of them at a time. The shaders' sampling knows it by this index (it
reads its red as alpha, white), so the other textures pay nothing for it
*/
#define T1_A8_TEXARRAY 28
#if T1_A8_TEXARRAY != T1_TEXARRAYS_CAP - 1
#error "T1_A8_TEXARRAY is the last texture array"
#endif
// the cap as text, for the shaders' preludes
#define T1_TEX_STR_(x) #x
#define T1_TEX_STR(x) T1_TEX_STR_(x)
s16 T1_tex_to_array_i(T1Tex tex);
s16 T1_tex_to_slice_i(T1Tex tex);
void T1_tex_set_array_i(T1Tex * recip, s16 newval);

void T1_tex_set_slice_i(T1Tex * recip, s16 newval);

#endif // T1_TEX_H
