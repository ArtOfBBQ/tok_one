#ifndef T1_PIPELINE_H
#define T1_PIPELINE_H

#include "T1_stdint.h"

#define T1_BLEND_NONE     0
#define T1_BLEND_ADDITIVE 1
// its rgb must be premultiplied by its alpha
#define T1_BLEND_PREMULTIPLIED_ALPHA 2
#define T1_BLEND_STRAIGHT_ALPHA 3
// doesn't write depth: write what's solid in a pass before
#define T1_BLEND_STRAIGHT_ALPHA_NO_DEPTH 4

#define T1_CULL_NONE  0
#define T1_CULL_BACK  1
#define T1_CULL_FRONT 2

#define T1_PIPELINES_CAP 64
#define T1_PIPELINE_FUNC_NAME_CAP 64

typedef struct {
    c8  vertex_fn[T1_PIPELINE_FUNC_NAME_CAP];
    c8  fragment_fn[T1_PIPELINE_FUNC_NAME_CAP];
    u32 id;
    u8  is_compute;
    u8  blend;
    u8  cull;
} T1Pipeline;

extern T1Pipeline * T1_pipelines;
extern u32 T1_pipelines_size;

void T1_pipeline_init(void);

u32 T1_pipeline_new_draw(
    const c8 * vertex_fn,
    const c8 * fragment_fn,
    u8 blend,
    u8 cull,
    u8 * good);
u32 T1_pipeline_new_compute(
    const c8 * kernel_fn,
    u8 * good);

s32  T1_pipeline_id_to_i(u32 id);
void T1_pipeline_delete(u32 id);

#endif // T1_PIPELINE_H
