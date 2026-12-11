#include "T1_os.h"

#include "T1_assert.h"
#include "T1_buf.h"
#include "T1_global.h"
#include "T1_mem.h"
#include "T1_pass.h"
#include "T1_pipeline.h"
#include "T1_shader.h"
#include "T1_std.h"
#include "T1_tex_array.h"

#define T1_WEB_IMPORT(name) \
    __attribute__((import_module("t1"), import_name(#name)))

T1_WEB_IMPORT(gpu_init) s32 T1_web_gpu_init(s32 mipmaps);
T1_WEB_IMPORT(gpu_lost) s32 T1_web_gpu_lost(void);
T1_WEB_IMPORT(gpu_frame_us) f64 T1_web_gpu_frame_us(void);
T1_WEB_IMPORT(gpu_name) void T1_web_gpu_name(char * recip, u32 recip_cap);
T1_WEB_IMPORT(gpu_tex_array) void T1_web_gpu_tex_array(
    s32 array_i, u32 width, u32 height, u32 slices, u32 format, u32 mips);
T1_WEB_IMPORT(gpu_mips) void T1_web_gpu_mips(s32 array_i);
T1_WEB_IMPORT(gpu_samples_bc) u32 T1_web_gpu_samples_bc(void);
T1_WEB_IMPORT(gpu_tex_delete) void T1_web_gpu_tex_delete(s32 array_i);
T1_WEB_IMPORT(gpu_depth_delete) void T1_web_gpu_depth_delete(u32 tex);
T1_WEB_IMPORT(gpu_tex_write) void T1_web_gpu_tex_write(
    s32 array_i,
    s32 slice_i,
    u32 x,
    u32 y,
    u32 w,
    u32 h,
    const u8 * pixels,
    u32 bytes_per_row,
    u32 size);
T1_WEB_IMPORT(gpu_present) s32 T1_web_gpu_present(s32 array_i, s32 slice_i);
T1_WEB_IMPORT(gpu_buf_new) s32 T1_web_gpu_buf_new(u32 buf_i, f64 size);
T1_WEB_IMPORT(gpu_buf_write) void T1_web_gpu_buf_write(
    u32 buf_i, f64 offset, const void * data, u32 size);
T1_WEB_IMPORT(gpu_buf_delete) void T1_web_gpu_buf_delete(u32 buf_i);
T1_WEB_IMPORT(gpu_shaders) s32 T1_web_gpu_shaders(
    const char * wgsl, u32 size, char * error_recip, u32 error_recip_cap);
T1_WEB_IMPORT(gpu_pipeline) s32 T1_web_gpu_pipeline(
    s32 pipeline_i,
    s32 is_compute,
    const char * vertex_fn,
    u32 vertex_fn_size,
    const char * fragment_fn,
    u32 fragment_fn_size,
    s32 blend,
    s32 cull);
T1_WEB_IMPORT(gpu_pipeline_delete) void T1_web_gpu_pipeline_delete(
    s32 pipeline_i);
T1_WEB_IMPORT(gpu_frame_begin) void T1_web_gpu_frame_begin(
    const void * frame_consts, u32 size);
T1_WEB_IMPORT(gpu_clear) void T1_web_gpu_clear(
    s32 array_i, s32 slice_i, f32 r, f32 g, f32 b, f32 a);
T1_WEB_IMPORT(gpu_pass) void T1_web_gpu_pass(
    u32 pass_i, s32 pipeline_i, const T1PassU32s * u32s);
T1_WEB_IMPORT(gpu_frame_end) void T1_web_gpu_frame_end(void);
T1_WEB_IMPORT(gpu_read_buf) u32 T1_web_gpu_read_buf(
    u32 buf_i, f64 offset, f64 size);
T1_WEB_IMPORT(gpu_read_tex) u32 T1_web_gpu_read_tex(
    s32 array_i, s32 slice_i, u32 x, u32 y, u32 w, u32 h);
T1_WEB_IMPORT(gpu_read_finish) s32 T1_web_gpu_read_finish(
    u32 read_i, void * recip);

typedef struct {
    u32 tex_widths[T1_TEXARRAYS_CAP];
    u32 tex_heights[T1_TEXARRAYS_CAP];
    u32 tex_slices[T1_TEXARRAYS_CAP];
    u8 tex_formats[T1_TEXARRAYS_CAP];
    b8 active;
    b8 shaders_ready;
} T1WebGPUState;

static T1WebGPUState T1_wgpu;

void T1_os_gpu_init(char ** const fatal_error) {
    if (*fatal_error != 0) { return; }
    #if T1_MIPMAPS_ACTIVE == T1_ACTIVE
    const s32 mipmaps = 1;
    #elif T1_MIPMAPS_ACTIVE == T1_INACTIVE
    const s32 mipmaps = 0;
    #else
    #error
    #endif
    if (!T1_web_gpu_init(mipmaps)) {
        *fatal_error =
            "No WebGPU: this browser doesn't have it, or it's switched off";
        return;
    }
    T1_wgpu.active = 1;
}

u8 T1_os_gpu_active(void) {
    return T1_wgpu.active;
}

u8 T1_os_gpu_lost(void) {
    return T1_wgpu.active && T1_web_gpu_lost();
}

u64 T1_os_gpu_frame_us(void) {
    return T1_wgpu.active ? (u64)T1_web_gpu_frame_us() : 0;
}

const char * T1_os_gpu_name(void) {
    static char name[128];
    if (name[0] == '\0' && T1_wgpu.active) {
        T1_web_gpu_name(name, 128);
    }
    return name;
}

b8 T1_os_gpu_samples_bc(void) {
    return T1_wgpu.active && T1_web_gpu_samples_bc() != 0;
}

void T1_os_gpu_tex_deleted(u32 tex) {
    if (!T1_wgpu.active) { return; }
    T1_web_gpu_depth_delete(tex);
}

// Must match Direct3D's: array 0 and compressed arrays get only the first level
static u32 T1_web_mip_levels(s32 array_i) {
    #if T1_MIPMAPS_ACTIVE == T1_ACTIVE
    if (array_i == 0) { return 1; }
    if (T1_tex_arrays[array_i].format != T1_TEX_FORMAT_RGBA8) { return 1; }
    u32 size = T1_tex_arrays[array_i].single_img_width;
    if (T1_tex_arrays[array_i].single_img_height > size) {
        size = T1_tex_arrays[array_i].single_img_height;
    }
    u32 levels = 1;
    while (size > 1) { size /= 2; levels++; }
    return levels;
    #elif T1_MIPMAPS_ACTIVE == T1_INACTIVE
    (void)array_i;
    return 1;
    #else
    #error
    #endif
}

void T1_os_gpu_update_capacity_if_needed(s32 tex_array_i) {
    if (!T1_wgpu.active) { return; }
    T1_assert(tex_array_i >= 0 && tex_array_i < T1_TEXARRAYS_CAP);
    if (tex_array_i < 0 || tex_array_i >= T1_TEXARRAYS_CAP) { return; }

    T1TexArray * array = &T1_tex_arrays[tex_array_i];
    if (array->deleted) {
        T1_os_gpu_delete_texture_array(tex_array_i);
        return;
    }

    const u32 slices = array->images_size > 0 ? array->images_size : 1;
    if (
        T1_wgpu.tex_slices[tex_array_i] >= slices &&
        T1_wgpu.tex_widths[tex_array_i] == array->single_img_width &&
        T1_wgpu.tex_heights[tex_array_i] == array->single_img_height &&
        T1_wgpu.tex_formats[tex_array_i] == array->format)
    {
        return;
    }

    T1_web_gpu_tex_array(
        tex_array_i,
        array->single_img_width,
        array->single_img_height,
        slices,
        array->format,
        T1_web_mip_levels(tex_array_i));
    T1_wgpu.tex_slices[tex_array_i] = slices;
    T1_wgpu.tex_formats[tex_array_i] = array->format;
    T1_wgpu.tex_widths[tex_array_i] = array->single_img_width;
    T1_wgpu.tex_heights[tex_array_i] = array->single_img_height;
    array->gpu_capacity = slices;
}

void T1_os_gpu_delete_texture_array(s32 array_i) {
    if (!T1_wgpu.active) { return; }
    T1_web_gpu_tex_delete(array_i);
    T1_wgpu.tex_slices[array_i] = 0;
}

void T1_os_gpu_write_tex_slice(
    s32 tex_array_i,
    s32 tex_slice_i,
    u32 x,
    u32 y,
    u32 w,
    u32 h,
    const u8 * pixels)
{
    if (!T1_wgpu.active) { return; }
    T1_assert(tex_array_i >= 0 && tex_array_i < T1_TEXARRAYS_CAP);
    T1_assert(tex_slice_i >= 0);
    T1_assert(pixels != NULL);
    if (pixels == NULL) { return; }

    T1_os_gpu_update_capacity_if_needed(tex_array_i);
    if (T1_wgpu.tex_slices[tex_array_i] == 0) { return; }

    const T1TexFormat format = T1_tex_arrays[tex_array_i].format;
    // Copied by the queue before it returns: the caller's again
    T1_web_gpu_tex_write(
        tex_array_i,
        tex_slice_i,
        x,
        y,
        w,
        h,
        pixels,
        T1_tex_format_row_bytes(format, w),
        T1_tex_format_bytes(format, w, h));
}

#if T1_MIPMAPS_ACTIVE == T1_ACTIVE
void T1_os_gpu_generate_mipmaps_for_texture_array(s32 texture_array_i) {
    // WebGPU has no generateMipmap: the page draws each level
    if (!T1_wgpu.active) { return; }
    T1_web_gpu_mips(texture_array_i);
}
#elif T1_MIPMAPS_ACTIVE == T1_INACTIVE
#else
#error
#endif

static void T1_os_web_pipeline_to_js(s32 pipeline_i, u8 * good) {
    const T1Pipeline * p = &T1_pipelines[pipeline_i];
    *good = (u8)T1_web_gpu_pipeline(
        pipeline_i,
        p->is_compute,
        p->vertex_fn,
        (u32)T1_std_strlen(p->vertex_fn),
        p->fragment_fn,
        (u32)T1_std_strlen(p->fragment_fn),
        p->blend,
        p->cull);
}

void T1_os_gpu_try_shader_source(
    const char * shader_source,
    u8 * good,
    char * error_recip,
    const u32 error_recip_cap,
    char ** const fatal_error)
{
    *good = 0;
    if (*fatal_error != 0) { return; }
    if (error_recip != NULL) {
        if (error_recip_cap < 512) {
            *fatal_error = "T1_os_gpu_try_shader_source() needs an "
                "error_recip_cap of at least 512";
            return;
        }
        error_recip[0] = '\0';
    }
    if (!T1_wgpu.active) {
        *fatal_error = "T1_gpu_try_shader_source() before T1_gpu_init()";
        return;
    }
    if (shader_source == NULL || shader_source[0] == '\0') {
        if (error_recip != NULL) {
            T1_std_strcpy_cap(error_recip, error_recip_cap,
                "Empty shader source");
        }
        return;
    }

    const u32 cap =
        4 * 1024 * 1024 + (u32)T1_std_strlen(shader_source) * 64;
    char * wgsl = T1_mem_malloc_managed(cap);
    if (wgsl == NULL) { *fatal_error = "Malloc fail"; return; }
    char local_error[512];
    char * errors = error_recip != NULL ? error_recip : local_error;
    const u32 errors_cap = error_recip != NULL ? error_recip_cap : 512;
    T1_shader_to_wgsl(shader_source, wgsl, cap, good, errors, errors_cap);
    if (*good) {
        *good = (u8)T1_web_gpu_shaders(
            wgsl, (u32)T1_std_strlen(wgsl), errors, errors_cap);
    }
    T1_mem_free_managed(wgsl);
    if (!*good) { return; }
    T1_wgpu.shaders_ready = 1;

    for (u32 i = 0; i < T1_pipelines_size; i++) {
        if (T1_pipelines[i].id == T1_ID_NONE) { continue; }
        u8 found = 0;
        T1_os_web_pipeline_to_js((s32)i, &found);
    }
}

u8 T1_os_gpu_shaders_ready(void) {
    return T1_wgpu.active && T1_wgpu.shaders_ready;
}

void T1_os_gpu_pipeline_added(s32 pipeline_i, u8 * good) {
    *good = 1;
    if (!T1_os_gpu_shaders_ready()) {
        return;
    }
    T1_os_web_pipeline_to_js(pipeline_i, good);
}

void T1_os_gpu_pipeline_deleted(s32 pipeline_i) {
    if (!T1_wgpu.active) { return; }
    T1_web_gpu_pipeline_delete(pipeline_i);
}

void T1_os_gpu_buf_new(u32 buf_i, u64 size, u8 * good) {
    *good = T1_wgpu.active && T1_web_gpu_buf_new(buf_i, (f64)size);
}

void T1_os_gpu_buf_write(
    u32 buf_i,
    u64 offset,
    const void * data,
    u64 size)
{
    if (!T1_wgpu.active) { return; }
    T1_web_gpu_buf_write(buf_i, (f64)offset, data, (u32)size);
}

void T1_os_gpu_buf_delete(u32 buf_i) {
    if (!T1_wgpu.active) { return; }
    T1_web_gpu_buf_delete(buf_i);
}

u32 T1_os_gpu_buf_read_start(u32 buf_i, u64 offset, u64 size) {
    if (!T1_wgpu.active) { return T1_BUF_READ_NONE; }
    return T1_web_gpu_read_buf(buf_i, (f64)offset, (f64)size);
}

u32 T1_os_gpu_tex_read_start(u32 tex, u32 x, u32 y, u32 w, u32 h) {
    if (!T1_wgpu.active || tex == T1_TEX_NONE) { return T1_BUF_READ_NONE; }
    return T1_web_gpu_read_tex(
        (s32)T1_TEX_ARRAY_I(tex), (s32)T1_TEX_SLICE_I(tex), x, y, w, h);
}

u8 T1_os_gpu_buf_read_finish(u32 read_i, void * recip) {
    if (!T1_wgpu.active || read_i == T1_BUF_READ_NONE) { return 0; }
    return (u8)T1_web_gpu_read_finish(read_i, recip);
}

u8 T1_os_gpu_begin_frame(void) {
    // WebGPU paces the frames in flight itself
    return T1_wgpu.active && !T1_web_gpu_lost();
}

u8 T1_os_gpu_render_frame(void) {
    if (!T1_wgpu.active) { return 0; }

    T1GPUFrameConsts consts = T1_global->frame_consts;
    T1_web_gpu_frame_begin(&consts, sizeof(T1GPUFrameConsts));

    for (u32 pass_i = 0; pass_i < T1_passes_size; pass_i++) {
        const T1Pass * pass = T1_passes + pass_i;
        if (pass->u32s.off) { continue; }

        if (pass->kind == T1_PASS_CLEAR) {
            const u32 tex = pass->u32s.color_tex[0];
            if (tex == T1_TEX_NONE) { continue; }
            const s32 array_i = (s32)T1_TEX_ARRAY_I(tex);
            const s32 slice_i = (s32)T1_TEX_SLICE_I(tex);
            if (
                array_i >= T1_TEXARRAYS_CAP ||
                (u32)slice_i >= T1_wgpu.tex_slices[array_i])
            {
                continue;
            }
            T1_web_gpu_clear(
                array_i,
                slice_i,
                pass->clear_rgba[0],
                pass->clear_rgba[1],
                pass->clear_rgba[2],
                pass->clear_rgba[3]);
            continue;
        }
        if (!T1_os_gpu_shaders_ready()) { continue; }
        const s32 pipeline_i = T1_pipeline_id_to_i(pass->pipeline);
        T1_assert(pipeline_i >= 0);
        if (pipeline_i < 0) { continue; }
        T1_web_gpu_pass(pass_i, pipeline_i, &pass->u32s);
    }

    T1_web_gpu_frame_end();
    return 1;
}

u8 T1_os_window_present(const u32 tex) {
    if (!T1_wgpu.active || tex == T1_TEX_NONE) { return 0; }
    const s32 array_i = (s32)T1_TEX_ARRAY_I(tex);
    const s32 slice_i = (s32)T1_TEX_SLICE_I(tex);
    if (
        array_i >= T1_TEXARRAYS_CAP ||
        (u32)slice_i >= T1_wgpu.tex_slices[array_i])
    {
        return 0;
    }
    // The browser shows it only when the app waits next (T1_os_window_pump_events())
    return T1_web_gpu_present(array_i, slice_i) != 0;
}
