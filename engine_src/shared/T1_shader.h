#ifndef T1_SHADER_H
#define T1_SHADER_H

#include "T1_stdint.h"

void T1_shader_check(
    const c8 * shader_source,
    u8 * good,
    c8 * error_recip,
    u32 error_recip_cap);

void T1_shader_to_glsl(
    const c8 * shader_source,
    c8 * recip,
    u32 recip_cap,
    u8 * good,
    c8 * error_recip,
    u32 error_recip_cap);

void T1_shader_to_hlsl(
    const c8 * shader_source,
    c8 * recip,
    u32 recip_cap,
    u8 * good,
    c8 * error_recip,
    u32 error_recip_cap);

void T1_shader_to_wgsl(
    const c8 * shader_source,
    c8 * recip,
    u32 recip_cap,
    u8 * good,
    c8 * error_recip,
    u32 error_recip_cap);

#define T1_HLSL_BUFS_T 32

#endif // T1_SHADER_H
