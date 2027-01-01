#ifndef PILOT_GRAPHICS_BACKEND_H
#define PILOT_GRAPHICS_BACKEND_H
#include "visual_mods.h"
/* Trusted resolved mod plan, before device creation. Host size is diagnostic;
 * ordinary width/height/readback remain guest-sized. */
int pilot_gfx_visual_mods(const struct PilotVisualMods *options);
int pilot_gfx_render_size(uint32_t size[2]);
struct PilotInterpolationStats {
    uint64_t sources,presents,previous,current;
    unsigned width,height,history;float alpha;
};
void pilot_gfx_frame_scope(uint32_t scope); /* 0: original presentation; new key: clear history */
unsigned pilot_gfx_interpolation_rate(void);
int pilot_gfx_interpolation_ready(void);
int32_t pilot_gfx_interpolate(uint64_t now); /* 100ns QPC units; 0: sample clock */
void pilot_gfx_interpolation_stats(struct PilotInterpolationStats *out);
#include <stdint.h>
int pilot_gfx_radial_blur(float strength);
#include "graphics_presentation.h"
#include "graphics_initializer.h"
#include "graphics_lighting.h"
int32_t pilot_gfx_lighting_publish(const struct PilotLightingSnapshot *snapshot);
int pilot_gfx_lighting_ready(void);
void pilot_gfx_lighting_invalidate(void);
int pilot_gfx_initializer_set(uint32_t state,uint32_t value);
int pilot_gfx_initializer_admits(uint32_t state,uint32_t value);
int pilot_gfx_command_method(uint32_t method,uint32_t value,int apply);
int pilot_gfx_vertex_cache_break(int apply);
int pilot_gfx_command_submit(void);
int pilot_gfx_initializer_snapshot(struct PilotInitializerState *out);
int pilot_gfx_initializer_consumer(unsigned program,uint32_t primitive,uint32_t fvf);
int pilot_gfx_multisample(unsigned enable,uint32_t mask);
int pilot_gfx_edge_antialias(unsigned enabled);
uint32_t pilot_gfx_feedback_mask(void);
int32_t pilot_gfx_create(const uint32_t parameters[17]);
int32_t pilot_gfx_title(const char *utf8); /* Startup-only host window caption. */
int32_t pilot_gfx_parameters(const uint32_t parameters[17]);
int32_t pilot_gfx_reset(const uint32_t parameters[17]);
void pilot_gfx_close(void);
int32_t pilot_gfx_clear(uint32_t flags,uint32_t color,float depth,uint32_t stencil);
int32_t pilot_gfx_viewport(const void *viewport);
int32_t pilot_gfx_get_viewport(uint32_t viewport[6]);
int32_t pilot_gfx_transform(unsigned state,const float matrix[16]);
void pilot_gfx_matrix_multiply(float out[16],const float a[16],const float b[16]);
int32_t pilot_gfx_present(void);
/* Xbox byte ramps: red[256], green[256], blue[256]. Presentation only;
 * guest render targets and readbacks retain their original stored values. */
int32_t pilot_gfx_gamma(const uint8_t ramp[768]);
/* Host presentation only: guest render targets, viewports and resource sizes
 * stay unchanged. Zero numerator/denominator restores the donor's shape. */
int pilot_gfx_presentation(uint32_t numerator,uint32_t denominator,uint32_t height);
int pilot_gfx_client_size(uint32_t size[2]);
int pilot_gfx_frame_shape(uint32_t numerator,uint32_t denominator);
int32_t pilot_gfx_fvf_placement(uint32_t fvf,float screen_x,float screen_y,float x_scale,float x_anchor);
int32_t pilot_gfx_fvf_fog(uint32_t fvf,const float projection[16],int immediate);
/* Canonical Xbox point states 116..123; screen inputs bypass eye attenuation. */
int32_t pilot_gfx_points(const uint32_t states[8],unsigned screen);
int32_t pilot_gfx_persist_display(const unsigned char *bgra,uint32_t width,uint32_t height,uint32_t pitch);
int32_t pilot_gfx_draw_up(uint32_t primitive,uint32_t count,const void *data,uint32_t stride,uint32_t fvf);
/* FVF placement/constants are prepared first by the common draw owner. */
int32_t pilot_gfx_immediate_fvf(uint32_t fvf);
int32_t pilot_gfx_readback(unsigned char *rgba,uint32_t capacity);
/* Native operations own ordering independently of guest API call boundaries.
 * A changed native input, resource write or observation must flush before its
 * effect. Pure queries and unchanged bindings do not end that ownership. */
