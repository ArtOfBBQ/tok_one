#include "T1_gpu.h"

#include <mach/mach.h>

#include "T1_global.h"
#include "T1_mem.h"
#include "T1_assert.h"
#include "T1_pipeline.h"
#include "T1_pass.h"
#include "T1_buf.h"
#include "T1_embedded_data.h"
#include "T1_objc.h"
#include "T1_tex_array.h"
#include "T1_os.h"
#include "T1_io.h"

#define T1MTLPrimitiveTypePoint 0
#define T1MTLPrimitiveTypeLine 1
#define T1MTLPrimitiveTypeLineStrip 2
#define T1MTLPrimitiveTypeTriangle 3
#define T1MTLPrimitiveTypeTriangleStrip 4

#define T1MTLWindingClockwise 0
#define T1MTLWindingCounterClockwise 1
#define T1MTLBlendOperationAdd 0
#define T1MTLBlendFactorOne 1
#define T1MTLBlendFactorSourceAlpha 4
#define T1MTLBlendFactorOneMinusSourceAlpha 5
#define T1MTLMutabilityImmutable 2
#define T1MTLTextureType2D 2
#define T1MTLTextureType2DArray 3
#define T1MTLCompareFunctionLessEqual 3
#define T1MTLPixelFormatInvalid 0
#define T1MTLPixelFormatRGBA8Unorm 70
#define T1MTLPixelFormatBGRA8Unorm 80
#define T1MTLPixelFormatR8Unorm 10
#define T1MTLPixelFormatBC1_RGBA 130
#define T1MTLPixelFormatBC3_RGBA 134
#define T1MTLPixelFormatDepth32Float 252
#define T1MTLDepthClipModeClip 0
#define T1MTLDepthClipModeClamp 1
#define T1MTLCullModeNone 0
#define T1MTLCullModeFront 1
#define T1MTLCullModeBack 2
#define T1MTLTextureUsageShaderRead 0x0001
#define T1MTLTextureUsageShaderWrite 0x0002
#define T1MTLResourceStorageModeShared  0
#define T1MTLResourceUsageRead 1
#define T1MTLStorageModePrivate 2
#define T1MTLResourceStorageModeManaged 16
#define T1MTLResourceStorageModePrivate 32
#define T1MTLTextureUsageRenderTarget 0x0004

#define T1MTLLoadActionDontCare 0
#define T1MTLLoadActionLoad 1
#define T1MTLLoadActionClear 2
#define T1MTLCommandBufferStatusCompleted 4

#define T1MTLStoreActionStore 1

// What a pipeline state draws into. Metal bakes this into the state, so
// each T1_pipelines entry gets a state per combination, built on first use
// [[color(k)]] is T1_GPU_TARGET_COLOR_0 << k
#define T1_GPU_TARGET_COLOR_0 0x01
#define T1_GPU_TARGET_DEPTH   0x10
// color(0) is the window, in its format
#define T1_GPU_TARGET_WINDOW  0x20 // color(0) is a drawable (BGRA)
#define T1_GPU_TARGETS_SIZE   0x40

typedef struct {
    uintptr_t location;
    uintptr_t length;
} T1NSRange;

static T1NSRange T1_nsrange_make(
    uintptr_t location,
    uintptr_t length)
{
    // 0 length NSRange is legal, but why do it in T1?
    T1_assert(length != 0);
    
    T1NSRange out;
    out.length = length;
    out.location = location;
    return out;
}

typedef struct {
    uintptr_t width, height, depth;
} T1MTLSize;

static T1MTLSize T1_mtlsize_make(
    uintptr_t width,
    uintptr_t height,
    uintptr_t depth)
{
    T1_assert(width > 0);
    T1_assert(height > 0);
    T1_assert(depth > 0);
    
    T1MTLSize sz;
    sz.width  = width;
    sz.height = height;
    sz.depth  = depth;
    
    return sz;
}

typedef struct {
    uintptr_t x, y, z;
} T1MTLOrigin;

static T1MTLOrigin T1_mtlorigin_make(
    uintptr_t x,
    uintptr_t y,
    uintptr_t z)
{
    T1_assert(x < UINT16_MAX); // TODO: delete me
    T1_assert(y < UINT16_MAX); // TODO: delete me
    T1_assert(z < UINT16_MAX); // TODO: delete me
    
    T1MTLOrigin out;
    out.x = x;
    out.y = y;
    out.z = z;
    
    return out;
}

typedef struct {
    double originX, originY, width, height, znear, zfar;
} T1MTLViewport;

typedef void (* dispatchGroupsIndirectFuncType)(
    void *, void *,
    /* dispatchThreadgroupsWithIndirectBuffer:(id<MTLBuffer>): */ void *,
    /* indirectBufferOffset:(NSUInteger): */ uintptr_t,
    /* threadsPerThreadgroup:(MTLSize): */ T1MTLSize);

typedef void (* dispatchThreadsFuncType)(
    void *, void *,
    /* dispatchThreads:(MTLSize): */ T1MTLSize,
    /* threadsPerThreadgroup:(MTLSize): */ T1MTLSize);

/*
- (id<MTLTexture>)
    newTextureViewWithPixelFormat:(MTLPixelFormat) pixelFormat 
    textureType:(MTLTextureType) textureType 
    levels:(NSRange) levelRange 
    slices:(NSRange) sliceRange;
*/
typedef void * (* newTextureViewFuncType)(
    void *, void *,
    /* withPixelFormat : */ uintptr_t,
    /* MTLTextureType  : */ uintptr_t,
    /* levels:(NSRange): */ T1NSRange,
    /* slices:(NSRange): */ T1NSRange);

typedef struct {
    double alpha;
    double blue;
    double green;
    double red;
} T1MTLClearColor;

static T1MTLClearColor T1_mtl_clearcolor_make(
    double alpha,
    double blue,
    double green,
    double red)
{
    T1MTLClearColor out;
    out.alpha = alpha;
    out.blue  = blue;
    out.green = green;
    out.red   = red;
    return out;
}

typedef void (* setClearColorFuncType)(
    void *, void *,
    T1MTLClearColor);

typedef struct {
    f64 width;
    f64 height;
} T1CGSize;

/*
A T1_buf_write() or texture update waiting for the next frame: its bytes
were copied into staging right away, the frame's first blit copies them to
the T1Buf, or to the texture array's slice (whichever texture the array has
by then: it may have grown since)
*/
#define T1_GPU_BUF_WRITES_CAP 1024
typedef struct {
    void * staging; // retained
    u64 staging_offset;
    u64 offset;
    u64 size;
    u32 buf_i;
    // a texture's slice instead (-1: a T1Buf's), of an array tex_w * tex_h
    // in tex_format: the part at (x, y), w * h pixels
    s32 tex_array_i;
    s32 tex_slice_i;
    u32 tex_w;
    u32 tex_h;
    T1TexFormat tex_format;
    u32 x;
    u32 y;
    u32 w;
    u32 h;
} T1GPUBufWrite;

/*
Shared memory T1_buf_write() copies into, one per frame in flight: a
frame's writes all go to its own, which is only reused once the GPU is done
with that frame. It grows to fit a frame's writes, up to
T1_GPU_STAGING_MAX_SIZE: a frame that writes more (loading: every mesh at
once) has its writes copied in pieces, the ones so far sent to the GPU on
their own and waited for whenever it's full (a wait only then: a frame of
play writes far less)
*/
#define T1_GPU_STAGING_MIN_SIZE 65536
#define T1_GPU_STAGING_MAX_SIZE (8u * 1024u * 1024u)
typedef struct {
    void * buffer;
    void * combuf; // retained, the last frame that copied from it
    u64 capacity;
    u64 used;
} T1GPUStaging;

/*
A T1_buf_read_start(): the next frame copies the bytes to staging (shared
memory) after its passes, T1_buf_read_finish() hands them over once that
frame's combuf is done
*/
typedef u8 T1GPUBufReadState;
enum {
    T1_GPU_BUF_READ_FREE = 0,
    T1_GPU_BUF_READ_QUEUED, // for the next frame
    T1_GPU_BUF_READ_ENCODED, // into combuf
};

typedef struct {
    void * staging;
    void * combuf; // retained
    u64 offset;
    u64 size;
    u32 buf_i; // T1_BUFS_CAP for a texture read
    // a texture read's T1Tex and region
    u32 tex;
    u32 tex_x;
    u32 tex_y;
    u32 tex_w;
    u32 tex_h;
    T1GPUBufReadState state;
} T1GPUBufRead;

/*
A depth buffer that belongs to a T1Tex: passes with that
"depth_tex" share it, the first one of the frame clears it
*/
#define T1_GPU_TEX_DEPTHS_CAP 16
typedef struct {
    void * depth;
    u64 last_used_frame;
    u32 tex;
    u32 width;
    u32 height;
    b8 cleared;
} T1GPUTexDepth;

typedef struct {
    uintptr_t pixel_format_renderpass1;
    
    void * device;
    void * lib;
    void * command_queue;
    
    // per T1_pipelines entry: its functions from lib ([1] is NULL for
    // compute), and a state per T1_GPU_TARGET_* combination ([0] for
    // compute), built on first use
    void * pipeline_funcs[T1_PIPELINES_CAP][2];
    void * pipeline_states[T1_PIPELINES_CAP][T1_GPU_TARGETS_SIZE];
    
    void * opaque_depth_stencil_state;
    void * additive_depth_stencil_state; // tests depth, doesn't write it
    
    #if T1_TEXTURES_ACTIVE == T1_ACTIVE
    void * metal_textures[T1_TEXARRAYS_CAP];
    #elif T1_TEXTURES_ACTIVE == T1_INACTIVE
    void * metal_textures[1]; // for font only
    #else
    #error
    #endif
    
    // T1's own pipeline that draws the window's T1Tex into a drawable,
    // built on first use, see T1_gpu_present_tex()
    void * present_pls;
    b8 present_pls_failed;
    // The drawableSize we last gave the CAMetalLayer
    u32 layer_drawable_w;
    u32 layer_drawable_h;
    // each frame in flight's command buffer (retained), see
    // T1_gpu_wait_for_frame_slot()
    void * frame_combufs[T1_FRAMES_CAP];
    u64 frames_encoded;
    
    // the client's T1Bufs, in private GPU memory, NULL for unused
    void * bufs[T1_BUFS_CAP];
    // T1_buf_write()s the next frame applies first, in order
    T1GPUBufWrite buf_writes[T1_GPU_BUF_WRITES_CAP];
    u32 buf_writes_size;
    T1GPUStaging staging[T1_FRAMES_CAP];
    // T1_buf_read_start()s, by read id
    T1GPUBufRead buf_reads[T1_BUF_READS_CAP];
    
    // the depth buffers of passes' "depth_tex"s, by T1Tex
    T1GPUTexDepth tex_depths[T1_GPU_TEX_DEPTHS_CAP];
    
    // objective-c classes
    void * class_mtl_texture_desc; // MTLTextureDescriptor
    void * class_mtl_render_pipeline_desc; // MTLRenderPipelineDescriptor
    void * class_mtl_depth_stencil_desc; // MTLDepthStencilDescriptor
    void * class_mtl_render_pass_desc; // MTLRenderPassDescriptor
    void * class_nsurl; // NSURL;
    // objective-c selectors
    void * sel_set_depth_attachment_pixel_format; // setDepthAttachmentPixelFormat
    void * sel_set_vertex_function; // setVertexFunction:
    void * sel_set_fragment_function; // setFragmentFunction:
    void * sel_set_label; // setLabel:
    void * sel_color_attachments; // colorAttachments
    void * sel_set_clear_color; // setClearColor:
    void * sel_object_at_indexed_subscript; // objectAtIndexedSubscript:
    void * sel_set_mutability; // setMutability:
    void * sel_set_object_at_indexed_subscript; // setObject:atIndexedSubscript:
    void * sel_new;
    void * sel_command_buffer; // commandBuffer
    void * sel_compute_cmd_enc; // computeCommandEncoder
    void * sel_set_texture_at_index; // setTexture:atIndex:
    void * sel_set_bytes_length_atindex; // setBytes:length:atIndex:
    void * sel_set_compute_pls; // setComputePipelineState:
    void * sel_new_library_with_URL_error; // newLibraryWithURL:error:
    void * sel_render_cmd_enc_with_desc; // renderCommandEncoderWithDescriptor:
    void * sel_set_viewport; // setViewport:
    void * sel_set_vertex_bytes_length_atindex; // setVertexBytes:length:atIndex:
    void * sel_set_vertex_buffer_offset_atindex; // setVertexBuffer:offset:atIndex:
    void * sel_set_fragment_buffer_offset_atindex; // setFragmentBuffer:Offset:atIndex:
    void * sel_set_fragment_bytes_length_atindex; // setFragmentBytes:length:atIndex:
    void * sel_set_fragment_texture_at_index; // setFragmentTexture:atIndex:
    void * sel_set_render_pls; // setRenderPipelineState
    void * sel_set_depth_stencil_state; // setDepthStencilState:
    void * sel_set_depth_clip_mode; // setDepthClipMode:
    void * sel_set_cull_mode; // setCullMode:
    void * sel_draw_primitives_vertex_start_vertex_count; // drawPrimitives:vertexStart:vertexCount:
    void * sel_set_front_facing_winding; // setFrontFacingWinding:
    void * sel_new_function_with_name; // newFunctionWithName
    void * sel_width;
    void * sel_height;
    void * sel_new_compute_pls_with_func; // newComputePipelineStateWithFunction
    void * sel_new_tex_with_desc; // newTextureWithDescriptor
    void * sel_new_buf_with_len_options; // newBufferWithLength:options:
    void * sel_new_render_pls_with_descriptor_error; // newRenderPipelineStateWithDescriptor:error:
    void * sel_contents;
    void * sel_allocated_size;
    void * sel_pixel_format; // pixelFormat
    void * sel_array_length; // arrayLength
    void * sel_texture_type;
    void * sel_set_texture_type; // setTextureType:
    void * sel_new_texture_view_with_pixel_format; // newTextureViewWithPixelFormat:textureType:levels:slices: 
    void * sel_set_array_length; // setArrayLength;
    void * sel_set_pixel_format; // setPixelFormat:
    void * sel_set_blending_enabled; // setBlendingEnabled:
    void * sel_set_source_rgb_blend_factor; // setSourceRGBBlendFactor:
    void * sel_set_dest_rgb_blend_factor; // setDestinationRGBBlendFactor:
    void * sel_set_rgb_blend_operation; // setRgbBlendOperation:
    void * sel_set_storage_mode; // setStorageMode:
    void * sel_set_usage; // setUsage:
    void * sel_set_width; // setWidth:
    void * sel_set_height; // setHeight:
    void * sel_set_mipmap_level_count; // setMipmapLevelCount:
    void * sel_usage;
    void * sel_mipmap_level_count; // mipmapLevelCount
    void * sel_new_depth_stencil_state_with_desc;
    void * sel_blit_command_encoder; // blitCommandEncoder
    void * sel_copy_from_buffer_source_offset_to_buffer; // copyFromBuffer:sourceOffset:toBuffer:destinationOffset:size:
    void * sel_copy_from_buffer_source_offset_source_bytes_per_row; 
    void * sel_generate_mipmaps_for_texture; // generateMipmapsForTexture:
    void * sel_present_drawable; // presentDrawable:
    void * sel_commit; // commit
    void * sel_wait_until_completed; // waitUntilCompleted
    void * sel_gpu_start_time; // GPUStartTime
    void * sel_gpu_end_time; // GPUEndTime
    void * sel_status; // status
    void * sel_retain; // retain
    void * sel_release; // release
    void * sel_end_encoding; // endEncoding
    void * sel_next_drawable; // nextDrawable
    void * sel_set_drawable_size; // setDrawableSize:
    void * sel_texture; // texture
    void * sel_copy_from_texture_to_texture; // copyFromTexture:toTexture:
    void * sel_copy_from_texture_region_to_texture; // copyFromTexture:sourceSlice:sourceLevel:sourceOrigin:sourceSize:toTexture:destinationSlice:destinationLevel:destinationOrigin:
    void * sel_copy_from_texture_to_buffer; // copyFromTexture:sourceSlice:sourceLevel:sourceOrigin:sourceSize:toBuffer:destinationOffset:destinationBytesPerRow:destinationBytesPerImage:
    void * sel_new_buffer_with_bytes_no_copy; // newBufferWithBytesNoCopy:length:options:deallocator:
    void * sel_set_buffer_offset_atindex; // setBuffer:offset:atIndex:
    void * sel_new_command_queue; // newCommandQueue
    void * sel_vertex_buffers; // vertexBuffers
    void * sel_new_default_library; // newDefaultLibrary
    void * sel_depth_attachment; // depthAttachment
    void * sel_set_load_action; // setLoadAction:
    void * sel_set_clear_depth; // setClearDepth:
    void * sel_set_store_action; // setStoreAction:
    void * sel_set_texture; // setTexture:
    void * sel_set_depth_write_enabled; // setDepthWriteEnabled:
    void * sel_set_depth_compare_function; // setDepthCompareFunction:
    void * sel_render_pass_desc; // renderPassDescriptor
    void * sel_file_URL_with_path_is_directory; // fileURLWithPath:isDirectory:
    void * sel_dispatch_threads_threadsperthreadgroup; // dispatchThreads:threadsPerThreadsGroup:
    void * sel_dispatch_groups_indirect; // dispatchThreadgroupsWithIndirectBuffer:...
    void * sel_new_lib_with_source_options_error; // newLibraryWithSource:options:error:
    void * sel_description; // description 
    // what shaders get at T1_FRAME_CONSTS_I this frame
    T1GPUFrameConsts frame_consts;
    f32 retina_scaling_factor;
    u64 frame_gpu_us; // see T1_gpu_frame_us()
    u8  frame_i;
    b8  metal_active;
    b8  samples_bc; // see T1_os_gpu_samples_bc()
    b8  shaders_ready;
    b8  objc_metal_framework_good;
} AppleGPUState;

