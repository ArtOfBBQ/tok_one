
#ifndef T1_OS_H
#define T1_OS_H

#include "T1_stdint.h"
#include "T1_macro_settings.h"

#if defined(__wasm__)
#define T1_PLATFORM_APPLE T1_INACTIVE
#define T1_PLATFORM_WINDOWS T1_INACTIVE
#define T1_PLATFORM_WEB T1_ACTIVE
#elif defined(_WIN32)
#define T1_PLATFORM_APPLE T1_INACTIVE
#define T1_PLATFORM_WINDOWS T1_ACTIVE
#define T1_PLATFORM_WEB T1_INACTIVE
#elif defined(__APPLE__)
#include <TargetConditionals.h>
#define T1_PLATFORM_APPLE T1_ACTIVE
#define T1_PLATFORM_WINDOWS T1_INACTIVE
#define T1_PLATFORM_WEB T1_INACTIVE
#else
#error "T1 has no platform layer for this OS"
#endif


#if T1_PLATFORM_APPLE == T1_ACTIVE
void T1_apple_os_init(void);
#if TARGET_OS_OSX
void T1_os_macos_init(void);
#else
#error "T1's only Apple layer is macOS's"
#endif
#elif T1_PLATFORM_WINDOWS == T1_ACTIVE
// after T1_os_init()
void T1_os_windows_init(char ** const fatal_error);
#elif T1_PLATFORM_WEB == T1_ACTIVE
#else
#error
#endif

// after T1_mem_init()
void T1_os_init(void);

// works before T1_os_init()
u32 T1_os_get_page_size(void);

f32 T1_os_get_screen_backing_scale_factor(void);

void T1_os_close_app(void);


void T1_os_get_dir_separator(c8 * recipient);

void T1_os_res_filename_to_pathfile(
    const c8 * filen,
    c8 * recip,
    u32 recip_cap);

void T1_os_writable_filename_to_pathfile(
    const c8 * filename,
    c8 * recipient,
    u32 recipient_capacity);


void T1_os_get_res_dir(
    c8 * recip,
    u32 recip_cap);

void T1_os_get_writables_dir(
    c8 * recipient,
    u32 recipient_size);

u8 T1_os_file_exists(const c8 * filepath);

void T1_os_del_file(const c8 * filepath);

void T1_os_write_file(
    const c8 * filepath_destination,
    const c8 * output,
    u32 output_size,
    u8 * good);

void T1_os_copy_file(
    const c8 * filepath_source,
    const c8 * filepath_destination);

b8 T1_os_mkdir_if_not_exist(
    const c8 * dirname);

void T1_os_get_filenames_in(
    const c8 * directory,
    char * filenames,
    const u32 filenames_cap);

u64 T1_os_get_filesize(
    const c8 * filepath);

#if T1_AUDIO_ACTIVE == T1_ACTIVE
void T1_os_audio_init(u8 * good);
void T1_os_audio_start_loop(void);
#elif T1_AUDIO_ACTIVE == T1_INACTIVE
#else
#error
#endif

// writes a 0 after the bytes read: recip needs room for recip_cap + 1
void T1_os_read_file(
    const c8 * filepath,
    c8 * recip,
    u32 * recip_size,
    u64 recip_cap,
    char ** const fatal_error);

void T1_os_gpu_update_capacity_if_needed(
    s32 tex_array_i);

u32 T1_os_get_cpu_logical_core_count(void);

#if T1_GAMEPAD_ACTIVE == T1_ACTIVE
void T1_os_poll_gamepad_events(void);
#elif T1_GAMEPAD_ACTIVE == T1_INACTIVE
#else
#error
#endif

void T1_os_start_thread(
    void *(*function_to_run)(void *),
    void * argument);
u64 T1_os_get_T1_thread_id(char ** const fatal_error);
// a thread that ends must give its id back, or only so many threads can ever start
void T1_os_forget_raw_thread_id(u64 raw_in);
u64 T1_os_raw_thread_id_to_T1_thread_id(
    u64 raw_in,
    char ** const fatal_error);
// mutexes aren't recursive
#define T1_MUTEXES_CAP 50
u32 T1_os_init_mutex_and_return_id(void);

u8 T1_os_mutex_trylock(u32 mutex_id);


void T1_os_mutex_lock(u32 mutex_id);

void T1_os_mutex_unlock(u32 mutex_id);

// since boot: for durations, not dates
u64 T1_os_get_current_time_us(void);

void T1_os_write_error(const char * text);

#define T1_FONT_LANGUAGE_CAP 16
void T1_os_font_set_language(const char * code);

void T1_os_font_glyph(
    u32 codepoint,
    f32 size,
    u8 * alpha,
    u32 alpha_cap,
    u32 * w,
    u32 * h,
    f32 * left,
    f32 * top,
    f32 * advance,
    u8 * good);

void T1_os_enter_fullscreen(void);

void T1_os_toggle_fullscreen(void);


#if T1_MIPMAPS_ACTIVE == T1_ACTIVE
void T1_os_gpu_generate_mipmaps_for_texture_array(
    s32 texture_array_i);
#elif T1_MIPMAPS_ACTIVE == T1_INACTIVE
#else
#error
#endif

// the platform copies the pixels before it returns: the caller may free them
void T1_os_gpu_write_tex_slice(
    s32 tex_array_i,
    s32 tex_slice_i,
    u32 x,
    u32 y,
    u32 w,
    u32 h,
    const u8 * pixels);

// 0 before the GPU is up
b8 T1_os_gpu_samples_bc(void);

// also deletes the passes with it as their "depth_tex":
// a texture made later may get the same T1Tex
void T1_os_gpu_tex_deleted(u32 tex);

#if T1_TEXTURES_ACTIVE == T1_ACTIVE

void T1_os_gpu_delete_texture_array(
    s32 array_i);

#elif T1_TEXTURES_ACTIVE == T1_INACTIVE
#else
#error
#endif

void T1_os_gpu_init(char ** const fatal_error);
u8 T1_os_gpu_active(void);
u8 T1_os_gpu_lost(void);
u64 T1_os_gpu_frame_us(void);
const char * T1_os_gpu_name(void);

void T1_os_window_open(char ** const fatal_error);

void T1_os_gpu_try_shader_source(
    const char * shader_source,
    u8 * good,
    char * error_recip,
    const u32 error_recip_cap,
    char ** const fatal_error);

u8 T1_os_gpu_shaders_ready(void);

void T1_os_gpu_pipeline_added(s32 pipeline_i, u8 * good);
void T1_os_gpu_pipeline_deleted(s32 pipeline_i);

void T1_os_gpu_buf_new(u32 buf_i, u64 size, u8 * good);
// copies data now
void T1_os_gpu_buf_write(
    u32 buf_i,
    u64 offset,
    const void * data,
    u64 size);
void T1_os_gpu_buf_delete(u32 buf_i);
u32 T1_os_gpu_buf_read_start(u32 buf_i, u64 offset, u64 size);
u32 T1_os_gpu_tex_read_start(u32 tex, u32 x, u32 y, u32 w, u32 h);
u8 T1_os_gpu_buf_read_finish(u32 read_i, void * recip);

// main thread only
void T1_os_window_pump_events(const u64 max_wait_us);
u8 T1_os_window_close_requested(void);
u8 T1_os_window_visible(void);
u8 T1_os_window_present(const u32 tex);
void T1_os_window_set_picture_hidden(const b8 hidden);

u8 T1_os_gpu_begin_frame(void);
u8 T1_os_gpu_render_frame(void);

#endif // T1_OS_H