struct PilotDrawBatchStats {
    uint64_t queued_draws,native_draws,vertex_updates,vertex_bytes,prepared_reuses;
    unsigned largest_batch;
};
void pilot_gfx_batch_allow(int eligible);
void pilot_gfx_batch_flush(void);
/* Only the audited backend can replace the old per-API flush policy. Resolved
 * once before native work; the other backend retains its existing behavior. */
int pilot_gfx_native_operation_owner(void);
/* Prepared inputs survive a capacity-only submission. Changed resource/state
 * and observation boundaries still invalidate them through batch_flush. */
int pilot_gfx_batch_prepared(void);
void pilot_gfx_batch_stats(struct PilotDrawBatchStats *stats);
void pilot_gfx_set_state(uint32_t state,uint32_t value);
int pilot_gfx_logic_op(uint32_t value);
void pilot_gfx_set_texture_state(uint32_t stage,uint32_t state,uint32_t value);
/* Revisions for deferred render fields, then texture stages 0..3. Changes
 * include native-only mutations and device reset/close; raw guest writes are
 * sampled separately. Returns zero to request uncached synchronization.
 * Serialized by the graphics owner; no donor object is exposed to the guest. */
int pilot_gfx_deferred_revisions(uint64_t revisions[5]);
/* False after native GPU writes or missing mip uploads: CPU bytes alone do
 * not establish that a previously prepared native image is still usable. */
uint64_t pilot_gfx_texture_cpu_snapshot_revision(uint32_t handle);
uint64_t pilot_gfx_texture_cpu_snapshot_identity(uint32_t handle,uint64_t *identity);
int pilot_gfx_resource_mirror_owner(void);
int pilot_gfx_xbox_render_state(uint32_t state,uint32_t value);
struct PilotPreparedScalarState {uint32_t host,value;};
int pilot_gfx_scalar_prepare(uint32_t state,uint32_t value,struct PilotPreparedScalarState *prepared);
void pilot_gfx_scalar_commit(const struct PilotPreparedScalarState *prepared);
int pilot_gfx_scalar_current(uint32_t state,uint32_t *value);

int pilot_gfx_xbox_texture_state(uint32_t stage,uint32_t state,uint32_t value);
uint32_t pilot_gfx_width(void);
uint32_t pilot_gfx_height(void);
int32_t pilot_gfx_surface_ref(unsigned surface,int acquire);
enum PilotResourceKind {PILOT_GFX_DEVICE,PILOT_GFX_SURFACE,PILOT_GFX_TEXTURE,PILOT_GFX_VERTEX};
int pilot_gfx_resource_busy(unsigned kind,uint32_t handle);
/* Read-only selected use serial; does not poll, submit or wait for GPU work. */
uint64_t pilot_gfx_resource_serial(unsigned kind,uint32_t handle);
struct PilotGpuProgress {uint64_t submitted,completed;unsigned pending_queries,created_queries;};
void pilot_gfx_completion_stats(struct PilotGpuProgress *progress);
uint64_t pilot_gfx_checkpoint(void);
int pilot_gfx_checkpoint_busy(uint64_t serial);
/* Owned native event handle, or NULL for completed work/polling-only backend.
 * Caller closes its duplicate after leaving any wait. Never a guest handle. */
void *pilot_gfx_checkpoint_event(uint64_t serial);
int pilot_gfx_completion_events(void);
int32_t pilot_gfx_surface_readback(unsigned surface,unsigned char *rgba,uint32_t capacity);
/* Diagnostic raw bytes of the actual bound color/depth target, with DXGI
 * format metadata. NULL/zero queries shape only; S_FALSE means no target. */
int32_t pilot_gfx_reference_target_readback(unsigned depth,void *data,uint32_t capacity,uint32_t metadata[3]);
/* Capture-only native context observation. available bits: viewport=1,
 * scissor rectangle=2, rasterizer state=4, stage-0 sampled image extent=8.
 * Missing state remains explicitly unavailable; this never binds resources. */