static AppleGPUState * ags = NULL;

/*
Objects returned by new... methods (textures, texture views, descriptors) are
owned by us: autorelease pools never free them, so we have to release them
when we drop them. It's safe to release a texture the GPU is still using,
command buffers keep their own reference until they're done.
Releases *obj if it's set and clears it.
*/
static void T1_gpu_release(void ** obj) {
    if (*obj != NULL) {
        T1_objc_msg(*obj, ags->sel_release);
        *obj = NULL;
    }
}


static void * T1_gpu_new_render_pipeline_descriptor(
    void * vertex_shader,
    void * fragment_shader,
    u32 targets,
    u8 blend)
{
    T1_assert(targets < T1_GPU_TARGETS_SIZE);
    T1_assert(blend <= T1_BLEND_STRAIGHT_ALPHA_NO_DEPTH);
    
    void * pool = T1_objc_autorelease_pool_push();
    void * desc = (void *)T1_objc_msg(
        ags->class_mtl_render_pipeline_desc,
        ags->sel_new);
    T1_objc_msg_1arg(
        desc,
        ags->sel_set_vertex_function,
        (uintptr_t)vertex_shader);
    T1_objc_msg_1arg(
        desc,
        ags->sel_set_fragment_function,
        (uintptr_t)fragment_shader);
    void * color_attachments = (void *)T1_objc_msg(
        desc,
        ags->sel_color_attachments);
    for (u32 k = 0; k < T1_PASS_COLOR_TEXS_CAP; k++) {
        if (!(targets & (T1_GPU_TARGET_COLOR_0 << k))) { continue; }
        
        void * color_attachment = (void *)T1_objc_msg_1arg(
            color_attachments,
            ags->sel_object_at_indexed_subscript,
            k);
        T1_objc_msg_1arg(
            color_attachment,
            ags->sel_set_pixel_format,
            (k == 0 && (targets & T1_GPU_TARGET_WINDOW)) ?
                T1MTLPixelFormatBGRA8Unorm :
                ags->pixel_format_renderpass1);

        // only color(0) blends, the others are data (like touch ids)
        if (k == 0 && blend != T1_BLEND_NONE) {
            T1_objc_msg_1arg(
                color_attachment,
                ags->sel_set_blending_enabled,
                1);
            T1_objc_msg_1arg(
                color_attachment,
                ags->sel_set_source_rgb_blend_factor,
                blend == T1_BLEND_STRAIGHT_ALPHA ||
                blend == T1_BLEND_STRAIGHT_ALPHA_NO_DEPTH ?
                    T1MTLBlendFactorSourceAlpha :
                    T1MTLBlendFactorOne);
            T1_objc_msg_1arg(
                color_attachment,
                ags->sel_set_dest_rgb_blend_factor,
                blend == T1_BLEND_ADDITIVE ?
                    T1MTLBlendFactorOne :
                    T1MTLBlendFactorOneMinusSourceAlpha);
            T1_objc_msg_1arg(
                color_attachment,
                ags->sel_set_rgb_blend_operation,
                T1MTLBlendOperationAdd);
        }
    }
    T1_objc_msg_1arg(
        desc,
        ags->sel_set_depth_attachment_pixel_format,
        (targets & T1_GPU_TARGET_DEPTH) ?
            T1MTLPixelFormatDepth32Float :
            T1MTLPixelFormatInvalid);
    
    T1_objc_autorelease_pool_pop(pool);
    return desc;
}

void T1_apple_gpu_init(
    void * with_metal_device,
    f32 backing_scale_factor,
    char ** const sticky_error)
{
    if (*sticky_error != 0) { return; }
    
    void * pool = T1_objc_autorelease_pool_push();
    
    ags = T1_mem_malloc_unmanaged(sizeof(AppleGPUState));
    T1_std_memset(ags, 0, sizeof(AppleGPUState));
    ags->retina_scaling_factor = backing_scale_factor;
    ags->pixel_format_renderpass1 = 0;
    
    ags->class_mtl_texture_desc = T1_objc_get_class("MTLTextureDescriptor");
    ags->class_mtl_render_pipeline_desc = T1_objc_get_class("MTLRenderPipelineDescriptor");
    ags->class_mtl_depth_stencil_desc = T1_objc_get_class("MTLDepthStencilDescriptor");
    ags->class_mtl_render_pass_desc = T1_objc_get_class("MTLRenderPassDescriptor");
    ags->class_nsurl = T1_objc_get_class("NSURL");
    ags->sel_set_depth_attachment_pixel_format = T1_objc_reg_sel(
        "setDepthAttachmentPixelFormat:");
    ags->sel_set_vertex_function = T1_objc_reg_sel(
        "setVertexFunction:");
    ags->sel_set_fragment_function = T1_objc_reg_sel(
        "setFragmentFunction:");
    ags->sel_set_label = T1_objc_reg_sel("setLabel:");
    ags->sel_color_attachments = T1_objc_reg_sel(
        "colorAttachments");
    ags->sel_set_clear_color = T1_objc_reg_sel(
        "setClearColor:");
    ags->sel_object_at_indexed_subscript = T1_objc_reg_sel(
        "objectAtIndexedSubscript:");
    ags->sel_set_mutability = T1_objc_reg_sel("setMutability:");
    ags->sel_set_object_at_indexed_subscript = T1_objc_reg_sel(
        "setObject:atIndexedSubscript:");
    ags->sel_new = T1_objc_reg_sel("new");
    ags->sel_command_buffer = T1_objc_reg_sel("commandBuffer");
    ags->sel_compute_cmd_enc = T1_objc_reg_sel(
        "computeCommandEncoder");
    ags->sel_set_texture_at_index = T1_objc_reg_sel(
        "setTexture:atIndex:");
    ags->sel_set_bytes_length_atindex = T1_objc_reg_sel(
        "setBytes:length:atIndex:");
    ags->sel_set_compute_pls = T1_objc_reg_sel(
        "setComputePipelineState:");
    ags->sel_render_cmd_enc_with_desc = T1_objc_reg_sel(
        "renderCommandEncoderWithDescriptor:");
    ags->sel_set_viewport = T1_objc_reg_sel("setViewport:");
    ags->sel_set_render_pls = T1_objc_reg_sel(
        "setRenderPipelineState:");
    ags->sel_set_vertex_bytes_length_atindex = T1_objc_reg_sel(
        "setVertexBytes:length:atIndex:");
    ags->sel_set_vertex_buffer_offset_atindex = T1_objc_reg_sel(
        "setVertexBuffer:offset:atIndex:");
    ags->sel_set_fragment_buffer_offset_atindex = T1_objc_reg_sel(
        "setFragmentBuffer:offset:atIndex:");
    ags->sel_set_fragment_bytes_length_atindex = T1_objc_reg_sel(
        "setFragmentBytes:length:atIndex:");
    ags->sel_set_fragment_texture_at_index = T1_objc_reg_sel(
        "setFragmentTexture:atIndex:");
    ags->sel_set_depth_stencil_state = T1_objc_reg_sel(
        "setDepthStencilState:");
    ags->sel_set_depth_clip_mode = T1_objc_reg_sel(
        "setDepthClipMode:");
    ags->sel_set_cull_mode = T1_objc_reg_sel("setCullMode:");
    ags->sel_draw_primitives_vertex_start_vertex_count =
        T1_objc_reg_sel(
            "drawPrimitives:vertexStart:vertexCount:");
    ags->sel_set_front_facing_winding = T1_objc_reg_sel(
        "setFrontFacingWinding:");
    ags->sel_new_function_with_name = T1_objc_reg_sel("newFunctionWithName:"); 
    ags->sel_width  = T1_objc_reg_sel("width");
    ags->sel_height = T1_objc_reg_sel("height");
    ags->sel_new_compute_pls_with_func = T1_objc_reg_sel(
        "newComputePipelineStateWithFunction:error:");
    T1_assert(ags->sel_new_compute_pls_with_func != NULL);
    ags->sel_new_tex_with_desc =
        T1_objc_reg_sel("newTextureWithDescriptor:");
    T1_assert(ags->sel_new_tex_with_desc != NULL);
    ags->sel_new_buf_with_len_options =
        T1_objc_reg_sel("newBufferWithLength:options:");
    ags->sel_new_render_pls_with_descriptor_error =
        T1_objc_reg_sel(
            "newRenderPipelineStateWithDescriptor:error:");
    ags->sel_contents =
        T1_objc_reg_sel("contents");
    ags->sel_allocated_size =
        T1_objc_reg_sel("allocatedSize");
    ags->sel_pixel_format =
        T1_objc_reg_sel("pixelFormat");
    ags->sel_array_length =
        T1_objc_reg_sel("arrayLength");
    ags->sel_texture_type =
        T1_objc_reg_sel("textureType");
    ags->sel_set_texture_type =
        T1_objc_reg_sel("setTextureType:");
    ags->sel_new_texture_view_with_pixel_format =
        T1_objc_reg_sel("newTextureViewWithPixelFormat:textureType:levels:slices:");
    ags->sel_set_array_length =
        T1_objc_reg_sel("setArrayLength:");
    ags->sel_set_pixel_format =
        T1_objc_reg_sel("setPixelFormat:");
    ags->sel_set_blending_enabled =
        T1_objc_reg_sel("setBlendingEnabled:");
    ags->sel_set_source_rgb_blend_factor =
        T1_objc_reg_sel("setSourceRGBBlendFactor:");
    ags->sel_set_dest_rgb_blend_factor =
        T1_objc_reg_sel("setDestinationRGBBlendFactor:");
    ags->sel_set_rgb_blend_operation = T1_objc_reg_sel(
        "setRgbBlendOperation:");
    ags->sel_set_storage_mode = T1_objc_reg_sel(
        "setStorageMode:");
    ags->sel_set_usage = T1_objc_reg_sel("setUsage:");
    ags->sel_set_width = T1_objc_reg_sel(
        "setWidth:"); // setWidth:
    ags->sel_set_height = T1_objc_reg_sel(
        "setHeight:"); // setWidth:
    ags->sel_set_mipmap_level_count = T1_objc_reg_sel(
        "setMipmapLevelCount:");
    ags->sel_usage = T1_objc_reg_sel("usage");
    T1_assert(ags->sel_usage != NULL);
    ags->sel_mipmap_level_count = T1_objc_reg_sel(
        "mipmapLevelCount");
    ags->sel_new_depth_stencil_state_with_desc = T1_objc_reg_sel(
        "newDepthStencilStateWithDescriptor:");
    T1_assert(ags->sel_new_depth_stencil_state_with_desc != NULL);
    ags->sel_blit_command_encoder = T1_objc_reg_sel(
        "blitCommandEncoder");
    ags->sel_copy_from_buffer_source_offset_to_buffer = T1_objc_reg_sel(
        "copyFromBuffer:sourceOffset:toBuffer:destinationOffset:size:");
    ags->sel_copy_from_buffer_source_offset_source_bytes_per_row = T1_objc_reg_sel(
        "copyFromBuffer:sourceOffset:sourceBytesPerRow:sourceBytesPerImage:sourceSize:toTexture:destinationSlice:destinationLevel:destinationOrigin:");
    ags->sel_generate_mipmaps_for_texture = T1_objc_reg_sel(
        "generateMipmapsForTexture:");
    ags->sel_present_drawable = T1_objc_reg_sel(
        "presentDrawable:");
    ags->sel_commit = T1_objc_reg_sel(
        "commit");
    ags->sel_wait_until_completed = T1_objc_reg_sel(
        "waitUntilCompleted");
    ags->sel_gpu_start_time = T1_objc_reg_sel(
        "GPUStartTime");
    ags->sel_gpu_end_time = T1_objc_reg_sel(
        "GPUEndTime");
    ags->sel_status = T1_objc_reg_sel(
        "status");
    ags->sel_retain = T1_objc_reg_sel(
        "retain");
    ags->sel_release = T1_objc_reg_sel(
        "release");
    ags->sel_end_encoding = T1_objc_reg_sel(
        "endEncoding");
    ags->sel_next_drawable = T1_objc_reg_sel(
        "nextDrawable");
    ags->sel_set_drawable_size = T1_objc_reg_sel(
        "setDrawableSize:");
    ags->sel_texture = T1_objc_reg_sel(
        "texture");
    ags->sel_copy_from_texture_to_texture = T1_objc_reg_sel(
        "copyFromTexture:toTexture:");
    ags->sel_copy_from_texture_region_to_texture = T1_objc_reg_sel(
        "copyFromTexture:sourceSlice:sourceLevel:sourceOrigin:sourceSize:"
        "toTexture:destinationSlice:destinationLevel:destinationOrigin:");
    ags->sel_copy_from_texture_to_buffer = T1_objc_reg_sel(
        "copyFromTexture:sourceSlice:sourceLevel:sourceOrigin:sourceSize:toBuffer:destinationOffset:destinationBytesPerRow:destinationBytesPerImage:");
    ags->sel_new_buffer_with_bytes_no_copy = T1_objc_reg_sel(
        "newBufferWithBytesNoCopy:length:options:deallocator:");
    ags->sel_set_buffer_offset_atindex = T1_objc_reg_sel(
        "setBuffer:offset:atIndex:");
    ags->sel_new_command_queue = T1_objc_reg_sel(
        "newCommandQueue");
    ags->sel_vertex_buffers = T1_objc_reg_sel(
        "vertexBuffers");
    ags->sel_new_default_library = T1_objc_reg_sel(
        "newDefaultLibrary");
    ags->sel_depth_attachment = T1_objc_reg_sel(
        "depthAttachment"); 
    ags->sel_set_load_action = T1_objc_reg_sel(
        "setLoadAction:");
    ags->sel_set_clear_depth = T1_objc_reg_sel(
        "setClearDepth:");
    ags->sel_set_store_action = T1_objc_reg_sel(
        "setStoreAction:");
    ags->sel_set_texture = T1_objc_reg_sel(
        "setTexture:");
    ags->sel_set_depth_write_enabled = T1_objc_reg_sel(
        "setDepthWriteEnabled:");
    ags->sel_set_depth_compare_function = T1_objc_reg_sel(
        "setDepthCompareFunction:");
    ags->sel_render_pass_desc = T1_objc_reg_sel(
        "renderPassDescriptor");
    ags->sel_file_URL_with_path_is_directory = T1_objc_reg_sel(
        "fileURLWithPath:isDirectory:");
    ags->sel_dispatch_groups_indirect = T1_objc_reg_sel(
        "dispatchThreadgroupsWithIndirectBuffer:indirectBufferOffset:"
        "threadsPerThreadgroup:");
    ags->sel_dispatch_threads_threadsperthreadgroup = T1_objc_reg_sel(
        "dispatchThreads:threadsPerThreadgroup:");
    ags->sel_new_lib_with_source_options_error = T1_objc_reg_sel(
        "newLibraryWithSource:options:error:");
    ags->sel_description = T1_objc_reg_sel(
        "description");
    
    ags->pixel_format_renderpass1 = T1MTLPixelFormatRGBA8Unorm; // 70
    
    ags->frame_i = 0;
    
    ags->device = with_metal_device;
    
    void * depth_desc = (void *)T1_objc_msg(
        ags->class_mtl_depth_stencil_desc,
        ags->sel_new);
    T1_objc_msg_1arg(depth_desc,
        ags->sel_set_depth_write_enabled, 1); 
    T1_objc_msg_1arg(depth_desc,
        ags->sel_set_depth_compare_function,
        T1MTLCompareFunctionLessEqual);
    ags->opaque_depth_stencil_state = (void *)T1_objc_msg_1arg(
        ags->device,
        ags->sel_new_depth_stencil_state_with_desc,
        (uintptr_t)depth_desc);
    T1_objc_msg_1arg(depth_desc, ags->sel_set_depth_write_enabled, 0);
    ags->additive_depth_stencil_state = (void *)T1_objc_msg_1arg(
        ags->device,
        ags->sel_new_depth_stencil_state_with_desc,
        (uintptr_t)depth_desc);
    if (
        ags->opaque_depth_stencil_state == NULL ||
        ags->additive_depth_stencil_state == NULL)
    {
        *sticky_error = "Failed to load the depth stencil state";
        T1_objc_autorelease_pool_pop(pool);
        return;
    }
    
    ags->command_queue = (void *)T1_objc_msg(
        ags->device,
        ags->sel_new_command_queue);
    
    /*
    Whether the GPU samples BC (every Mac's, Intel and Apple silicon alike;
    asked only if this OS knows how to ask)
    */
    void * sel_responds = T1_objc_reg_sel("respondsToSelector:");
    void * sel_supports_bc = T1_objc_reg_sel("supportsBCTextureCompression");
    ags->samples_bc =
        (T1_objc_msg_1arg(
            ags->device, sel_responds, (uintptr_t)sel_supports_bc) &
                0xFF) != 0 &&
        (T1_objc_msg(ags->device, sel_supports_bc) & 0xFF) != 0;
    
    ags->metal_active = 1;
    
    T1_objc_autorelease_pool_pop(pool);
    return;
}

