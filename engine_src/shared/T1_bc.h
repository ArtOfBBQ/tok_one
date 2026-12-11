#ifndef T1_BC_H
#define T1_BC_H

#include "T1_stdint.h"

#define T1_BC3_BLOCK_BYTES 16
#define T1_BC1_BLOCK_BYTES 8

void T1_bc_decode(
    const u8 * restrict blocks,
    const u32 width,
    const u32 height,
    const b8 bc3,
    u8 * restrict rgba);

#endif // T1_BC_H