struct PilotRasterObservation {
    uint32_t available,scissor_enabled,source_width,source_height;
    float viewport[6];int32_t scissor[4];
};
int32_t pilot_gfx_reference_raster(struct PilotRasterObservation *out);
int32_t pilot_gfx_texture_create(uint32_t width,uint32_t height,uint32_t levels,uint32_t format,uint32_t *handle);
int32_t pilot_gfx_texture_alias(unsigned kind,uint32_t source,uint32_t format,uint32_t *handle);
/* Output-only standalone depth uses the scene pixel grid regardless of shape. */
int32_t pilot_gfx_depth_surface_create(uint32_t width,uint32_t height,uint32_t *handle);
int32_t pilot_gfx_texture_create_usage(uint32_t width,uint32_t height,uint32_t levels,uint32_t format,uint32_t usage,uint32_t *handle);
int32_t pilot_gfx_texture_clear(uint32_t handle,uint32_t color);
int32_t pilot_gfx_texture_clear_depth(uint32_t handle,uint32_t flags,float depth,uint32_t stencil);
/* Color 0 = default back buffer; depth UINT32_MAX = default depth, 0 = none. */
int32_t pilot_gfx_targets(uint32_t color,uint32_t depth);
void pilot_gfx_texture_download(uint32_t handle,void *data,uint32_t bytes);
void pilot_gfx_texture_destroy(uint32_t handle);
void pilot_gfx_texture_upload(uint32_t handle,uint32_t level,const void *data,uint32_t bytes);
void pilot_gfx_texture_prepare_sample(uint32_t handle,uint32_t level,const void *data,uint32_t bytes,int cpu_exposed);
void pilot_gfx_texture_bind(unsigned stage,uint32_t handle);
/* Allocation format and the live guest sampling format may differ. */
void pilot_gfx_texture_sampling_format(unsigned stage,uint32_t format);
struct PilotDepthTextureStats {uint32_t allocations,conversions,shader_compilations;};
void pilot_gfx_depth_texture_stats(struct PilotDepthTextureStats *stats);
int32_t pilot_gfx_texture_readback(uint32_t handle,uint32_t level,void *data,uint32_t capacity);
/* Diagnostic luma grid from the actual uploaded packed-YUV CPU mirror. */
int32_t pilot_gfx_movie_luma(uint32_t handle,unsigned step,unsigned char *samples,unsigned bytes);
int32_t pilot_gfx_vertex_create(uint32_t bytes,uint32_t *handle);
void pilot_gfx_vertex_destroy(uint32_t handle);
void pilot_gfx_vertex_upload(uint32_t handle,const void *data,uint32_t bytes);
/* data addresses the whole guest resource; synchronize only this draw's span. */
void pilot_gfx_vertex_upload_range(uint32_t handle,const void *data,uint32_t offset,uint32_t bytes);
void pilot_gfx_vertex_bind(unsigned stream,uint32_t handle,uint32_t stride);
int32_t pilot_gfx_vertex_readback(uint32_t handle,void *data,uint32_t capacity);
struct PilotVertexElement { uint32_t type,stream,offset; };
int pilot_gfx_vertex_current_get(unsigned reg,float value[4]);
int pilot_gfx_vertex_current_set(unsigned reg,const float value[4]);
int pilot_gfx_vertex_current_method(uint32_t method,uint32_t word,int apply);
unsigned pilot_gfx_shader_current_inputs(uint32_t handle);
uint32_t pilot_gfx_vertex_type_size(uint32_t type);
/* Private ownership handles, never desktop FVF/donor shader selectors. */
int32_t pilot_gfx_shader_create(const uint32_t *code,unsigned count,const struct PilotVertexElement elements[16],uint32_t *handle);
/* Declaration-only 3D inputs use the shared fixed-function transform/lighting
 * shader. Typed stream decoding remains on the GPU, including packed normals. */
int32_t pilot_gfx_shader_create_fixed(const struct PilotVertexElement elements[16],uint32_t *handle);
int32_t pilot_gfx_shader_prepare_fixed(uint32_t handle);
/* One next fixed preparation consumes the original sample-space viewport,
 * including its screen bias. offset.zw is the unbiased viewport center. */