// Copies a description of a failed shader attempt into the caller's
// (optional) error recipient. nserror may be NULL.
static void T1_gpu_shader_attempt_failed(
    const char * msg,
    void * nserror,
    u8 * ok,
    char * error_recip,
    const u32 error_recip_cap)
{
    *ok = 0;
    
    if (error_recip == NULL) { return; }
    
    T1_std_strcpy_cap(error_recip, error_recip_cap, msg);
    
    if (nserror != NULL) {
        void * nsstr_error_desc = (void *)T1_objc_msg(
            nserror,
            ags->sel_description);
        char * error_desc = T1_objc_nsstring_to_cstring(
            nsstr_error_desc);
        if (error_desc != NULL) {
            if (T1_std_strlen(error_desc) > 400) {
                error_desc[400] = '\0';
            }
            T1_std_strcat_cap(error_recip, error_recip_cap, ": ");
            T1_std_strcat_cap(
                error_recip,
                error_recip_cap,
                error_desc);
        }
    }
}

// Sticky: does nothing if *ok is already false
static void * T1_gpu_new_shader_func(
    void * lib,
    const char * func_name,
    u8 * ok,
    char * error_recip,
    const u32 error_recip_cap)
{
    if (!*ok) { return NULL; }
    
    void * nsstring_func_name = T1_objc_nsstring_construct(func_name);
    void * func = (void *)T1_objc_msg_1arg(
        lib,
        ags->sel_new_function_with_name,
        (uintptr_t)nsstring_func_name);
    
    if (func == NULL) {
        char msg[128];
        T1_std_strcpy_cap(msg, 128, "Missing function: ");
        T1_std_strcat_cap(msg, 128, func_name);
        T1_std_strcat_cap(msg, 128, "()");
        T1_gpu_shader_attempt_failed(
            msg, NULL, ok, error_recip, error_recip_cap);
    }
    
    return func;
}

// Sticky: does nothing if *ok is already false
static void * T1_gpu_new_render_pls(
    void * desc,
    const char * pls_name,
    u8 * ok,
    char * error_recip,
    const u32 error_recip_cap)
{
    if (!*ok) { return NULL; }
    
    void * error = NULL;
    void * pls = (void *)T1_objc_msg_2arg(
        ags->device,
        ags->sel_new_render_pls_with_descriptor_error,
        (uintptr_t)desc,
        (uintptr_t)&error);
    
    if (pls == NULL) {
        char msg[128];
        T1_std_strcpy_cap(msg, 128, "Failed to create pipeline: ");
        T1_std_strcat_cap(msg, 128, pls_name);
        T1_gpu_shader_attempt_failed(
            msg, error, ok, error_recip, error_recip_cap);
    }
    
    return pls;
}

// Sticky: does nothing if *ok is already false
static void * T1_gpu_new_compute_pls(
    void * func,
    const char * pls_name,
    u8 * ok,
    char * error_recip,
    const u32 error_recip_cap)
{
    if (!*ok) { return NULL; }
    
    void * error = NULL;
    void * pls = (void *)T1_objc_msg_2arg(
        ags->device,
        ags->sel_new_compute_pls_with_func,
        (uintptr_t)func,
        (uintptr_t)&error);
    
    if (pls == NULL) {
        char msg[128];
        T1_std_strcpy_cap(msg, 128, "Failed to create pipeline: ");
        T1_std_strcat_cap(msg, 128, pls_name);
        T1_gpu_shader_attempt_failed(
            msg, error, ok, error_recip, error_recip_cap);
    }
    
    return pls;
}

// Sticky: does nothing if *ok is already false
static void * T1_gpu_build_pipeline_state(
    s32 pipeline_i,
    u32 targets,
    void * funcs[2],
    u8 * ok,
    char * error_recip,
    const u32 error_recip_cap)
{
    if (!*ok) { return NULL; }

    T1Pipeline * p = T1_pipelines + pipeline_i;

    if (p->is_compute) {
        return T1_gpu_new_compute_pls(
            funcs[0], p->vertex_fn, ok, error_recip, error_recip_cap);
    }

    void * desc = T1_gpu_new_render_pipeline_descriptor(
        funcs[0], funcs[1], targets, p->blend);
    void * pls = T1_gpu_new_render_pls(
        desc, p->fragment_fn, ok, error_recip, error_recip_cap);
    T1_objc_msg(desc, ags->sel_release);
    return pls;
}

// Sticky: does nothing if *ok is already false
static void T1_gpu_get_pipeline_funcs(
    void * lib,
    s32 pipeline_i,
    void * recip[2],
    u8 * ok,
    char * error_recip,
    const u32 error_recip_cap)
{
    T1Pipeline * p = T1_pipelines + pipeline_i;
    recip[0] = T1_gpu_new_shader_func(
        lib, p->vertex_fn, ok, error_recip, error_recip_cap);
    recip[1] = p->is_compute ?
        NULL :
        T1_gpu_new_shader_func(
            lib, p->fragment_fn, ok, error_recip, error_recip_cap);
}

static void T1_gpu_release_pipeline(
    void * funcs[2],
    void * states[T1_GPU_TARGETS_SIZE])
{
    T1_gpu_release(&funcs[0]);
    T1_gpu_release(&funcs[1]);
    for (u32 t = 0; t < T1_GPU_TARGETS_SIZE; t++) {
        T1_gpu_release(&states[t]);
    }
}

void T1_os_gpu_pipeline_added(s32 pipeline_i, u8 * good) {
    *good = 1;

    T1_assert(pipeline_i >= 0);
    T1_assert(pipeline_i < T1_PIPELINES_CAP);

    // checked when the shaders load
    if (ags == NULL || !ags->shaders_ready) { return; }

    T1_assert(ags->pipeline_funcs[pipeline_i][0] == NULL);

    void * pool = T1_objc_autorelease_pool_push();
    T1_gpu_get_pipeline_funcs(
        ags->lib,
        pipeline_i,
        ags->pipeline_funcs[pipeline_i],
        good,
        NULL,
        0);
    if (!*good) {
        T1_gpu_release_pipeline(
            ags->pipeline_funcs[pipeline_i],
            ags->pipeline_states[pipeline_i]);
    }
    T1_objc_autorelease_pool_pop(pool);
}

void T1_os_gpu_pipeline_deleted(s32 pipeline_i) {
    if (ags == NULL) { return; }

    T1_assert(pipeline_i >= 0);
    T1_assert(pipeline_i < T1_PIPELINES_CAP);

    T1_gpu_release_pipeline(
        ags->pipeline_funcs[pipeline_i],
        ags->pipeline_states[pipeline_i]);
}

/*
The state to draw (or compute) with pipeline_T1_id into targets, NULL for
T1_ID_NONE
*/
static void * T1_gpu_pipeline_state(
    const u32 pipeline_T1_id,
    u32 targets)
{
    if (pipeline_T1_id == T1_ID_NONE) { return NULL; }

    s32 i = T1_pipeline_id_to_i(pipeline_T1_id);
    T1_assert(i >= 0);
    if (i < 0) { return NULL; }

    if (T1_pipelines[i].is_compute) { targets = 0; }

    if (ags->pipeline_states[i][targets] == NULL) {
        u8 ok = 1;
        ags->pipeline_states[i][targets] = T1_gpu_build_pipeline_state(
            i, targets, ags->pipeline_funcs[i], &ok, NULL, 0);
        T1_assert(ok);
    }

    return ags->pipeline_states[i][targets];
}

// What every Metal library T1 compiles starts with
static const char * T1_gpu_metal_prelude =
    "#include <metal_stdlib>\n"
    "#include <simd/simd.h>\n"
    "using namespace metal;\n";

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
            *fatal_error = "T1_os_gpu_try_shader_source() needs an error_recip_cap of at least 512";
            return;
        }
        error_recip[0] = '\0';
    }
    
    if (!ags || !ags->metal_active) {
        *fatal_error = "T1_gpu_try_shader_source() before T1_gpu_init()";
        return;
    }
    
    u8 ok = 1;
    
    if (shader_source == NULL || shader_source[0] == '\0') {
        T1_gpu_shader_attempt_failed(
            "Empty shader source", NULL,
            &ok, error_recip, error_recip_cap);
        return;
    }
    
    void * pool = T1_objc_autorelease_pool_push();
    
    /*
    T1's shader language is a small subset of MSL. What Metal needs to
    compile it (headers, T1's functions) goes around T1's settings and GPU
    structs, then the client's shaders follow
    */
    #if T1_MIPMAPS_ACTIVE == T1_ACTIVE
    #define T1_MIP_FILTER ", mip_filter::nearest"
    #elif T1_MIPMAPS_ACTIVE == T1_INACTIVE
    #define T1_MIP_FILTER ""
    #else
    #error
    #endif
    static const char * metal_functions =
        // the row vector v times the matrix m, never write v * m
        "static inline float4 mul(float4 v, float4x4 m) { return v * m; }\n"
        "static inline float3 mul(float3 v, float3x3 m) { return v * m; }\n"
        "static inline float2 mul(float2 v, float2x2 m) { return v * m; }\n"
        // a times b, so mul(mul(v, a), b) is mul(v, mul(a, b))
        "static inline float4x4 mul(float4x4 a, float4x4 b) { return a * b; }\n"
        "static inline float3x3 mul(float3x3 a, float3x3 b) { return a * b; }\n"
        "static inline float2x2 mul(float2x2 a, float2x2 b) { return a * b; }\n"
        // on a buffer of uints, index i: see COMPUTE in T1.h
        "#define T1_ATOMIC_AT(b, i) ((device atomic_uint *)&(b)[i])\n"
        "#define T1_atomic_load(b, i) atomic_load_explicit("
            "T1_ATOMIC_AT(b, i), memory_order_relaxed)\n"
        "#define T1_atomic_store(b, i, v) atomic_store_explicit("
            "T1_ATOMIC_AT(b, i), (v), memory_order_relaxed)\n"
        "#define T1_atomic_add(b, i, v) atomic_fetch_add_explicit("
            "T1_ATOMIC_AT(b, i), (v), memory_order_relaxed)\n"
        "#define T1_atomic_min(b, i, v) atomic_fetch_min_explicit("
            "T1_ATOMIC_AT(b, i), (v), memory_order_relaxed)\n"
        "#define T1_atomic_max(b, i, v) atomic_fetch_max_explicit("
            "T1_ATOMIC_AT(b, i), (v), memory_order_relaxed)\n"
        "#define T1_atomic_and(b, i, v) atomic_fetch_and_explicit("
            "T1_ATOMIC_AT(b, i), (v), memory_order_relaxed)\n"
        "#define T1_atomic_or(b, i, v) atomic_fetch_or_explicit("
            "T1_ATOMIC_AT(b, i), (v), memory_order_relaxed)\n"
        "#define T1_atomic_xor(b, i, v) atomic_fetch_xor_explicit("
            "T1_ATOMIC_AT(b, i), (v), memory_order_relaxed)\n"
        "#define T1_atomic_exchange(b, i, v) atomic_exchange_explicit("
            "T1_ATOMIC_AT(b, i), (v), memory_order_relaxed)\n"
        "static inline uint t1_atomic_cas(\n"
        "    device atomic_uint * a, uint expected, uint v)\n"
        "{\n"
        "    uint seen = expected;\n"
        "    while (\n"
        "        !atomic_compare_exchange_weak_explicit(\n"
        "            a, &seen, v, memory_order_relaxed, memory_order_relaxed)"
            " &&\n"
        "        seen == expected)\n"
        "    {\n"
        "    }\n"
        "    return seen;\n"
        "}\n"
        "#define T1_atomic_compare_exchange(b, i, e, v) t1_atomic_cas("
            "T1_ATOMIC_AT(b, i), (e), (v))\n"
        "#define T1_threadgroup_barrier() "
            "threadgroup_barrier(mem_flags::mem_threadgroup)\n"
        // every texture, the texture(0) of every pass
        "typedef array<texture2d_array<float>, "
            T1_TEX_STR(T1_TEXARRAYS_CAP) "> T1Textures;\n"
        // a compute pass's \"write_tex\", texture(T1_WRITE_TEX_I)
        "typedef texture2d<float, access::read_write> T1WriteTex;\n"
        "constexpr sampler T1_nearest_smp(\n"
        "    mag_filter::nearest, min_filter::nearest,\n"
        "    address::clamp_to_edge);\n"
        "constexpr sampler T1_linear_smp(\n"
        "    mag_filter::linear, min_filter::linear,\n"
        "    address::clamp_to_edge" T1_MIP_FILTER ");\n"
        "constexpr sampler T1_linear_repeat_smp(\n"
        "    mag_filter::linear, min_filter::linear,\n"
        "    address::repeat" T1_MIP_FILTER ");\n"
        // an A8 texture's red (its only channel) as white with that alpha
        "static inline float4 t1_a8(u32 tex, float4 s) {\n"
        "    return T1_TEX_ARRAY_I(tex) == "
            T1_TEX_STR(T1_A8_TEXARRAY) "u ?\n"
        "        float4(1.0f, 1.0f, 1.0f, s.r) : s;\n"
        "}\n"
        // the T1Tex tex at uv (0 to 1, top left is 0, 0)
        "static inline float4 T1_sample_nearest(\n"
        "    T1Textures t, u32 tex, float2 uv)\n"
        "{\n"
        "    return t1_a8(tex, t[T1_TEX_ARRAY_I(tex)].sample(\n"
        "        T1_nearest_smp, uv, T1_TEX_SLICE_I(tex)));\n"
        "}\n"
        "static inline float4 T1_sample_linear(\n"
        "    T1Textures t, u32 tex, float2 uv)\n"
        "{\n"
        "    return t1_a8(tex, t[T1_TEX_ARRAY_I(tex)].sample(\n"
        "        T1_linear_smp, uv, T1_TEX_SLICE_I(tex)));\n"
        "}\n"
        "static inline float4 T1_sample_linear_repeat(\n"
        "    T1Textures t, u32 tex, float2 uv)\n"
        "{\n"
        "    return t1_a8(tex, t[T1_TEX_ARRAY_I(tex)].sample(\n"
        "        T1_linear_repeat_smp, uv, T1_TEX_SLICE_I(tex)));\n"
        "}\n"
        // the pixel of tex at pos (top left is 0, 0)
        "static inline float4 T1_read(T1Textures t, u32 tex, uint2 pos) {\n"
        "    return t1_a8(tex,\n"
        "        t[T1_TEX_ARRAY_I(tex)].read(pos, T1_TEX_SLICE_I(tex)));\n"
        "}\n"
        "static inline float4 T1_write_tex_read(T1WriteTex t, uint2 pos) {\n"
        "    return t.read(pos);\n"
        "}\n"
        "static inline void T1_write_tex_write(\n"
        "    T1WriteTex t, uint2 pos, float4 color)\n"
        "{\n"
        "    t.write(color, pos);\n"
        "}\n"
        "static inline uint2 T1_write_tex_size(T1WriteTex t) {\n"
        "    return uint2(t.get_width(), t.get_height());\n"
        "}\n";
    #undef T1_MIP_FILTER
    const char * parts[5] = {
        T1_gpu_metal_prelude,
        T1_embedded_data_shader_settings,
        T1_embedded_data_shader_includes,
        metal_functions,
        shader_source,
    };
    u32 full_source_cap = 1;
    for (u32 i = 0; i < 5; i++) {
        full_source_cap += (u32)T1_std_strlen(parts[i]);
    }
    char * full_source = T1_mem_malloc_managed(full_source_cap);
    full_source[0] = '\0';
    for (u32 i = 0; i < 5; i++) {
        T1_std_strcat_cap(full_source, full_source_cap, parts[i]);
    }
    
    // stringWithUTF8String: copies, so we can free right away
    void * nsstr_source = T1_objc_nsstring_construct(full_source);
    T1_mem_free_managed(full_source);
    
    // Metal also reports mere warnings through 'error', so only a
    // NULL library counts as a failure
    void * error = NULL;
    void * lib = (void *)T1_objc_msg_3arg(
        ags->device,
        ags->sel_new_lib_with_source_options_error,
        (uintptr_t)nsstr_source,
        /* options: */ (uintptr_t)NULL,
        /* error: */ (uintptr_t)&error);
    
    if (lib == NULL) {
        T1_gpu_shader_attempt_failed(
            "Failed to compile shaders", error,
            &ok, error_recip, error_recip_cap);
        T1_objc_autorelease_pool_pop(pool);
        return;
    }
    
    // Build every pipeline into locals first, so a failed attempt
    // leaves any previously loaded shaders untouched
    void * (* new_funcs)[2] = T1_mem_malloc_managed(
        sizeof(void *) * 2 * T1_PIPELINES_CAP);
    void * (* new_states)[T1_GPU_TARGETS_SIZE] = T1_mem_malloc_managed(
        sizeof(void *) * T1_GPU_TARGETS_SIZE * T1_PIPELINES_CAP);
    T1_std_memset(new_funcs, 0, sizeof(void *) * 2 * T1_PIPELINES_CAP);
    T1_std_memset(
        new_states,
        0,
        sizeof(void *) * T1_GPU_TARGETS_SIZE * T1_PIPELINES_CAP);

    for (s32 i = 0; i < (s32)T1_pipelines_size; i++) {
        if (T1_pipelines[i].id == T1_ID_NONE) { continue; }

        T1_gpu_get_pipeline_funcs(
            lib, i, new_funcs[i], &ok, error_recip, error_recip_cap);

        // Rebuild the states in use. Pipelines without any get one, so
        // their shaders are known to link before they're first drawn with
        b8 any_states = 0;
        for (u32 t = 0; t < T1_GPU_TARGETS_SIZE; t++) {
            if (ags->pipeline_states[i][t] == NULL) { continue; }
            any_states = 1;
            new_states[i][t] = T1_gpu_build_pipeline_state(
                i, t, new_funcs[i], &ok, error_recip, error_recip_cap);
        }
        if (!any_states) {
            u32 t = T1_pipelines[i].is_compute ? 0 : (
                T1_GPU_TARGET_COLOR_0 |
                T1_GPU_TARGET_DEPTH);
            new_states[i][t] = T1_gpu_build_pipeline_state(
                i, t, new_funcs[i], &ok, error_recip, error_recip_cap);
        }
    }

    for (s32 i = 0; i < T1_PIPELINES_CAP; i++) {
        if (ok) {
            T1_gpu_release_pipeline(
                ags->pipeline_funcs[i], ags->pipeline_states[i]);
            ags->pipeline_funcs[i][0] = new_funcs[i][0];
            ags->pipeline_funcs[i][1] = new_funcs[i][1];
            for (u32 t = 0; t < T1_GPU_TARGETS_SIZE; t++) {
                ags->pipeline_states[i][t] = new_states[i][t];
            }
        } else {
            T1_gpu_release_pipeline(new_funcs[i], new_states[i]);
        }
    }
    T1_mem_free_managed(new_funcs);
    T1_mem_free_managed(new_states);

    if (!ok) {
        T1_gpu_release(&lib);
        T1_objc_autorelease_pool_pop(pool);
        return;
    }

    T1_gpu_release(&ags->lib);
    ags->lib = lib;
    ags->shaders_ready = 1;

    *good = 1;

    T1_objc_autorelease_pool_pop(pool);
}

u8 T1_os_gpu_shaders_ready(void) {
    return ags != NULL && ags->shaders_ready;
}

b8 T1_os_gpu_samples_bc(void) {
    return ags != NULL && ags->metal_active && ags->samples_bc;
}

void T1_os_gpu_tex_deleted(u32 tex) {
    if (ags == NULL) { return; }
    // (a frame in flight keeps its own reference)
    for (u32 i = 0; i < T1_GPU_TEX_DEPTHS_CAP; i++) {
        T1GPUTexDepth * d = &ags->tex_depths[i];
        if (d->depth != NULL && d->tex == tex) {
            T1_gpu_release(&d->depth);
            d->last_used_frame = 0;
        }
    }
}

static uintptr_t T1_gpu_pixel_format(const T1TexFormat format) {
    if (format == T1_TEX_FORMAT_BC3) { return T1MTLPixelFormatBC3_RGBA; }
    if (format == T1_TEX_FORMAT_BC1) { return T1MTLPixelFormatBC1_RGBA; }
    if (format == T1_TEX_FORMAT_A8) { return T1MTLPixelFormatR8Unorm; }
    return T1MTLPixelFormatRGBA8Unorm;
}

void T1_os_gpu_update_capacity_if_needed(
    s32 tex_array_i)
{
    if (!ags || !ags->metal_active) { return; }
    
    T1_assert(tex_array_i >=  0);
    T1_assert(tex_array_i <  31);
    u8 copy_prev = 0;
    void * prev_copy = NULL;
    
    if (T1_tex_arrays[tex_array_i].deleted) {
        T1_gpu_release(&ags->metal_textures[tex_array_i]);
        return;
    } else if (
        ags->metal_textures[tex_array_i] == NULL ||
        T1_objc_msg(
            ags->metal_textures[tex_array_i],
            ags->sel_pixel_format) !=
                T1_gpu_pixel_format(T1_tex_arrays[tex_array_i].format) ||
            T1_tex_arrays[tex_array_i].single_img_width !=
                T1_objc_msg(
                    ags->metal_textures[tex_array_i],
                    ags->sel_width) ||
            T1_tex_arrays[tex_array_i].single_img_height !=
                T1_objc_msg(
                    ags->metal_textures[tex_array_i],
                    ags->sel_height))
    {
        T1_gpu_release(&ags->metal_textures[tex_array_i]);
        copy_prev = 0;
    } else if (
        T1_tex_arrays[tex_array_i].images_size >
            T1_objc_msg(
                ags->metal_textures[tex_array_i],
                ags->sel_array_length))
    {
        copy_prev = 1;
        prev_copy = ags->metal_textures[tex_array_i];
        ags->metal_textures[tex_array_i] = NULL;
    } else {
        return;
    }
    
    void * texture_descriptor =
        (void *)T1_objc_msg(
            ags->class_mtl_texture_desc,
            ags->sel_new);
    if (!texture_descriptor) { return; }
    T1_objc_msg_1arg(
        texture_descriptor,
        ags->sel_set_texture_type,
        T1MTLTextureType2DArray);
    /*
    Room for twice the slices it had (up to T1_TEX_SLICES_CAP): a texture
    array that keeps getting new slices (a font's glyphs) is made again and
    copied only now and then, not for every slice
    */
    uintptr_t slices = T1_tex_arrays[tex_array_i].images_size;
    if (copy_prev) {
        const uintptr_t doubled =
            T1_objc_msg(prev_copy, ags->sel_array_length) * 2;
        if (doubled > slices) { slices = doubled; }
        if (slices > T1_TEX_SLICES_CAP) { slices = T1_TEX_SLICES_CAP; }
        if (slices < T1_tex_arrays[tex_array_i].images_size) {
            slices = T1_tex_arrays[tex_array_i].images_size;
        }
    }
    T1_objc_msg_1arg(
        texture_descriptor,
        ags->sel_set_array_length,
        slices);
    T1_objc_msg_1arg(
        texture_descriptor,
        ags->sel_set_pixel_format,
        T1_gpu_pixel_format(T1_tex_arrays[tex_array_i].format));
    T1_objc_msg_1arg(
        texture_descriptor,
        ags->sel_set_storage_mode,
        T1MTLStorageModePrivate);
    
    // any rgba8 texture can be sampled, drawn to and written by compute
    // passes, a compressed one only sampled
    const b8 compressed =
        T1_tex_arrays[tex_array_i].format != T1_TEX_FORMAT_RGBA8;
    T1_objc_msg_1arg(
        texture_descriptor,
        ags->sel_set_usage,
        compressed ?
            T1MTLTextureUsageShaderRead :
            (T1MTLTextureUsageShaderRead |
                T1MTLTextureUsageShaderWrite |
                T1MTLTextureUsageRenderTarget));
    T1_objc_msg_1arg(
        texture_descriptor,
        ags->sel_set_width,
        T1_tex_arrays[tex_array_i].single_img_width);
    T1_objc_msg_1arg(
        texture_descriptor,
        ags->sel_set_height,
        T1_tex_arrays[tex_array_i].single_img_height);
    
    #if T1_MIPMAPS_ACTIVE == T1_ACTIVE
    // one level per halving of the longest side, down to 1 pixel
    const u32 mip_w = T1_tex_arrays[tex_array_i].single_img_width;
    const u32 mip_h = T1_tex_arrays[tex_array_i].single_img_height;
    uintptr_t mip_levels = 1;
    for (u32 side = mip_w > mip_h ? mip_w : mip_h; side > 1; side /= 2) {
        mip_levels += 1;
    }
    T1_objc_msg_1arg(
        texture_descriptor,
        ags->sel_set_mipmap_level_count,
        tex_array_i == 0 || compressed ? 1 : mip_levels);
    #elif T1_MIPMAPS_ACTIVE == T1_INACTIVE
    T1_objc_msg_1arg(
        texture_descriptor,
        ags->sel_set_mipmap_level_count,
        1);
    #else
    #error
    #endif
    
    T1_assert(ags->metal_textures[tex_array_i] == NULL);
    ags->metal_textures[tex_array_i] = (void *)T1_objc_msg_1arg(
        ags->device,
        ags->sel_new_tex_with_desc,
        (uintptr_t)texture_descriptor);
    T1_assert(ags->metal_textures[tex_array_i] != NULL);
    T1_gpu_release(&texture_descriptor);
    
    T1_tex_arrays[tex_array_i].gpu_capacity = (u32)slices;
    
    if (copy_prev) {
        void * combuf = (void *)T1_objc_msg(
            ags->command_queue,
            ags->sel_command_buffer);
        void * blitenc = (void *)T1_objc_msg(
            combuf,
            ags->sel_blit_command_encoder);
        
        T1_objc_msg_2arg(
            blitenc,
            ags->sel_copy_from_texture_to_texture,
            (uintptr_t)prev_copy,
            (uintptr_t)ags->metal_textures[tex_array_i]);
        T1_objc_msg(blitenc, ags->sel_end_encoding);
        
        /*
        No waiting: the command buffer keeps the old texture until it's
        copied, and runs before anything committed after it (the frame,
        whose first blits are the waiting texture updates)
        */
        T1_objc_msg(combuf, ags->sel_commit);
        
        // We were its only owner once metal_textures moved on
        T1_gpu_release(&prev_copy);
    }
}

void T1_os_gpu_delete_texture_array(
    const s32 array_i)
{
    T1_gpu_release(&ags->metal_textures[array_i]);
}

#if T1_TEXTURES_ACTIVE == T1_ACTIVE
#elif T1_TEXTURES_ACTIVE == T1_INACTIVE
// Pass
#else
#error
#endif