/* {steps per window pixel, step, position bias, 0} for post-transform X/Y. */
void pilot_gfx_raster_grid(float grid[4]);
int32_t pilot_gfx_fixed_window(const float scale[4],const float offset[4]);
/* Source-decoded XYZ FVF reuses the typed fixed-function core and cache. */
int32_t pilot_gfx_fvf_prepare_fixed(uint32_t fvf);
void pilot_gfx_shader_destroy(uint32_t handle);
void pilot_gfx_shaders_close(void);
int32_t pilot_gfx_shader_bind(uint32_t handle);
void pilot_gfx_shader_constants(unsigned first,unsigned count,const void *data);
/* Constant writes coalesce until draw submission. */
int32_t pilot_gfx_shader_flush(void);
unsigned pilot_gfx_shader_uploads(void);
void pilot_gfx_shader_capture_constants(void *data);
/* Internal semantic admission; no GPU/CPU framebuffer access or draw override. */
void pilot_gfx_shader_fixed_binding(void);
/* Preserve the accepted Xbox noise state for bounded semantic admission. */
void pilot_gfx_noise_state(unsigned enabled);
int pilot_gfx_shader_blend_rectangle(const void *vertices,uint32_t bytes,unsigned stride,unsigned primitive,unsigned count);
/* Read-only partial admission hook; the donor separately proves PS semantics. */
int pilot_gfx_blend_candidate_geometry(unsigned primitive,unsigned first,unsigned count);
struct PilotBlendStats {uint32_t draws,copies,allocations,shader_compilations,original_compilations;};
void pilot_gfx_blend_stats(struct PilotBlendStats *stats);
int32_t pilot_gfx_shader_raster(const float scale[4],const float offset[4]);
int32_t pilot_gfx_draw_vertices(unsigned primitive,unsigned first,unsigned count);
/* Consume the exact little-endian U16 input under graphics_lock. The result
 * is borrowed until submission, with no intervening guest callback or draw. */
const void *pilot_gfx_index_source(const void *data,unsigned count,unsigned *low,unsigned *high);
int32_t pilot_gfx_draw_indexed(unsigned primitive,unsigned count,const void *indices,int32_t base);
int32_t pilot_gfx_draw_memory(unsigned primitive,unsigned count,const void *vertices,unsigned stride);
uint32_t pilot_gfx_fvf_extent(uint32_t fvf);
uint32_t pilot_gfx_fvf_layout(uint32_t fvf,struct PilotVertexElement elements[16]);
uint32_t pilot_gfx_fvf_float_beta_layout(uint32_t fvf,struct PilotVertexElement elements[16]);
int32_t pilot_gfx_fvf_prepare_unblended(uint32_t fvf);
int32_t pilot_gfx_fvf_prepare(uint32_t fvf,float screen_x,float screen_y);
unsigned pilot_gfx_shader_streams(uint32_t extents[16]);
/* Exact extents only when the prepared programmable VS remains active. */
unsigned pilot_gfx_shader_prepared_streams(uint32_t extents[16]);
void pilot_gfx_pixel_fixed(void);
int32_t pilot_gfx_pixel_program(const uint32_t states[57],uint32_t texture_modes);
/* Diagnostic raw vertex outputs, before rasterization/viewport conversion. */
struct PilotVertexProbeStream { const void *data; unsigned stride; };
int32_t pilot_gfx_shader_probe(uint32_t handle,const struct PilotVertexProbeStream streams[16],unsigned count,
                              const float constants[192][4],float *outputs);
/* Exact compiled raster_main stream output; diagnostic only, same 13*float4 layout. */
int32_t pilot_gfx_shader_raster_probe(uint32_t handle,const struct PilotVertexProbeStream streams[16],unsigned count,
                                     const float constants[192][4],float *outputs);
/* NULL constants probes the actually bound shader/layout/constant buffer. */
int32_t pilot_gfx_visibility_begin(void);
int32_t pilot_gfx_visibility_end(uint32_t index);
int32_t pilot_gfx_visibility_result(uint32_t index,uint32_t *count,uint64_t *stamp);
/* Diagnostic fixture only; -1 when optional prepared rendering is inactive.
 * Caller supplies its known two-quad scene and an open visibility query. */
int pilot_gfx_native_packet_rollback_probe(void *enhanced,uint32_t capacity,uint32_t physical[2]);
/* Diagnostic fixture only: actual swapchain resize with owned cached/bound views. */
int pilot_gfx_native_present_resize_probe(uint32_t render_width,uint32_t render_height);
int pilot_gfx_native_decline_create_probe(uint32_t *handle);
#endif