#if T1_MIPMAPS_ACTIVE == T1_ACTIVE
void T1_os_gpu_generate_mipmaps_for_texture_array(
    s32 texture_array_i)
{
    if (!ags || !ags->metal_active) { return; }

    // no mipmaps for font
    T1_assert(texture_array_i != 0);

    void * combuf = (void *)T1_objc_msg(
        ags->command_queue,
        ags->sel_command_buffer);
    
    // Create a blit command encoder
    void * blit_mipmap_encoder = (void *)T1_objc_msg(
        combuf,
        ags->sel_blit_command_encoder);
    
    T1_objc_msg_1arg(
        blit_mipmap_encoder,
        ags->sel_generate_mipmaps_for_texture,
        (uintptr_t)ags->metal_textures[texture_array_i]);
    
    T1_objc_msg(
        blit_mipmap_encoder,
        ags->sel_end_encoding);
    
    T1_objc_msg(combuf, ags->sel_commit);
    T1_objc_msg(combuf, ags->sel_wait_until_completed);
}
#elif T1_MIPMAPS_ACTIVE == T1_INACTIVE
// Pass
#else
#error
#endif

typedef void (* T1GPUCopyBufToTexFn)(
    void *, void *,
    /* copyFromBuffer:(id<MTLBuffer>): */ void *,
    /* sourceOffset:(NSUInteger): */ uintptr_t,
    /* sourceBytesPerRow:(NSUInteger): */ uintptr_t,
    /* sourceBytesPerImage:(NSUInteger): */ uintptr_t,
    /* sourceSize:(MTLSize): */ T1MTLSize,
    /* toTexture:(id<MTLTexture>): */ void *,
    /* destinationSlice:(NSUInteger): */ uintptr_t,
    /* destinationLevel:(NSUInteger): */ uintptr_t,
    /* destinationOrigin:(MTLOrigin): */ T1MTLOrigin);

// (below, with the T1Buf writes it joins)
static u8 T1_gpu_queue_tex_write(
    const s32 tex_array_i,
    const s32 tex_slice_i,
    const u32 x,
    const u32 y,
    const u32 w,
    const u32 h,
    const u8 * pixels);

static void T1_gpu_encode_buf_writes(void * combuf);

void T1_os_gpu_write_tex_slice(
    s32 tex_array_i,
    s32 tex_slice_i,
    u32 x,
    u32 y,
    u32 w,
    u32 h,
    const u8 * pixels)
{
    if (!ags || !ags->metal_active) { return; }
    
    const u8 * rgba = pixels;
    T1_assert(rgba != NULL);
    T1_assert(tex_slice_i >= 0);
    T1_assert(tex_array_i >= 0);
    T1_assert(tex_array_i < T1_TEXARRAYS_CAP);
    if (rgba == NULL) { return; }
    
    T1_os_gpu_update_capacity_if_needed(tex_array_i);
    
    T1_assert(x + w <= T1_tex_arrays[tex_array_i].single_img_width);
    T1_assert(y + h <= T1_tex_arrays[tex_array_i].single_img_height);
    
    /*
    Usually copied into the frame's staging and left for the next frame,
    which copies it to the texture before it draws anything
    (T1_gpu_queue_tex_write()): no waiting here. Sent now, and waited for,
    only if it doesn't fit the staging, or when mipmaps are made right
    after this (they'd be made of the pixels before it)
    */
    const T1TexFormat format = T1_tex_arrays[tex_array_i].format;
    #if T1_MIPMAPS_ACTIVE == T1_ACTIVE
    // (a compressed array has no mipmaps)
    const u8 queued = format == T1_TEX_FORMAT_RGBA8 ? 0 :
        T1_gpu_queue_tex_write(tex_array_i, tex_slice_i, x, y, w, h, rgba);
    #elif T1_MIPMAPS_ACTIVE == T1_INACTIVE
    const u8 queued = T1_gpu_queue_tex_write(
        tex_array_i, tex_slice_i, x, y, w, h, rgba);
    #else
    #error
    #endif
    if (queued) { return; }
    
    // (now: a buffer of its own, page aligned for Metal to use as it is)
    const u32 rgba_size = T1_tex_format_bytes(format, w, h);
    u32 temp_buf_cap = rgba_size;
    T1_assert(temp_buf_cap > 0);
    while (temp_buf_cap % T1_mem_page_size != 0) {
        temp_buf_cap++;
    }
    
    vm_address_t vm_ptr;
    vm_size_t vm_size = temp_buf_cap;  // Already a page multiple
    kern_return_t err = vm_allocate(mach_task_self(), &vm_ptr, vm_size, VM_FLAGS_ANYWHERE);
    if (err != KERN_SUCCESS) {
        T1_assert(0);
        return;
    }
    
    u8 * temp_src_buf_ptr = (u8 *)vm_ptr;
    // (vm_allocate()'s pages come zeroed: only the pixels to copy)
    T1_std_memcpy(temp_src_buf_ptr, rgba, rgba_size);
    
    void * temp_source_buf = (void *)T1_objc_msg_4arg(
        ags->device,
        ags->sel_new_buffer_with_bytes_no_copy,
        (uintptr_t)temp_src_buf_ptr,
        temp_buf_cap,
        T1MTLResourceStorageModeShared,
        (uintptr_t)NULL);
    
    if (temp_source_buf == NULL) {
        T1_assert(0);
        vm_deallocate(mach_task_self(), vm_ptr, vm_size);
        return;
    }
    
    void * combuf = (void *)T1_objc_msg(
        ags->command_queue,
        ags->sel_command_buffer);
    // (the writes waiting go first: one to this slice comes before this one)
    T1_gpu_encode_buf_writes(combuf);
    
    void * blit_copy_encoder = (void *)T1_objc_msg(
        combuf,
        ags->sel_blit_command_encoder);
    
    ((T1GPUCopyBufToTexFn)T1_objc_unsafe_get_raw_msg_send())(
        blit_copy_encoder,
        ags->sel_copy_from_buffer_source_offset_source_bytes_per_row,
        temp_source_buf,
        0,
        T1_tex_format_row_bytes(format, w),
        rgba_size,
        T1_mtlsize_make(w, h, 1),
        ags->metal_textures[tex_array_i],
        (uintptr_t)tex_slice_i,
        0,
        T1_mtlorigin_make(x, y, 0));
    
    T1_objc_msg(blit_copy_encoder, ags->sel_end_encoding);
    
    T1_objc_msg(combuf, ags->sel_commit);
    T1_objc_msg(combuf, ags->sel_wait_until_completed);
    
    T1_gpu_release(&temp_source_buf);
    vm_deallocate(mach_task_self(), vm_ptr, vm_size);
}


/*
Returns a fresh, autoreleased MTLRenderPassDescriptor with no attachments,
so each pass starts from a clean slate instead of inheriting the previous
pass's settings. It lives until the frame's autorelease pool is popped.
*/
static void * T1_gpu_new_render_pass_descriptor(void) {
    return (void *)T1_objc_msg(
        ags->class_mtl_render_pass_desc,
        ags->sel_render_pass_desc);
}


// A new depth buffer of width * height, NULL if Metal refused
static void * T1_gpu_new_depth_texture(u32 width, u32 height) {
    void * desc = (void *)T1_objc_msg(
        ags->class_mtl_texture_desc,
        ags->sel_new);
    if (!desc) { return NULL; }
    
    T1_objc_msg_1arg(desc, ags->sel_set_texture_type, T1MTLTextureType2D);
    T1_objc_msg_1arg(
        desc, ags->sel_set_pixel_format, T1MTLPixelFormatDepth32Float);
    T1_objc_msg_1arg(desc, ags->sel_set_width, width);
    T1_objc_msg_1arg(desc, ags->sel_set_height, height);
    T1_objc_msg_1arg(
        desc, ags->sel_set_storage_mode, T1MTLStorageModePrivate);
    T1_objc_msg_1arg(
        desc,
        ags->sel_set_usage,
        T1MTLTextureUsageRenderTarget |
        T1MTLTextureUsageShaderRead);
    
    void * depth = (void *)T1_objc_msg_1arg(
        ags->device,
        ags->sel_new_tex_with_desc,
        (uintptr_t)desc);
    T1_gpu_release(&desc);
    return depth;
}

/*
The depth buffer of a pass's "depth_tex", made (again) when it's new or its
size changed. *clear is set for the first pass of the frame using it.
When all slots are taken, the one used longest ago is reused.
*/
static void * T1_gpu_tex_depth(u32 tex, u32 width, u32 height, b8 * clear) {
    T1GPUTexDepth * found = NULL;
    T1GPUTexDepth * oldest = &ags->tex_depths[0];
    for (u32 i = 0; i < T1_GPU_TEX_DEPTHS_CAP; i++) {
        T1GPUTexDepth * d = &ags->tex_depths[i];
        if (d->depth != NULL && d->tex == tex) { found = d; break; }
        if (d->last_used_frame < oldest->last_used_frame) { oldest = d; }
    }
    
    if (found == NULL) {
        found = oldest;
        T1_gpu_release(&found->depth);
        found->tex = tex;
    }
    
    if (
        found->depth == NULL ||
        found->width != width ||
        found->height != height)
    {
        T1_gpu_release(&found->depth);
        found->depth = T1_gpu_new_depth_texture(width, height);
        found->width = width;
        found->height = height;
        found->cleared = 0;
    }
    
    found->last_used_frame = ags->frames_encoded + 1;
    *clear = !found->cleared;
    found->cleared = 1;
    return found->depth;
}

/*
Returns a new texture view (that the caller owns and must release) of one
slice of a texture array.
*/
static void * get_tex_slice(
    s32 at_array_i,
    s32 at_slice_i)
{
    T1_assert(at_array_i >= 0);
    T1_assert(at_array_i < T1_TEXARRAYS_CAP);
    T1_assert(at_slice_i >= 0);
    
    void * parent = ags->metal_textures[at_array_i];
    
    T1NSRange ns_range_level = T1_nsrange_make(
        0,
        T1_objc_msg(
            parent,
            ags->sel_mipmap_level_count));
    T1NSRange ns_range_slice = T1_nsrange_make(
        (uintptr_t)at_slice_i,
        1);
    
    void * retval = ((newTextureViewFuncType)T1_objc_unsafe_get_raw_msg_send())(
        parent,
        ags->sel_new_texture_view_with_pixel_format,
        T1_objc_msg(parent, ags->sel_pixel_format),
        T1MTLTextureType2D,
        ns_range_level,
        ns_range_slice);
    
    return retval;
}

static void T1_gpu_bind_texture_arrays(
    void * encoder,
    void * sel_set_texture_at_index)
{
    #if T1_TEXTURES_ACTIVE == T1_ACTIVE
    for (
        u32 i = 0;
        i < T1_TEXARRAYS_CAP;
        i++)
    {
        if (ags->metal_textures[i] != NULL) {
            T1_objc_msg_2arg(encoder,
                sel_set_texture_at_index,
                (uintptr_t)ags->metal_textures[i],
                i);
        }
    }
    #elif T1_TEXTURES_ACTIVE == T1_INACTIVE
    T1_objc_msg_2arg(encoder,
        sel_set_texture_at_index,
        (uintptr_t)ags->metal_textures[0],
        0);
    #else
    #error
    #endif
}

/*
What a pass's T1Tex draws into: a new view of the texture's slice that
*owned says the caller releases. NULL if the texture doesn't exist (yet).
*/
static void * T1_gpu_pass_target(
    const u32 tex,
    b8 * owned)
{
    *owned = 0;

    if (tex == T1_TEX_NONE) { return NULL; }

    s32 array_i = T1_TEX_ARRAY_I(tex);
    s32 slice_i = T1_TEX_SLICE_I(tex);
    T1_assert(array_i >= 0);
    T1_assert(array_i < T1_TEXARRAYS_CAP);
    if (
        array_i >= T1_TEXARRAYS_CAP ||
        ags->metal_textures[array_i] == NULL)
    {
        return NULL;
    }

    *owned = 1;
    return get_tex_slice(array_i, slice_i);
}

typedef void (* T1GPUCopyBufFn)(
    void *, void *, void *, uintptr_t, void *, uintptr_t, uintptr_t);

// Encodes the waiting writes (T1_buf_write(), texture updates) into
// combuf, before anything else
static void T1_gpu_encode_buf_writes(void * combuf) {
    if (ags->buf_writes_size == 0) { return; }
    
    void * blit = (void *)T1_objc_msg(combuf, ags->sel_blit_command_encoder);
    for (u32 i = 0; i < ags->buf_writes_size; i++) {
        T1GPUBufWrite * w = ags->buf_writes + i;
        if (w->tex_array_i >= 0) {
            // (a texture deleted, or made again at another size, since: the
            // write is for what was there)
            void * texture = ags->metal_textures[w->tex_array_i];
            if (
                texture != NULL &&
                T1_tex_arrays[w->tex_array_i].single_img_width == w->tex_w &&
                T1_tex_arrays[w->tex_array_i].single_img_height == w->tex_h &&
                T1_tex_arrays[w->tex_array_i].format == w->tex_format &&
                (uintptr_t)w->tex_slice_i <
                    T1_objc_msg(texture, ags->sel_array_length))
            {
                ((T1GPUCopyBufToTexFn)T1_objc_unsafe_get_raw_msg_send())(
                    blit,
                    ags->sel_copy_from_buffer_source_offset_source_bytes_per_row,
                    w->staging,
                    (uintptr_t)w->staging_offset,
                    (uintptr_t)T1_tex_format_row_bytes(w->tex_format, w->w),
                    (uintptr_t)w->size,
                    T1_mtlsize_make(w->w, w->h, 1),
                    texture,
                    (uintptr_t)w->tex_slice_i,
                    0,
                    T1_mtlorigin_make(w->x, w->y, 0));
            }
            T1_gpu_release(&w->staging);
            continue;
        }
        T1_assert(ags->bufs[w->buf_i] != NULL);
        ((T1GPUCopyBufFn)T1_objc_unsafe_get_raw_msg_send())(
            blit,
            ags->sel_copy_from_buffer_source_offset_to_buffer,
            /* copyFromBuffer: */ w->staging,
            /* sourceOffset: */ (uintptr_t)w->staging_offset,
            /* toBuffer: */ ags->bufs[w->buf_i],
            /* destinationOffset: */ (uintptr_t)w->offset,
            /* size: */ (uintptr_t)w->size);
        // the command buffer keeps it until the copy is done
        T1_gpu_release(&w->staging);
    }
    T1_objc_msg(blit, ags->sel_end_encoding);
    
    ags->buf_writes_size = 0;
    
    // its staging can be reused once this combuf is done
    T1GPUStaging * st = &ags->staging[ags->frame_i];
    T1_gpu_release(&st->combuf);
    st->combuf = (void *)T1_objc_msg(combuf, ags->sel_retain);
    st->used = 0;
}

/*
Room for size bytes (T1_GPU_STAGING_MAX_SIZE at most) in this frame's
staging, waiting for the GPU if it still copies from it (from
T1_FRAMES_CAP frames ago). Returns the buffer (retained for the caller) and
the offset; NULL with *full set if it's at its largest and has no room left
(then the writes so far must go first, see T1_os_gpu_buf_write())
*/
static void * T1_gpu_staging_alloc(u64 size, u64 * offset, u8 * full) {
    *full = 0;
    T1_assert(size <= T1_GPU_STAGING_MAX_SIZE);
    T1GPUStaging * st = &ags->staging[ags->frame_i];
    
    if (st->combuf != NULL) {
        if (
            T1_objc_msg(st->combuf, ags->sel_status) <
                T1MTLCommandBufferStatusCompleted)
        {
            T1_objc_msg(st->combuf, ags->sel_wait_until_completed);
        }
        T1_gpu_release(&st->combuf);
        st->used = 0;
    }
    
    // 16 byte aligned, blits need multiples of 4
    u64 at = (st->used + 15) & ~(u64)15;
    if (st->buffer == NULL || at + size > st->capacity) {
        if (st->buffer != NULL && st->capacity >= T1_GPU_STAGING_MAX_SIZE) {
            *full = 1;
            return NULL;
        }
        // Earlier writes keep the old buffer alive until they're copied
        u64 capacity = st->capacity * 2;
        if (capacity < T1_GPU_STAGING_MIN_SIZE) {
            capacity = T1_GPU_STAGING_MIN_SIZE;
        }
        while (capacity < size) { capacity *= 2; }
        if (capacity > T1_GPU_STAGING_MAX_SIZE) {
            capacity = T1_GPU_STAGING_MAX_SIZE;
        }
        
        T1_gpu_release(&st->buffer);
        st->buffer = (void *)T1_objc_msg_2arg(
            ags->device,
            ags->sel_new_buf_with_len_options,
            (uintptr_t)capacity,
            T1MTLResourceStorageModeShared);
        T1_assert(st->buffer != NULL);
        if (st->buffer == NULL) { st->capacity = 0; return NULL; }
        st->capacity = capacity;
        at = 0;
    }
    
    st->used = at + size;
    *offset = at;
    return (void *)T1_objc_msg(st->buffer, ags->sel_retain);
}

void T1_os_gpu_buf_new(u32 buf_i, u64 size, u8 * good) {
    *good = 0;
    T1_assert(buf_i < T1_BUFS_CAP);
    if (!ags || !ags->metal_active || buf_i >= T1_BUFS_CAP) { return; }
    T1_assert(ags->bufs[buf_i] == NULL);
    
    // Metal zero-fills new buffers
    ags->bufs[buf_i] = (void *)T1_objc_msg_2arg(
        ags->device,
        ags->sel_new_buf_with_len_options,
        (uintptr_t)size,
        T1MTLResourceStorageModePrivate);
    *good = ags->bufs[buf_i] != NULL;
}

void T1_os_gpu_buf_write(
    u32 buf_i,
    u64 offset,
    const void * data,
    u64 size)
{
    if (!ags || !ags->metal_active) { return; }
    T1_assert(buf_i < T1_BUFS_CAP && ags->bufs[buf_i] != NULL);
    
    // a piece at a time, T1_GPU_STAGING_MAX_SIZE at most (see there)
    const u8 * from = (const u8 *)data;
    u64 done = 0;
    while (done < size) {
        const u64 left = size - done;
        const u64 piece =
            left < T1_GPU_STAGING_MAX_SIZE ? left : T1_GPU_STAGING_MAX_SIZE;
        
        // Too many waiting: apply them now, in a command buffer of their
        // own. It's committed first, so it still runs before the next frame.
        if (ags->buf_writes_size >= T1_GPU_BUF_WRITES_CAP) {
            void * combuf = (void *)T1_objc_msg(
                ags->command_queue,
                ags->sel_command_buffer);
            T1_gpu_encode_buf_writes(combuf);
            T1_objc_msg(combuf, ags->sel_commit);
        }
        
        u64 staging_offset = 0;
        u8 full = 0;
        void * staging = T1_gpu_staging_alloc(piece, &staging_offset, &full);
        if (full) {
            // the staging is full: the writes so far go now, the same way
            // (and the staging waits for them, then it's empty)
            void * combuf = (void *)T1_objc_msg(
                ags->command_queue,
                ags->sel_command_buffer);
            T1_gpu_encode_buf_writes(combuf);
            T1_objc_msg(combuf, ags->sel_commit);
            staging = T1_gpu_staging_alloc(piece, &staging_offset, &full);
        }
        if (staging == NULL) { return; }
        T1_std_memcpy(
            (u8 *)T1_objc_msg(staging, ags->sel_contents) + staging_offset,
            from + done,
            piece);
        
        T1GPUBufWrite * w = ags->buf_writes + ags->buf_writes_size;
        ags->buf_writes_size += 1;
        w->staging = staging;
        w->staging_offset = staging_offset;
        w->offset = offset + done;
        w->size = piece;
        w->buf_i = buf_i;
        w->tex_array_i = -1;
        done += piece;
    }
}

/*
A texture slice's pixels (in its array's format) for the next frame's first blit,
like T1_os_gpu_buf_write(): copied into staging now, no waiting. 0 if it
doesn't fit the staging (T1_GPU_STAGING_MAX_SIZE): the caller sends it now
*/
static u8 T1_gpu_queue_tex_write(
    const s32 tex_array_i,
    const s32 tex_slice_i,
    const u32 x,
    const u32 y,
    const u32 w,
    const u32 h,
    const u8 * pixels)
{
    const T1TexFormat format = T1_tex_arrays[tex_array_i].format;
    const u64 size = T1_tex_format_bytes(format, w, h);
    if (size == 0 || size > T1_GPU_STAGING_MAX_SIZE) { return 0; }
    
    // (too many waiting, or the staging full: those go first, as above)
    if (ags->buf_writes_size >= T1_GPU_BUF_WRITES_CAP) {
        void * combuf = (void *)T1_objc_msg(
            ags->command_queue,
            ags->sel_command_buffer);
        T1_gpu_encode_buf_writes(combuf);
        T1_objc_msg(combuf, ags->sel_commit);
    }
    u64 staging_offset = 0;
    u8 full = 0;
    void * staging = T1_gpu_staging_alloc(size, &staging_offset, &full);
    if (full) {
        void * combuf = (void *)T1_objc_msg(
            ags->command_queue,
            ags->sel_command_buffer);
        T1_gpu_encode_buf_writes(combuf);
        T1_objc_msg(combuf, ags->sel_commit);
        staging = T1_gpu_staging_alloc(size, &staging_offset, &full);
    }
    if (staging == NULL) { return 0; }
    T1_std_memcpy(
        (u8 *)T1_objc_msg(staging, ags->sel_contents) + staging_offset,
        pixels,
        size);
    
    T1GPUBufWrite * write = ags->buf_writes + ags->buf_writes_size;
    ags->buf_writes_size += 1;
    write->staging = staging;
    write->staging_offset = staging_offset;
    write->offset = 0;
    write->size = size;
    write->buf_i = 0;
    write->tex_array_i = tex_array_i;
    write->tex_slice_i = tex_slice_i;
    write->tex_w = T1_tex_arrays[tex_array_i].single_img_width;
    write->tex_h = T1_tex_arrays[tex_array_i].single_img_height;
    write->tex_format = format;
    write->x = x;
    write->y = y;
    write->w = w;
    write->h = h;
    return 1;
}

// A free read slot with a staging buffer of size, or T1_BUF_READ_NONE
static u32 T1_gpu_new_read(u64 size) {
    u32 read_i = 0;
    while (
        read_i < T1_BUF_READS_CAP &&
        ags->buf_reads[read_i].state != T1_GPU_BUF_READ_FREE)
    {
        read_i++;
    }
    if (read_i == T1_BUF_READS_CAP) { return T1_BUF_READ_NONE; }
    
    void * staging = (void *)T1_objc_msg_2arg(
        ags->device,
        ags->sel_new_buf_with_len_options,
        (uintptr_t)size,
        T1MTLResourceStorageModeShared);
    T1_assert(staging != NULL);
    if (staging == NULL) { return T1_BUF_READ_NONE; }
    
    T1GPUBufRead * r = ags->buf_reads + read_i;
    T1_std_memset(r, 0, sizeof(T1GPUBufRead));
    r->staging = staging;
    r->size = size;
    r->state = T1_GPU_BUF_READ_QUEUED;
    
    return read_i;
}

u32 T1_os_gpu_buf_read_start(u32 buf_i, u64 offset, u64 size) {
    if (!ags || !ags->metal_active) { return T1_BUF_READ_NONE; }
    T1_assert(buf_i < T1_BUFS_CAP && ags->bufs[buf_i] != NULL);
    
    u32 read_i = T1_gpu_new_read(size);
    if (read_i == T1_BUF_READ_NONE) { return T1_BUF_READ_NONE; }
    
    ags->buf_reads[read_i].offset = offset;
    ags->buf_reads[read_i].buf_i = buf_i;
    return read_i;
}

u32 T1_os_gpu_tex_read_start(u32 tex, u32 x, u32 y, u32 w, u32 h) {
    if (!ags || !ags->metal_active) { return T1_BUF_READ_NONE; }
    
    u32 read_i = T1_gpu_new_read((u64)w * h * 4);
    if (read_i == T1_BUF_READ_NONE) { return T1_BUF_READ_NONE; }
    
    T1GPUBufRead * r = ags->buf_reads + read_i;
    r->buf_i = T1_BUFS_CAP;
    r->tex = tex;
    r->tex_x = x;
    r->tex_y = y;
    r->tex_w = w;
    r->tex_h = h;
    return read_i;
}

// Copies the queued reads' bytes to their staging, after the frame's passes
static void T1_gpu_encode_buf_reads(void * combuf) {
    void * blit = NULL;
    
    for (u32 i = 0; i < T1_BUF_READS_CAP; i++) {
        T1GPUBufRead * r = ags->buf_reads + i;
        if (r->state != T1_GPU_BUF_READ_QUEUED) { continue; }
        
        if (blit == NULL) {
            blit = (void *)T1_objc_msg(
                combuf, ags->sel_blit_command_encoder);
        }
        
        // a deleted buffer or texture: staging stays zeroed
        if (r->buf_i == T1_BUFS_CAP) {
            void * array = ags->metal_textures[T1_TEX_ARRAY_I(r->tex)];
            if (array != NULL) {
                typedef void (* copy_tex_to_buf_fn)(
                    void *, void *, void *, uintptr_t, uintptr_t,
                    T1MTLOrigin, T1MTLSize, void *,
                    uintptr_t, uintptr_t, uintptr_t);
                ((copy_tex_to_buf_fn)T1_objc_unsafe_get_raw_msg_send())(
                    blit,
                    ags->sel_copy_from_texture_to_buffer,
                    array,
                    /* sourceSlice: */ T1_TEX_SLICE_I(r->tex),
                    /* sourceLevel: */ 0,
                    T1_mtlorigin_make(r->tex_x, r->tex_y, 0),
                    T1_mtlsize_make(r->tex_w, r->tex_h, 1),
                    r->staging,
                    /* destinationOffset: */ 0,
                    /* destinationBytesPerRow: */ r->tex_w * 4,
                    /* destinationBytesPerImage: */
                        r->tex_w * r->tex_h * 4);
            }
        } else if (ags->bufs[r->buf_i] != NULL) {
            ((T1GPUCopyBufFn)T1_objc_unsafe_get_raw_msg_send())(
                blit,
                ags->sel_copy_from_buffer_source_offset_to_buffer,
                /* copyFromBuffer: */ ags->bufs[r->buf_i],
                /* sourceOffset: */ (uintptr_t)r->offset,
                /* toBuffer: */ r->staging,
                /* destinationOffset: */ 0,
                /* size: */ (uintptr_t)r->size);
        }
        
        r->combuf = (void *)T1_objc_msg(combuf, ags->sel_retain);
        r->state = T1_GPU_BUF_READ_ENCODED;
    }
    
    if (blit != NULL) {
        T1_objc_msg(blit, ags->sel_end_encoding);
    }
}

u8 T1_os_gpu_buf_read_finish(u32 read_i, void * recip) {
    if (!ags || read_i >= T1_BUF_READS_CAP) { return 0; }
    
    T1GPUBufRead * r = ags->buf_reads + read_i;
    T1_assert(r->state != T1_GPU_BUF_READ_FREE);
    if (r->state != T1_GPU_BUF_READ_ENCODED) { return 0; }
    
    if (
        T1_objc_msg(r->combuf, ags->sel_status) <
            T1MTLCommandBufferStatusCompleted)
    {
        return 0;
    }
    
    T1_std_memcpy(
        recip,
        (void *)T1_objc_msg(r->staging, ags->sel_contents),
        r->size);
    
    T1_gpu_release(&r->staging);
    T1_gpu_release(&r->combuf);
    r->state = T1_GPU_BUF_READ_FREE;
    
    return 1;
}

void T1_os_gpu_buf_delete(u32 buf_i) {
    if (!ags || buf_i >= T1_BUFS_CAP) { return; }
    
    // Its waiting writes go too, the slot may get a new buffer before
    // they'd run
    u32 kept = 0;
    for (u32 i = 0; i < ags->buf_writes_size; i++) {
        if (ags->buf_writes[i].buf_i == buf_i) {
            T1_gpu_release(&ags->buf_writes[i].staging);
        } else {
            ags->buf_writes[kept] = ags->buf_writes[i];
            kept += 1;
        }
    }
    ags->buf_writes_size = kept;
    
    // frames in flight keep their own reference
    T1_gpu_release(&ags->bufs[buf_i]);
}

/*
Binds the frame's T1GPUFrameConsts, the pass's "params[k]" and its
"buf[k]"s, set_buffer and set_bytes being the encoder's
set...Buffer:offset:atIndex: and set...Bytes:length:atIndex:
*/
static void T1_gpu_bind_pass_buffers(
    void * enc,
    void * set_buffer,
    void * set_bytes,
    const T1Pass * pass)
{
    T1_objc_msg_3arg(
        enc,
        set_bytes,
        (uintptr_t)(void *)&ags->frame_consts,
        sizeof(T1GPUFrameConsts),
        T1_FRAME_CONSTS_I);
    T1_objc_msg_3arg(
        enc,
        set_bytes,
        (uintptr_t)(void *)pass->u32s.params,
        sizeof(u32) * T1_PARAMS_CAP,
        T1_PARAMS_I);
    
    for (u32 k = 0; k < T1_PASS_BUFS_CAP; k++) {
        u32 buf = pass->u32s.buf[k];
        if (buf == T1_BUF_NONE) { continue; }
        
        T1_assert(buf < T1_BUFS_CAP && ags->bufs[buf] != NULL);
        if (buf >= T1_BUFS_CAP || ags->bufs[buf] == NULL) { continue; }
        
        T1_objc_msg_3arg(
            enc,
            set_buffer,
            (uintptr_t)ags->bufs[buf],
            0,
            T1_BUFS_I + k);
    }
}

static void T1_gpu_encode_clear_pass(
    const T1Pass * pass,
    void * combuf)
{
    b8 owned;
    void * tex = T1_gpu_pass_target(pass->u32s.color_tex[0], &owned);
    if (tex == NULL) { return; }

    void * desc = T1_gpu_new_render_pass_descriptor();
    void * color_attachments = (void *)T1_objc_msg(
        desc, ags->sel_color_attachments);
    void * color_attachment_0 = (void *)T1_objc_msg_1arg(
        color_attachments, ags->sel_object_at_indexed_subscript, 0);
    T1_objc_msg_1arg(
        color_attachment_0,
        ags->sel_set_texture,
        (uintptr_t)tex);
    T1_objc_msg_1arg(
        color_attachment_0,
        ags->sel_set_load_action,
        T1MTLLoadActionClear);
    ((setClearColorFuncType)T1_objc_unsafe_get_raw_msg_send())(
        color_attachment_0,
        ags->sel_set_clear_color,
        T1_mtl_clearcolor_make(
            pass->clear_rgba[0],
            pass->clear_rgba[1],
            pass->clear_rgba[2],
            pass->clear_rgba[3]));
    T1_objc_msg_1arg(
        color_attachment_0,
        ags->sel_set_store_action,
        T1MTLStoreActionStore);

    void * enc = (void *)T1_objc_msg_1arg(
        combuf,
        ags->sel_render_cmd_enc_with_desc,
        (uintptr_t)desc);
    T1_objc_msg(enc, ags->sel_end_encoding);

    if (owned) { T1_gpu_release(&tex); }
}

/*
SHARED ENCODERS. Apple's GPUs draw an encoder's targets in on-chip tiles:
each render encoder loads its targets from memory when it starts (or
clears them, or neither) and stores them when it ends, a full picture's
traffic each way, for every encoder. The client's pass list stays exactly
as it was made; T1 runs it in fewer encoders, with the same pictures:
- a clear pass becomes the load action ("clear") of its texture in the
  encoder of the next pass that draws into it, when no pass in between
  mentions the texture: any of its u32 values. T1 can't tell which params
  are textures, so a param that only happens to be the same number keeps
  the clear a pass of its own (a lost saving, never a wrong picture)
- consecutive draw passes share one encoder when they have the same
  targets (color(k) and depth_tex) and none of them reads one (mentions
  it other than as its target). Full screen on an M4 that was no faster
  than an encoder each (letting passes with fewer targets join too, those
  left as they were, was slower: every pass then carried every target),
  but it's what a frame of passes is to these GPUs, and on others (tiled
  mobile GPUs) the saved stores and loads may count
Folding the clears saved 5% of the GPU's frame there. Other GPU APIs have
the same choice per target (Vulkan's loadOp/storeOp, render passes) or
none (D3D11: a clear is a command, passes cost no traffic), so this lives
in each backend, not in T1's API.
*/
#define T1_GPU_U32S_SIZE (sizeof(T1PassU32s) / sizeof(u32))

// any of pass's u32 values is tex
static b8 T1_gpu_pass_mentions(const T1Pass * pass, const u32 tex) {
    const u32 * v = (const u32 *)&pass->u32s;
    b8 found = 0;
    for (u32 i = 0; i < T1_GPU_U32S_SIZE; i++) { found |= v[i] == tex; }
    return found;
}

// pass mentions tex other than as its own target
static b8 T1_gpu_pass_reads(const T1Pass * pass, const u32 tex) {
    T1Pass others = *pass;
    for (u32 k = 0; k < T1_PASS_COLOR_TEXS_CAP; k++) {
        others.u32s.color_tex[k] = T1_TEX_NONE;
    }
    others.u32s.depth_tex = T1_TEX_NONE;
    return T1_gpu_pass_mentions(&others, tex);
}

static b8 T1_gpu_pass_draws(const T1Pass * pass) {
    return
        pass->kind == T1_PASS_DRAW &&
        !pass->u32s.off &&
        T1_pipeline_id_to_i(pass->pipeline) >= 0;
}

/*
For each clear pass, the draw pass whose encoder clears its texture
instead, or -1 (encoded as a pass of its own)
*/
static void T1_gpu_plan_clears(s16 * fold_into) {
    for (u32 i = 0; i < T1_passes_size; i++) {
        fold_into[i] = -1;
        const T1Pass * pass = T1_passes + i;
        if (pass->kind != T1_PASS_CLEAR || pass->u32s.off) { continue; }
        const u32 tex = pass->u32s.color_tex[0];
        if (tex == T1_TEX_NONE) { continue; }
        for (u32 j = i + 1; j < T1_passes_size; j++) {
            const T1Pass * next = T1_passes + j;
            if (next->u32s.off || !T1_gpu_pass_mentions(next, tex)) {
                continue;
            }
            // the first pass to mention it: it must draw into it
            b8 targets_it = 0;
            for (u32 k = 0; k < T1_PASS_COLOR_TEXS_CAP; k++) {
                targets_it |= next->u32s.color_tex[k] == tex;
            }
            if (
                T1_gpu_pass_draws(next) && targets_it &&
                !T1_gpu_pass_reads(next, tex))
            {
                fold_into[i] = (s16)j;
            }
            break;
        }
    }
}

/*
The end (exclusive) of the encoder that starts at draw pass first: the
passes after it that can share it (SHARED ENCODERS); its targets into
colors and *depth_tex
*/
static u32 T1_gpu_plan_encoder(
    const u32 first,
    const s16 * fold_into,
    u32 colors[T1_PASS_COLOR_TEXS_CAP],
    u32 * depth_tex)
{
    const T1Pass * pass = T1_passes + first;
    for (u32 k = 0; k < T1_PASS_COLOR_TEXS_CAP; k++) {
        colors[k] = pass->u32s.color_tex[k];
    }
    *depth_tex = pass->u32s.depth_tex;
    u32 end = first + 1;
    for (; end < T1_passes_size; end++) {
        const T1Pass * next = T1_passes + end;
        if (next->u32s.off) { continue; }
        if (next->kind == T1_PASS_CLEAR) {
            // a clear another encoder makes doesn't stop this one, unless
            // this one already draws into its texture (it comes between)
            if (fold_into[end] < 0) { break; }
            b8 attached = 0;
            for (u32 k = 0; k < T1_PASS_COLOR_TEXS_CAP; k++) {
                attached |= colors[k] == next->u32s.color_tex[0];
            }
            if (attached) { break; }
            continue;
        }
        if (!T1_gpu_pass_draws(next)) { break; }
        if (next->u32s.depth_tex != *depth_tex) { break; }
        b8 fits = 1;
        for (u32 k = 0; k < T1_PASS_COLOR_TEXS_CAP; k++) {
            fits &= next->u32s.color_tex[k] == colors[k];
        }
        if (!fits) { break; }
        // it reads none of the targets
        b8 reads = 0;
        for (u32 k = 0; k < T1_PASS_COLOR_TEXS_CAP; k++) {
            if (colors[k] != T1_TEX_NONE) {
                reads |= T1_gpu_pass_reads(next, colors[k]);
            }
        }
        if (*depth_tex != T1_TEX_NONE) {
            reads |= T1_gpu_pass_reads(next, *depth_tex);
        }
        if (reads) { break; }
    }
    return end;
}

// The draw passes from first to end (exclusive) in one encoder
static void T1_gpu_encode_draw_passes(
    const u32 first,
    const u32 end,
    const u32 colors[T1_PASS_COLOR_TEXS_CAP],
    const u32 depth_tex,
    const s16 * fold_into,
    void * combuf)
{
    // the clears it makes: of the clear passes folded into its passes
    s32 clear_from[T1_PASS_COLOR_TEXS_CAP];
    b8 has_work = 0;
    for (u32 k = 0; k < T1_PASS_COLOR_TEXS_CAP; k++) { clear_from[k] = -1; }
    for (u32 c = 0; c < T1_passes_size; c++) {
        if (fold_into[c] < (s16)first || fold_into[c] >= (s16)end) {
            continue;
        }
        for (u32 k = 0; k < T1_PASS_COLOR_TEXS_CAP; k++) {
            if (colors[k] == T1_passes[c].u32s.color_tex[0]) {
                clear_from[k] = (s32)c;
                has_work = 1;
            }
        }
    }
    for (u32 i = first; i < end; i++) {
        has_work |= T1_gpu_pass_draws(T1_passes + i) &&
            T1_passes[i].u32s.vertex_count > 0;
    }
    if (!has_work) { return; }
    
    void * desc = T1_gpu_new_render_pass_descriptor();
    void * color_attachments = (void *)T1_objc_msg(
        desc, ags->sel_color_attachments);
    
    void * targets[T1_PASS_COLOR_TEXS_CAP];
    b8 owned[T1_PASS_COLOR_TEXS_CAP];
    u32 target_bits = 0;
    for (u32 k = 0; k < T1_PASS_COLOR_TEXS_CAP; k++) {
        targets[k] = NULL;
        owned[k] = 0;
        if (colors[k] == T1_TEX_NONE) { continue; }
        
        targets[k] = T1_gpu_pass_target(colors[k], &owned[k]);
        if (targets[k] == NULL) { continue; }
        
        // every target must be the first one's size
        T1_assert(
            targets[0] == NULL ||
            (T1_objc_msg(targets[k], ags->sel_width) ==
                T1_objc_msg(targets[0], ags->sel_width) &&
             T1_objc_msg(targets[k], ags->sel_height) ==
                T1_objc_msg(targets[0], ags->sel_height)));
        
        target_bits |= (u32)(T1_GPU_TARGET_COLOR_0 << k);
        
        void * color_attachment = (void *)T1_objc_msg_1arg(
            color_attachments, ags->sel_object_at_indexed_subscript, k);
        T1_objc_msg_1arg(
            color_attachment,
            ags->sel_set_texture,
            (uintptr_t)targets[k]);
        if (clear_from[k] >= 0) {
            const f32 * rgba = T1_passes[clear_from[k]].clear_rgba;
            T1_objc_msg_1arg(
                color_attachment,
                ags->sel_set_load_action,
                T1MTLLoadActionClear);
            ((setClearColorFuncType)T1_objc_unsafe_get_raw_msg_send())(
                color_attachment,
                ags->sel_set_clear_color,
                T1_mtl_clearcolor_make(rgba[0], rgba[1], rgba[2], rgba[3]));
        } else {
            T1_objc_msg_1arg(
                color_attachment,
                ags->sel_set_load_action,
                T1MTLLoadActionLoad);
        }
        T1_objc_msg_1arg(
            color_attachment,
            ags->sel_set_store_action,
            T1MTLStoreActionStore);
    }
    
    // the "depth_tex"'s depth buffer, cleared by its first pass of the frame
    void * depth = NULL;
    b8 clear_depth = 0;
    if (depth_tex != T1_TEX_NONE) {
        u32 depth_w = T1_tex_get_width((T1Tex)depth_tex);
        u32 depth_h = T1_tex_get_height((T1Tex)depth_tex);
        depth = T1_gpu_tex_depth(depth_tex, depth_w, depth_h, &clear_depth);
        
        // the targets must be its size
        for (u32 k = 0; k < T1_PASS_COLOR_TEXS_CAP; k++) {
            T1_assert(
                targets[k] == NULL ||
                (T1_objc_msg(targets[k], ags->sel_width) == depth_w &&
                 T1_objc_msg(targets[k], ags->sel_height) == depth_h));
        }
    }
    
    if (depth != NULL) {
        target_bits |= T1_GPU_TARGET_DEPTH;
        
        void * depth_attachm = (void *)T1_objc_msg(
            desc, ags->sel_depth_attachment);
        if (clear_depth) {
            T1_objc_msg_1arg(
                depth_attachm,
                ags->sel_set_load_action,
                T1MTLLoadActionClear);
            T1_objc_msg_1f64(depth_attachm, ags->sel_set_clear_depth, 1.0);
        } else {
            T1_objc_msg_1arg(
                depth_attachm,
                ags->sel_set_load_action,
                T1MTLLoadActionLoad);
        }
        T1_objc_msg_1arg(
            depth_attachm,
            ags->sel_set_store_action,
            T1MTLStoreActionStore);
        T1_objc_msg_1arg(
            depth_attachm,
            ags->sel_set_texture,
            (uintptr_t)depth);
    }
    
    // nothing to draw into
    if (target_bits != 0) {
        void * enc = (void *)T1_objc_msg_1arg(
            combuf,
            ags->sel_render_cmd_enc_with_desc,
            (uintptr_t)desc);
        
        T1_objc_msg_1arg(
            enc,
            ags->sel_set_front_facing_winding,
            T1MTLWindingCounterClockwise);
        T1_gpu_bind_texture_arrays(
            enc, ags->sel_set_fragment_texture_at_index);
        
        for (u32 i = first; i < end; i++) {
            const T1Pass * pass = T1_passes + i;
            if (!T1_gpu_pass_draws(pass)) { continue; }
            if (pass->u32s.vertex_count < 1) { continue; }
            const s32 pipeline_i = T1_pipeline_id_to_i(pass->pipeline);
            
            if (depth != NULL) {
                T1_objc_msg_1arg(enc,
                    ags->sel_set_depth_stencil_state,
                    (uintptr_t)(
                        T1_pipelines[pipeline_i].blend == T1_BLEND_ADDITIVE ||
                        T1_pipelines[pipeline_i].blend ==
                            T1_BLEND_STRAIGHT_ALPHA_NO_DEPTH ?
                        ags->additive_depth_stencil_state :
                        ags->opaque_depth_stencil_state));
            }
            T1_objc_msg_1arg(
                enc,
                ags->sel_set_render_pls,
                (uintptr_t)T1_gpu_pipeline_state(
                    pass->pipeline, target_bits));
            T1_objc_msg_1arg(
                enc,
                ags->sel_set_cull_mode,
                T1_pipelines[pipeline_i].cull == T1_CULL_BACK ?
                    T1MTLCullModeBack :
                T1_pipelines[pipeline_i].cull == T1_CULL_FRONT ?
                    T1MTLCullModeFront :
                    T1MTLCullModeNone);
            T1_gpu_bind_pass_buffers(
                enc,
                ags->sel_set_vertex_buffer_offset_atindex,
                ags->sel_set_vertex_bytes_length_atindex,
                pass);
            T1_gpu_bind_pass_buffers(
                enc,
                ags->sel_set_fragment_buffer_offset_atindex,
                ags->sel_set_fragment_bytes_length_atindex,
                pass);
            T1_objc_msg_3arg(
                enc,
                ags->sel_draw_primitives_vertex_start_vertex_count,
                /* drawPrimitives: */ T1MTLPrimitiveTypeTriangle,
                /* vertexStart: */ (uintptr_t)pass->u32s.vertex_start,
                /* vertexCount: */ (uintptr_t)pass->u32s.vertex_count);
        }
        
        T1_objc_msg(enc, ags->sel_end_encoding);
    }
    
    for (u32 k = 0; k < T1_PASS_COLOR_TEXS_CAP; k++) {
        if (owned[k]) { T1_gpu_release(&targets[k]); }
    }
}

static void T1_gpu_encode_compute_pass(
    const T1Pass * pass,
    void * combuf)
{
    // a grid of threads, a texture to write, or both; or groups from a buffer
    b8 has_threads = pass->u32s.threads[0] > 0;
    const u32 groups_buf = pass->u32s.threads_buf;
    const b8 indirect = groups_buf != T1_BUF_NONE;
    T1_assert(
        indirect || has_threads || pass->u32s.write_tex != T1_TEX_NONE);
    T1_assert(!indirect || (
        groups_buf < T1_BUFS_CAP && ags->bufs[groups_buf] != NULL));
    if (indirect && (groups_buf >= T1_BUFS_CAP || !ags->bufs[groups_buf])) {
        return;
    }
    
    b8 owned = 0;
    void * out = NULL;
    if (pass->u32s.write_tex != T1_TEX_NONE) {
        out = T1_gpu_pass_target(pass->u32s.write_tex, &owned);
        if (out == NULL) { return; }
    } else if (!has_threads && !indirect) {
        return;
    }

    void * enc = (void *)T1_objc_msg(combuf, ags->sel_compute_cmd_enc);

    T1_objc_msg_1arg(
        enc,
        ags->sel_set_compute_pls,
        (uintptr_t)T1_gpu_pipeline_state(pass->pipeline, 0));

    T1_gpu_bind_texture_arrays(enc, ags->sel_set_texture_at_index);
    if (out != NULL) {
        T1_objc_msg_2arg(
            enc,
            ags->sel_set_texture_at_index,
            (uintptr_t)out,
            T1_WRITE_TEX_I);
    }
    T1_gpu_bind_pass_buffers(
        enc,
        ags->sel_set_buffer_offset_atindex,
        ags->sel_set_bytes_length_atindex,
        pass);

    if (indirect) {
        // (the group's size as for a grid, by the kernel's position)
        const u32 dims = pass->u32s.threads_dims;
        ((dispatchGroupsIndirectFuncType)T1_objc_unsafe_get_raw_msg_send())(
            enc,
            ags->sel_dispatch_groups_indirect,
            ags->bufs[groups_buf],
            pass->u32s.threads_buf_offset,
            dims <= 1 ? T1_mtlsize_make(256, 1, 1) :
            dims == 2 ? T1_mtlsize_make(16, 16, 1) :
                T1_mtlsize_make(8, 8, 4));
        T1_objc_msg(enc, ags->sel_end_encoding);
        if (owned) { T1_gpu_release(&out); }
        return;
    }

    // "threads", else one thread per pixel of the texture written to
    T1MTLSize grid;
    if (has_threads) {
        grid = T1_mtlsize_make(
            pass->u32s.threads[0],
            pass->u32s.threads[1] > 0 ? pass->u32s.threads[1] : 1,
            pass->u32s.threads[2] > 0 ? pass->u32s.threads[2] : 1);
    } else {
        grid = T1_mtlsize_make(
            T1_objc_msg(out, ags->sel_width),
            T1_objc_msg(out, ags->sel_height),
            1);
    }
    // 256 threads per group, along the dimensions the grid uses
    T1MTLSize threadgroup =
        grid.height == 1 && grid.depth == 1 ?
            T1_mtlsize_make(256, 1, 1) :
        grid.depth == 1 ?
            T1_mtlsize_make(16, 16, 1) :
            T1_mtlsize_make(8, 8, 4);
    ((dispatchThreadsFuncType)T1_objc_unsafe_get_raw_msg_send())(
        enc,
        ags->sel_dispatch_threads_threadsperthreadgroup,
        grid,
        threadgroup);

    T1_objc_msg(enc, ags->sel_end_encoding);

    if (owned) { T1_gpu_release(&out); }
}

/*
Waits for the frame that last used this slot, T1_FRAMES_CAP frames ago:
this limits the number of frames in flight.
*/
static void T1_gpu_wait_for_frame_slot(void) {
    void ** combuf = &ags->frame_combufs[ags->frame_i];
    if (*combuf == NULL) { return; }
    
    T1_objc_msg(*combuf, ags->sel_wait_until_completed);
    // seconds, on the GPU's clock
    const f64 start = T1_objc_msg_get_f64(*combuf, ags->sel_gpu_start_time);
    const f64 end = T1_objc_msg_get_f64(*combuf, ags->sel_gpu_end_time);
    if (end > start) {
        ags->frame_gpu_us = (u64)((end - start) * 1000000.0);
    }
    T1_gpu_release(combuf);
}

/*
Encodes and commits the client's passes. Doesn't touch the screen.
Returns false if nothing was rendered.
*/
static b8 T1_gpu_render_frame(void) {
    void * combuf = (void *)T1_objc_msg(
        ags->command_queue,
        ags->sel_command_buffer);
    
    if (combuf == NULL) {
        #if T1_ASSERTS_ACTIVE == T1_ACTIVE
        T1_crash("error - can't get metal command buffer\n");
        #elif T1_ASSERTS_ACTIVE == T1_INACTIVE
        #else
        #error
        #endif
        
        return 0;
    }
    
    for (u32 i = 0; i < T1_GPU_TEX_DEPTHS_CAP; i++) {
        ags->tex_depths[i].cleared = 0;
    }
    
    T1_gpu_encode_buf_writes(combuf);
    
    /*
    The client's passes, in the order they were made, in as few encoders
    as give the same pictures (SHARED ENCODERS). Without shaders (e.g. an
    app that only uploads its own pixels), only clear passes run, each on
    its own
    */
    s16 fold_into[T1_PASSES_CAP];
    if (ags->shaders_ready) {
        T1_gpu_plan_clears(fold_into);
    } else {
        for (u32 i = 0; i < T1_passes_size; i++) { fold_into[i] = -1; }
    }
    u32 pass_i = 0;
    while (pass_i < T1_passes_size) {
        const T1Pass * pass = T1_passes + pass_i;
        if (
            pass->u32s.off || // switched off this frame
            (!ags->shaders_ready && pass->kind != T1_PASS_CLEAR))
        {
            pass_i++;
            continue;
        }
        switch (pass->kind) {
            case T1_PASS_CLEAR:
                if (fold_into[pass_i] < 0) {
                    T1_gpu_encode_clear_pass(pass, combuf);
                }
                pass_i++;
                break;
            case T1_PASS_DRAW: {
                if (T1_pipeline_id_to_i(pass->pipeline) < 0) {
                    T1_assert(0);
                    pass_i++;
                    break;
                }
                u32 colors[T1_PASS_COLOR_TEXS_CAP];
                u32 depth_tex;
                const u32 end = T1_gpu_plan_encoder(
                    pass_i, fold_into, colors, &depth_tex);
                T1_gpu_encode_draw_passes(
                    pass_i, end, colors, depth_tex, fold_into, combuf);
                pass_i = end;
            } break;
            case T1_PASS_COMPUTE:
                T1_gpu_encode_compute_pass(pass, combuf);
                pass_i++;
                break;
            default:
                T1_assert(0);
                pass_i++;
        }
    }
    
    T1_gpu_encode_buf_reads(combuf);
    
    ags->frames_encoded += 1;
    T1_assert(ags->frame_combufs[ags->frame_i] == NULL);
    ags->frame_combufs[ags->frame_i] =
        (void *)T1_objc_msg(combuf, ags->sel_retain);
    
    ags->frame_i += 1;
    ags->frame_i %= T1_FRAMES_CAP;
    T1_assert(ags->frame_i < T1_FRAMES_CAP);
    
    T1_objc_msg(combuf, ags->sel_commit);
    
    return 1;
}

/*
T1's own pipeline that draws a T1Tex into a drawable: Metal can't copy our
RGBA textures into the layer's BGRA drawables. Plain MSL of its own,
unrelated to the client's shaders, so it works without them. Built on first
use, NULL if that failed.
*/
static void * T1_gpu_present_pls(void) {
    if (ags->present_pls != NULL || ags->present_pls_failed) {
        return ags->present_pls;
    }
    ags->present_pls_failed = 1;
    
    static const char * source =
        "struct T1PresentVertex { float4 pos [[position]]; };\n"
        // one triangle that covers the whole drawable
        "vertex T1PresentVertex T1_present_vertex(uint vid [[vertex_id]]) {\n"
        "    float2 xy = float2((vid << 1) & 2, vid & 2);\n"
        "    T1PresentVertex out;\n"
        "    out.pos = float4(xy * 2.0f - 1.0f, 0.0f, 1.0f);\n"
        "    return out;\n"
        "}\n"
        // the drawable is the texture's size, so pixels map 1:1
        "fragment float4 T1_present_fragment(\n"
        "    T1PresentVertex in [[stage_in]],\n"
        "    texture2d<float> tex [[texture(0)]])\n"
        "{\n"
        "    return tex.read(uint2(in.pos.xy));\n"
        "}\n";
    
    u32 full_source_cap = (u32)(
        T1_std_strlen(T1_gpu_metal_prelude) + T1_std_strlen(source) + 1);
    char * full_source = T1_mem_malloc_managed(full_source_cap);
    full_source[0] = '\0';
    T1_std_strcat_cap(full_source, full_source_cap, T1_gpu_metal_prelude);
    T1_std_strcat_cap(full_source, full_source_cap, source);
    // stringWithUTF8String: copies, so we can free right away
    void * nsstr_source = T1_objc_nsstring_construct(full_source);
    T1_mem_free_managed(full_source);
    
    void * error = NULL;
    void * lib = (void *)T1_objc_msg_3arg(
        ags->device,
        ags->sel_new_lib_with_source_options_error,
        (uintptr_t)nsstr_source,
        /* options: */ (uintptr_t)NULL,
        /* error: */ (uintptr_t)&error);
    T1_assert(lib != NULL);
    if (lib == NULL) { return NULL; }
    
    u8 ok = 1;
    void * vertex_fn = T1_gpu_new_shader_func(
        lib, "T1_present_vertex", &ok, NULL, 0);
    void * fragment_fn = T1_gpu_new_shader_func(
        lib, "T1_present_fragment", &ok, NULL, 0);
    if (ok) {
        void * desc = T1_gpu_new_render_pipeline_descriptor(
            vertex_fn,
            fragment_fn,
            T1_GPU_TARGET_COLOR_0 | T1_GPU_TARGET_WINDOW,
            T1_BLEND_NONE);
        ags->present_pls = T1_gpu_new_render_pls(
            desc, "T1_present", &ok, NULL, 0);
        T1_objc_msg(desc, ags->sel_release);
    }
    T1_gpu_release(&vertex_fn);
    T1_gpu_release(&fragment_fn);
    T1_gpu_release(&lib);
    
    T1_assert(ags->present_pls != NULL);
    ags->present_pls_failed = ags->present_pls == NULL;
    return ags->present_pls;
}

/*
Draws tex into the layer's next drawable and presents it. The drawables are
tex's size, the layer scales them into the window. Grabs the drawable only
now, so we hold it as briefly as possible. The draw is queued after the
frame's command buffer, so it sees the finished frame. nextDrawable blocks
while all of the layer's drawables are in use, which is what paces the main
loop to the display's refresh rate.
Returns false if nothing was presented.
*/
b8 T1_gpu_present_tex(void * metal_layer, const u32 tex) {
    if (metal_layer == NULL || !ags || !ags->metal_active) {
        return 0;
    }
    
    void * pls = T1_gpu_present_pls();
    if (pls == NULL) { return 0; }
    
    u32 w = T1_tex_get_width((T1Tex)tex);
    u32 h = T1_tex_get_height((T1Tex)tex);
    if (ags->layer_drawable_w != w || ags->layer_drawable_h != h) {
        T1CGSize size;
        size.width  = w;
        size.height = h;
        typedef void (* set_drawable_size_type)(void *, void *, T1CGSize);
        ((set_drawable_size_type)T1_objc_unsafe_get_raw_msg_send())(
            metal_layer,
            ags->sel_set_drawable_size,
            size);
        ags->layer_drawable_w = w;
        ags->layer_drawable_h = h;
    }
    
    // Can be nil, e.g. after a 1 second timeout while the window is hidden
    void * drawable = (void *)T1_objc_msg(
        metal_layer,
        ags->sel_next_drawable);
    if (drawable == NULL) {
        return 0;
    }
    
    void * drawable_tex = (void *)T1_objc_msg(drawable, ags->sel_texture);
    if (drawable_tex == NULL) {
        return 0;
    }
    
    void * combuf = (void *)T1_objc_msg(
        ags->command_queue,
        ags->sel_command_buffer);
    if (combuf == NULL) {
        return 0;
    }
    
    b8 owned = 0;
    void * src = T1_gpu_pass_target(tex, &owned);
    if (src == NULL) {
        return 0;
    }
    
    void * desc = T1_gpu_new_render_pass_descriptor();
    void * color_attachments = (void *)T1_objc_msg(
        desc, ags->sel_color_attachments);
    void * color_attachment_0 = (void *)T1_objc_msg_1arg(
        color_attachments, ags->sel_object_at_indexed_subscript, 0);
    T1_objc_msg_1arg(
        color_attachment_0,
        ags->sel_set_texture,
        (uintptr_t)drawable_tex);
    // every pixel gets drawn
    T1_objc_msg_1arg(
        color_attachment_0,
        ags->sel_set_load_action,
        T1MTLLoadActionDontCare);
    T1_objc_msg_1arg(
        color_attachment_0,
        ags->sel_set_store_action,
        T1MTLStoreActionStore);
    
    void * enc = (void *)T1_objc_msg_1arg(
        combuf,
        ags->sel_render_cmd_enc_with_desc,
        (uintptr_t)desc);
    T1_objc_msg_1arg(enc, ags->sel_set_render_pls, (uintptr_t)pls);
    T1_objc_msg_2arg(
        enc,
        ags->sel_set_fragment_texture_at_index,
        (uintptr_t)src,
        0);
    T1_objc_msg_3arg(
        enc,
        ags->sel_draw_primitives_vertex_start_vertex_count,
        /* drawPrimitives: */ T1MTLPrimitiveTypeTriangle,
        /* vertexStart: */ 0,
        /* vertexCount: */ 3);
    T1_objc_msg(enc, ags->sel_end_encoding);
    
    T1_objc_msg_1arg(
        combuf, ags->sel_present_drawable,
        /* presentDrawable: */
            (uintptr_t)drawable);
    
    T1_objc_msg(combuf, ags->sel_commit);
    
    if (owned) { T1_gpu_release(&src); }
    
    return 1;
}

u8 T1_os_gpu_begin_frame(void) {
    if (!ags || !ags->metal_active) {
        return 0;
    }
    
    void * pool = T1_objc_autorelease_pool_push();
    T1_gpu_wait_for_frame_slot();
    T1_objc_autorelease_pool_pop(pool);
    
    return 1;
}

u8 T1_os_gpu_render_frame(void) {
    if (!ags || !ags->metal_active) {
        return 0;
    }
    
    ags->frame_consts = T1_global->frame_consts;
    
    void * pool = T1_objc_autorelease_pool_push();
    
    b8 rendered = T1_gpu_render_frame();
    
    T1_objc_autorelease_pool_pop(pool);
    
    return rendered;
}

void T1_os_gpu_init(char ** const fatal_error) {
    if (*fatal_error != 0) { return; }
    
    void * pool = T1_objc_autorelease_pool_push();
    
    typedef void *(* mtl_fn)(void);
    mtl_fn fn = (mtl_fn)T1_objc_get_func(
        "MTLCreateSystemDefaultDevice");
    if (!fn) {
        *fatal_error = "Failed to fetch basic Metal function";
        T1_objc_autorelease_pool_pop(pool);
        return;
    }
    
    void * device = fn();
    if (!device) {
        *fatal_error = "Failed to create Metal device";
        T1_objc_autorelease_pool_pop(pool);
        return;
    }
    
    T1_apple_gpu_init(
        /* id<MTLDevice> with_metal_device: */
            device,
        /* f32 backing_scale_factor: */
            T1_os_get_screen_backing_scale_factor(),
        /* fatal_error: */
            fatal_error);
    
    T1_objc_autorelease_pool_pop(pool);
}

u8 T1_os_gpu_active(void) {
    return ags != NULL && ags->metal_active;
}

u64 T1_os_gpu_frame_us(void) {
    return ags != NULL ? ags->frame_gpu_us : 0;
}

#define T1_GPU_NAME_CAP 128
const char * T1_os_gpu_name(void) {
    static char name[T1_GPU_NAME_CAP];
    if (name[0] != '\0' || ags == NULL || ags->device == NULL) { return name; }
    // the MTLDevice's name, an NSString (ASCII: NULL if it isn't)
    void * nsstring = (void *)T1_objc_msg(
        ags->device, T1_objc_reg_sel("name"));
    const char * ascii =
        nsstring != NULL ? T1_objc_nsstring_to_cstring(nsstring) : NULL;
    if (ascii != NULL) { T1_std_strcpy_cap(name, T1_GPU_NAME_CAP, ascii); }
    return name;
}

// TODO: an eGPU unplugged (MTLDeviceWasRemovedNotification)
u8 T1_os_gpu_lost(void) {
    return 0;
}

void * T1_gpu_get_device(void) {
    return ags != NULL ? ags->device : NULL;
}
