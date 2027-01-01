#include "native_paths.h"
/* Guest-independent adapter over selectable sp00nznet/Phobos D3D11 backends.
 * Native COM/window pointers stay here; the guest bridge sees only values.
 * Sources, pinned revisions and retained terms: ../../THIRD_PARTY_ATTRIBUTION.md.
 * The Phobos variant is a private GPL-dependent reference build. */
#include "graphics_donor.h"
#include <d3d11_3.h>
#include "d3d8_combiners.h"
#include "graphics_backend.h"
#include "cost_ring.h"
#include "cost_ring_backend.inc"
#include "graphics_cb_version_bridge.h"
#include "session_replay.h"
#include "resource_mirror.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef PILOT_D3D_PHOBOS
#include "graphics_prepared_state_owner.inc"
static int pilot_native_state_owner_enabled(void)
{
    static int enabled=-1;
    if(enabled<0){const char *value=getenv("XLLE_PILOT_NATIVE_STATE_OWNER");enabled=!value || !strcmp(value,"1");}
    return enabled;
}
#endif
int pilot_gfx_resource_mirror_owner(void)
{
    static int enabled=-1;
    if(enabled<0){
        const char *profile=getenv("XLLE_PILOT_RESOURCE_OWNER_PROFILE");
        enabled=1;
        pilot_resource_mirror_diagnostics=profile && !strcmp(profile,"1");
        fprintf(stderr,"[RESOURCE MIRROR] owner=%u profile=%u; byte fallback retained\n",enabled,pilot_resource_mirror_diagnostics);
    }
    return enabled;
}
static int pilot_visibility_active(void);
#include "native_debug.h"
#include "pilot_d3d_checks.h"
#include <limits.h>
#include <math.h>
#include "event_trace.h"
static IDirect3D8 *pilot_factory;
static IDirect3DDevice8 *pilot_device;
/* Only mutations of the fields republished at a deferred draw boundary can
 * invalidate that category. Inline guest writes are independently compared
 * by the runtime; these revisions cover native-only packet/API writes. */
static uint64_t pilot_deferred_revision[5]={1,1,1,1,1};
static void pilot_deferred_invalidate(void)
{for(unsigned i=0;i<5;++i)++pilot_deferred_revision[i];}
int pilot_gfx_deferred_revisions(uint64_t revisions[5])
{
#ifdef PILOT_D3D_PHOBOS
    memcpy(revisions,pilot_deferred_revision,sizeof(pilot_deferred_revision));
    return 1;
#else
    (void)revisions;
    return 0; /* Retain full synchronization without an audited donor cache. */
#endif
}
static HWND pilot_window;
#ifdef PILOT_DXVK_NATIVE
#include "linux/window_host_sdl.h"
#else
#include "window_host.h"
#endif
static struct PilotWindowHost pilot_window_host;
static WCHAR pilot_window_title[256]=L"Xbox native reference";
int32_t pilot_gfx_title(const char *utf8)
{
    if(pilot_window)return E_UNEXPECTED;
    if(!utf8 || !*utf8)return E_INVALIDARG;
    WCHAR title[256];
    if(!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,utf8,-1,title,256))return E_INVALIDARG;
    memcpy(pilot_window_title,title,(wcslen(title)+1)*sizeof(WCHAR));return S_OK;
}
static int pilot_visible;
static int pilot_window_persistent;
#include "graphics_startup_window.inc"
/* A random, exclusive per-launch event is supplied only to this owned child.
 * Without it, historical window/show behavior remains unchanged. */
static HANDLE pilot_boot_present_event;
static int pilot_boot_present_checked;
static int pilot_boot_handoff(void)
{
    if(!pilot_boot_present_checked) {
        pilot_boot_present_checked=1;
        const char *name=getenv("XLLE_PILOT_BOOT_PRESENT_EVENT");
        static const char prefix[]="Local\\xboxllr-boot-",suffix[]="-presented";
        size_t begin=sizeof(prefix)-1;
        if(name && strlen(name)==begin+32+sizeof(suffix)-1 && !strncmp(name,prefix,begin) &&
           !strcmp(name+begin+32,suffix)) {
            unsigned i;for(i=0;i<32;++i) {
                char c=name[begin+i];if(!((c>='0' && c<='9') || (c>='a' && c<='f')))break;
            }
            if(i==32)pilot_boot_present_event=OpenEventA(EVENT_MODIFY_STATE,FALSE,name);
        }
    }
    return pilot_boot_present_event!=NULL;
}
static PilotPresentation pilot_presentation={0,0,0x11,1,0};
int pilot_d3d_has_auto_depth(void){return pilot_presentation.depth!=0;}
/* Optional raster policy is owned by the resolved static mod registry. */
__declspec(noreturn) void pilot_d3d_backend_stop(const char *reason);
static const uint32_t *pilot_depth_allocation_size;
#ifdef PILOT_D3D_PHOBOS
static uint32_t pilot_native_presented_size[2];
#endif
#include "graphics_native_plane.h"
#include "graphics_visual_backend.inc"
#ifdef PILOT_D3D_PHOBOS
static unsigned pilot_native_frame_degraded;
static int pilot_native_enabled(void)
{
#if defined(PILOT_NATIVE_RENDER_PLANES) && PILOT_NATIVE_RENDER_PLANES
    /* HD is the sole colour render above 1x. Keep the native-authority dual
     * path selectable for exact guest observations and renderer comparisons. */
    static int enabled=-1;
    if(enabled<0){const char *value=getenv("XLLE_PILOT_NATIVE_RENDER_PLANES");enabled=value && strcmp(value,"0");}
    return enabled && pilot_visual_scaled();
#else
    return 0;
#endif
}
static int pilot_native_frame_valid(void){return !pilot_native_frame_degraded;}
static void pilot_native_degrade(void){pilot_native_frame_degraded=1;}
static int pilot_native_query_active(void){return pilot_visibility_active();}
#endif
static uint32_t pilot_window_aspect[2],pilot_window_height,pilot_frame_aspect[2];
static int pilot_aspect_valid(uint32_t n,uint32_t d)
{return n && d && n<=65536 && d<=65536 && (uint64_t)n*3>=(uint64_t)d*4 && (uint64_t)n*9<=(uint64_t)d*32;}
int pilot_gfx_presentation(uint32_t numerator,uint32_t denominator,uint32_t height)
{
    if(pilot_device)return 0;
    if(!numerator && !denominator){memset(pilot_window_aspect,0,sizeof(pilot_window_aspect));pilot_window_height=0;return 1;}
#ifdef PILOT_D3D_PHOBOS
    if(!pilot_aspect_valid(numerator,denominator) || height<240 || height>2160)return 0;
    pilot_window_aspect[0]=numerator;pilot_window_aspect[1]=denominator;pilot_window_height=height;return 1;
#else
    return 0;
#endif
}
int pilot_gfx_frame_shape(uint32_t numerator,uint32_t denominator)
{
    if(!numerator && !denominator){memset(pilot_frame_aspect,0,sizeof(pilot_frame_aspect));return 1;}
#ifdef PILOT_D3D_PHOBOS
    if(!pilot_aspect_valid(numerator,denominator))return 0;
    pilot_frame_aspect[0]=numerator;pilot_frame_aspect[1]=denominator;return 1;
#else
    return 0;
#endif
}
int pilot_gfx_client_size(uint32_t size[2])
{
    RECT client;uint32_t row[3]={0};
    if(!size)return 0;
    if(pilot_window && GetClientRect(pilot_window,&client) && client.right>0 && client.bottom>0) {
        row[0]=1;row[1]=(uint32_t)client.right;row[2]=(uint32_t)client.bottom;
    }
    pilot_session_value(PILOT_SESSION_WINDOW,0,row,sizeof(row));
    if(row[0]){size[0]=row[1];size[1]=row[2];}return row[0]!=0;
}
/* Called by the pinned donor's presentation resolve, after its default fit
 * policy. Rendering remains in the original guest-sized scene allocation. */
void pilot_d3d_present_shape(uint32_t *width,uint32_t *height)
{if(pilot_frame_aspect[0]){*width=pilot_frame_aspect[0];*height=pilot_frame_aspect[1];}}
/* recomp-presentation-core layout, through presentation_layout.cpp. */
void pilot_window_client_fit(unsigned area_w,unsigned area_h,unsigned *width,unsigned *height);
static RECT pilot_client_rectangle(uint32_t width,uint32_t height)
{
    RECT client={0,0,(LONG)width,(LONG)height};
    if(pilot_window_aspect[0]) {
        client.right=(LONG)((uint64_t)pilot_window_height*pilot_window_aspect[0]/pilot_window_aspect[1]);
        client.bottom=(LONG)pilot_window_height;
        /* Keep the initial window inside the current desktop work area. */
        RECT work;
#ifdef PILOT_DXVK_NATIVE
        SDL_Rect display={0};int have_work=SDL_GetDisplayUsableBounds(0,&display)==0;
        work=(RECT){display.x,display.y,display.x+display.w,display.y+display.h};
        if(have_work) {
#else
        if(SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0)) {
#endif
            LONG max_width=work.right-work.left-32,max_height=work.bottom-work.top-64;
            if(max_width>0 && max_height>0 && client.right>0 && client.bottom>0) {
                unsigned width=(unsigned)client.right,height=(unsigned)client.bottom;
                pilot_window_client_fit((unsigned)max_width,(unsigned)max_height,&width,&height);
                client.right=(LONG)width;client.bottom=(LONG)height;
            }
        }
    }
#ifndef PILOT_DXVK_NATIVE
    AdjustWindowRect(&client,WS_OVERLAPPEDWINDOW,FALSE);
#endif
    return client;
}
static uint32_t pilot_logic_copy,pilot_requested_blend;
static unsigned char *pilot_saved_display;
static uint32_t pilot_saved_width,pilot_saved_height;
/* Slot 0 is the drawable back buffer; slot 1 retains the last presented image.
 * Xbox GetBackBuffer(-1) must not alias the image currently being drawn. */
static ID3D11Texture2D *pilot_surfaces[4];
static unsigned pilot_surface_refs[4];
static ID3D11DepthStencilView *pilot_default_depth;
static uint32_t pilot_color_target,pilot_depth_target;
#ifdef PILOT_D3D_PHOBOS
#include "graphics_radial_blur.inc"
#endif
static struct PilotInitializerState pilot_initializer;
static uint32_t pilot_default_color_format;
static int pilot_initializer_target_format(void);
struct PilotImageUse;
struct PilotNativeTexture {
    IDirect3DTexture8 *object;
    ID3D11RenderTargetView *rtv;
    ID3D11DepthStencilView *dsv;
    ID3D11ShaderResourceView *base_srv;
    uint32_t uploaded,gpu_written,guest_format,replacement;
    ID3D11Texture2D *replacement_atlas;
    ID3D11ShaderResourceView *replacement_atlas_view,*replacement_atlas_base;
    ID3D11UnorderedAccessView *replacement_atlas_uav;
    unsigned replacement_atlas_scale;
    struct PilotImageUse *use;
    uint64_t content_serial;
    ID3D11Texture2D *argb_image;
    ID3D11ShaderResourceView *argb_srv,*stencil_srv;
    ID3D11UnorderedAccessView *argb_uav;
    uint64_t argb_serial;
    unsigned argb_initialized;
    unsigned blend_depth_shape,blend_color_shape,standalone_depth;
};
static struct PilotNativeTexture *pilot_textures;
static unsigned pilot_texture_capacity;
struct PilotNativeVertex {
    IDirect3DVertexBuffer8 *object;int uploaded,refetch;uint64_t last_use,generation;
    PilotResourcePages mirror;
};
static struct PilotNativeVertex *pilot_vertices;
static unsigned pilot_vertex_capacity;
static uint32_t pilot_bound_textures[4],pilot_bound_vertices[16];
static uint32_t pilot_bound_strides[16];
static unsigned pilot_blend_default_shape,pilot_blend_transient,pilot_blend_transient_proof,pilot_blend_draws;
static unsigned pilot_blend_noise;
static unsigned pilot_blend_default_depth_shape;
void pilot_gfx_noise_state(unsigned enabled)
{
    if(pilot_blend_noise!=enabled)pilot_gfx_batch_flush();
    pilot_blend_noise=enabled;
}
static int pilot_blend_depth_shape(ID3D11Texture2D *image,unsigned sampled)
{
    D3D11_TEXTURE2D_DESC desc;ID3D11Texture2D_GetDesc(image,&desc);
    /* GetDesc copies immutable CPU-owned descriptor fields; no GPU work or
     * framebuffer readback. Retain this proof with the owning allocation.
     * Output-only D24S8 can be typed; sampling its depth/stencil channels
     * requires the typeless allocation used by the conversion cache. */
    return desc.MipLevels==1 && desc.ArraySize==1 && desc.SampleDesc.Count==1 &&
        !desc.SampleDesc.Quality && !(desc.MiscFlags&D3D11_RESOURCE_MISC_TEXTURECUBE) &&
        (desc.Format==DXGI_FORMAT_R24G8_TYPELESS ||
         (!sampled && desc.Format==DXGI_FORMAT_D24_UNORM_S8_UINT));
}
static int pilot_blend_color_shape(ID3D11Texture2D *image)
{
    D3D11_TEXTURE2D_DESC desc;ID3D11Texture2D_GetDesc(image,&desc);
    return desc.MipLevels==1 && desc.ArraySize==1 && desc.SampleDesc.Count==1 &&
        !desc.SampleDesc.Quality && !(desc.MiscFlags&D3D11_RESOURCE_MISC_TEXTURECUBE) &&
        (desc.Format==DXGI_FORMAT_B8G8R8A8_UNORM || desc.Format==DXGI_FORMAT_R8G8B8A8_UNORM);
}
static uint32_t pilot_sampling_formats[4];
static ID3D11ShaderResourceView *pilot_sampling_views[4];
static unsigned pilot_sampling_views_dirty=15;
#include "graphics_replacements_backend.inc"
void pilot_d3d_raster_texture_mode(UINT native,const float scale[4][4]);
void pilot_d3d_fvf_prepare(UINT fvf,const float scale[4],const float offset[4]);
#include "graphics_completion_backend.inc"
#include "graphics_native_plane_resources.inc"
#include "graphics_native_plane_copy.inc"
#include "graphics_native_plane_draw.inc"
#ifdef PILOT_D3D_PHOBOS
/* The prepared donor UP ring is still bound at this exact submission point. */
void pilot_native_draw_prepared(unsigned count,unsigned first)
{
    /* This hook is only the closed fixed-FVF UP lowering. Its constructed
     * input layout fits the prepared interleaved vertex stride, even when
     * lowering expands the caller's original vertex. Preserve Draw first. */
    if(pilot_native_enabled() && pilot_native_epoch_enabled()) {
        ID3D11Buffer *buffer=NULL;UINT stride=0,offset=0;
        ID3D11DeviceContext_IAGetVertexBuffers(d3d8_GetD3D11Context(),0,1,&buffer,&stride,&offset);
        if(buffer && stride)pilot_native_epoch_vertex_span(0,stride);
        if(buffer)ID3D11Buffer_Release(buffer);
    }
    pilot_native_draw(count,first);
}
#endif
#include "graphics_strip_batch_backend.inc"
#include "graphics_visibility_backend.inc"
#if defined(PILOT_GPU_MOVIE_UPLOAD) && PILOT_GPU_MOVIE_UPLOAD && defined(PILOT_D3D_PHOBOS)
#include "graphics_movie_gpu.inc"
#endif
#include "graphics_quad_backend.inc"
#include "graphics_fan_backend.inc"
#include "graphics_index_backend.inc"
#include "graphics_flat_backend.inc"
#include "graphics_point_backend.inc"
#include "graphics_edge_backend.inc"
#include "graphics_depth_texture_backend.inc"
#include "graphics_default_depth_backend.inc"
#include "graphics_clear_backend.inc"
#include "graphics_native_plane_upload.inc"
#include "graphics_native_plane_backend.inc"
#include "graphics_gpu_profile.inc"

void pilot_gfx_pixel_fixed(void)
{
    pilot_gfx_batch_flush();
    if(!pilot_device)pilot_d3d_backend_stop("pixel binding before device creation");
    d3d8_combiners_set_pixel_shader(0);
    d3d8_shaders_prepare_pixel();
}

int32_t pilot_gfx_pixel_program(const uint32_t states[57],uint32_t texture_modes)
{
#ifdef PILOT_D3D_PHOBOS
    if(!pilot_device || !states || (states[53]&15)>8 || (texture_modes&~0xfffffu))return E_INVALIDARG;
    if(states[9]&0xe0u)return E_NOTIMPL; /* donor omits final sum complement/clamp */
    /* These are ABI register numbers, translated to the donor's host enum.
     * Unsupported donor texture programs must not produce a zero/fallback draw. */
    for(unsigned stage=0;stage<4;++stage) {
        unsigned mode=(texture_modes>>(stage*5))&31;
        if(mode>0x12 || mode==5 || mode==7 || mode==8 || mode==10 || mode==0x12)
            return E_NOTIMPL;
        if(mode==6 && (!stage || (stage>1 && ((states[56]>>(8+stage*4))&15)>=stage)))
            return E_INVALIDARG; /* A dependent lookup must read an earlier stage. */
    }
    const struct {unsigned xbox,host,count;} groups[]={
        {0,200,8},{8,208,2},{10,235,8},{18,243,8},{26,226,8},
        {34,210,8},{43,198,2},{45,218,8},{53,234,1},{55,252,2}};
    const DWORD *host=d3d8_GetRenderStates();
    for(unsigned g=0;g<sizeof(groups)/sizeof(groups[0]);++g)
        for(unsigned i=0;i<groups[g].count;++i) {
            unsigned slot=groups[g].host+i;uint32_t value=states[groups[g].xbox+i];
            if(host[slot]!=value)pilot_gfx_set_state(slot,value);
        }
    uint32_t modes=D3D8_PSTEXTUREMODES_XBOX|texture_modes;
    if(host[D3DRS_PSTEXTUREMODES]!=modes)pilot_gfx_set_state(D3DRS_PSTEXTUREMODES,modes);
    /* Nonzero selector; all structure and constants come from the state array. */
    DWORD selector=0x80u|(states[53]&15);
    if(d3d8_combiners_get_pixel_shader()!=selector)pilot_gfx_batch_flush();
    d3d8_combiners_set_pixel_shader(selector);
    return S_OK;
#else
    (void)states;(void)texture_modes;return E_NOTIMPL;
#endif
}

__declspec(noreturn) void pilot_d3d_backend_stop(const char *reason)
{
    fprintf(stderr,"[D3D BACKEND STOP] %s\n",reason); fflush(stderr);
    pilot_session_report_stop(reason,2);ExitProcess(2);
}
HRESULT pilot_d3d_require(HRESULT result,const char *file,unsigned line)
{
    if (FAILED(result)) {
        fprintf(stderr,"[D3D FAILURE] %s:%u status=%08lx\n",file,line,(unsigned long)result);
        pilot_d3d_backend_stop("native graphics work failed");
    }
    return result;
}
#ifndef PILOT_DXVK_NATIVE
static LRESULT CALLBACK pilot_window_proc(HWND window,UINT message,WPARAM wparam,LPARAM lparam)
{
    LRESULT handled;
    if(pilot_window_host_message(&pilot_window_host,message,wparam,lparam,&handled))return handled;
    if(message==WM_PAINT && !pilot_device && pilot_saved_display) {
        PAINTSTRUCT paint;HDC dc=BeginPaint(window,&paint);RECT client;GetClientRect(window,&client);
        BITMAPINFO info={0};info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth=(LONG)pilot_saved_width;info.bmiHeader.biHeight=-(LONG)pilot_saved_height;
        info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;info.bmiHeader.biCompression=BI_RGB;
        int result=StretchDIBits(dc,0,0,client.right,client.bottom,0,0,pilot_saved_width,pilot_saved_height,
            pilot_saved_display,&info,DIB_RGB_COLORS,SRCCOPY);
        EndPaint(window,&paint);
        if(result==GDI_ERROR)pilot_d3d_backend_stop("persisted display repaint failed");
        return 0;
    }
    if (message==WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(window,message,wparam,lparam);
}
#endif
void pilot_gfx_close(void)
{
    pilot_gfx_batch_flush();
#ifdef PILOT_D3D_PHOBOS
    pilot_native_cb_discard_owners();
#endif
    pilot_native_epoch_close();
#ifdef PILOT_D3D_PHOBOS
    (void)pilot_native_cb_version_barrier(NULL);
    pilot_native_cb_binding_owner(NULL);
    prepared_state_detach(d3d8_GetD3D11Context());
#endif
#ifdef PILOT_D3D_PHOBOS
    pilot_native_upload_close();pilot_native_frame_degraded=0;
    memset(pilot_native_presented_size,0,sizeof(pilot_native_presented_size));
#endif
    pilot_gpu_measure_close();
    pilot_replacement_close();
    pilot_strip_batch_close();
    pilot_deferred_invalidate();
    pilot_visual_gamma_reset();
    pilot_blend_default_shape=pilot_blend_transient=pilot_blend_transient_proof=pilot_blend_draws=0;
    pilot_blend_noise=0;
    pilot_blend_default_depth_shape=0;
    memset(pilot_bound_strides,0,sizeof(pilot_bound_strides));
    pilot_visibility_close();
    pilot_completion_close();
    pilot_quad_close();
    pilot_fan_close();
    pilot_index_close();
    pilot_flat_close();
    pilot_point_close();
    pilot_edge_close();
    pilot_depth_texture_close();
    pilot_default_depth_close();
    pilot_clear_close();
    pilot_visual_close();
#if defined(PILOT_GPU_MOVIE_UPLOAD) && PILOT_GPU_MOVIE_UPLOAD && defined(PILOT_D3D_PHOBOS)
    pilot_movie_gpu_close();
#endif
    pilot_logic_copy=pilot_requested_blend=0;
    pilot_gfx_shaders_close();
    for (unsigned i=0;i<pilot_vertex_capacity;++i){
        if(pilot_vertices[i].object) pilot_d3d_backend_stop("device close with outstanding vertex ownership");
        pilot_resource_pages_clear(&pilot_vertices[i].mirror);
    }
    free(pilot_vertices);pilot_vertices=NULL;pilot_vertex_capacity=0;
    for (unsigned i=0;i<pilot_texture_capacity;++i)
        if(pilot_textures[i].object) pilot_d3d_backend_stop("device close with outstanding texture ownership");
    free(pilot_textures);pilot_textures=NULL;pilot_texture_capacity=0;
    memset(pilot_sampling_views,0,sizeof(pilot_sampling_views));pilot_sampling_views_dirty=15;
    memset(pilot_sampling_formats,0,sizeof(pilot_sampling_formats));
    for (unsigned i=0;i<4;++i) {
        if (pilot_surface_refs[i]) pilot_d3d_backend_stop("device close with outstanding surface ownership");
        if (pilot_surfaces[i]) { ID3D11Texture2D_Release(pilot_surfaces[i]); pilot_surfaces[i]=NULL; }
        pilot_image_use_release(pilot_surface_use[i]);pilot_surface_use[i]=NULL;
    }
    if(pilot_default_depth){ID3D11DepthStencilView_Release(pilot_default_depth);pilot_default_depth=NULL;}
    pilot_color_target=pilot_depth_target=0;
    memset(&pilot_initializer,0,sizeof(pilot_initializer));pilot_default_color_format=0;
#ifdef PILOT_D3D_PHOBOS
    pilot_guest_resolve_close();
#endif
    if (pilot_device) { pilot_device->lpVtbl->Release(pilot_device); pilot_device=NULL; }
    if (pilot_factory) { pilot_factory->lpVtbl->Release(pilot_factory); pilot_factory=NULL; }
#ifdef PILOT_DXVK_NATIVE
    if(pilot_window && !pilot_saved_display && !pilot_window_persistent) {
        pilot_window_host_save(&pilot_window_host);SDL_DestroyWindow(pilot_window);pilot_window=NULL;pilot_visible=0;
    }
#else
    if(pilot_window && (pilot_saved_display || pilot_window_persistent)) {
        if(pilot_saved_display){InvalidateRect(pilot_window,NULL,FALSE);UpdateWindow(pilot_window);}
    }
    else {
        if (pilot_window) { DestroyWindow(pilot_window); pilot_window=NULL; }
        pilot_visible=0;
    }
    MSG message; while (PeekMessageW(&message,NULL,WM_QUIT,WM_QUIT,PM_REMOVE)) {}
#endif
}
int32_t pilot_gfx_parameters(const uint32_t p[17])
{
    if (!p || !p[0] || !p[1] || p[0]>4096 || p[1]>4096) return E_INVALIDARG;
    PilotPresentation parsed;
    if(!pilot_presentation_parse(p,&parsed))return E_NOTIMPL;
    /* A logical-size Gaussian front image must not silently discard an
     * elective higher-resolution scene. A separate enhanced resolve owner is
     * needed before that combination can be enabled. */
    if(p[4]==0x2222 && (pilot_visual.internal_height || pilot_visual.supersample!=1))return E_NOTIMPL;
#ifndef PILOT_D3D_PHOBOS
    if(p[4]!=0x11 || !p[8] || p[10])return E_NOTIMPL;
#endif
    return S_OK;
}
static int32_t pilot_window_open(unsigned width,unsigned height)
{
#ifdef PILOT_DXVK_NATIVE
    if(pilot_window)return S_OK;
    if(SDL_InitSubSystem(SDL_INIT_VIDEO)!=0)return E_FAIL;
    char title[1024];if(!WideCharToMultiByte(CP_UTF8,0,pilot_window_title,-1,title,sizeof(title),NULL,NULL))return E_INVALIDARG;
    RECT client=pilot_client_rectangle(width,height);
    pilot_window=SDL_CreateWindow(title,SDL_WINDOWPOS_CENTERED,SDL_WINDOWPOS_CENTERED,
        client.right-client.left,client.bottom-client.top,SDL_WINDOW_HIDDEN|SDL_WINDOW_RESIZABLE|SDL_WINDOW_VULKAN);
    if(!pilot_window){fprintf(stderr,"[WINDOW STOP] %s\n",SDL_GetError());return E_FAIL;}
    pilot_window_host_init(&pilot_window_host,pilot_window);return S_OK;
#else
    WNDCLASSW window_class={0};window_class.lpfnWndProc=pilot_window_proc;
    window_class.hCursor=LoadCursor(NULL,IDC_ARROW);
    window_class.hInstance=GetModuleHandleW(NULL);window_class.lpszClassName=L"xlle-native-reference";
    if(!RegisterClassW(&window_class) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)
        return HRESULT_FROM_WIN32(GetLastError());
    RECT client=pilot_client_rectangle(width,height);
    if(pilot_window)return S_OK;
    memset(&pilot_window_host,0,sizeof(pilot_window_host));
    pilot_window=CreateWindowW(window_class.lpszClassName,pilot_window_title,WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT,CW_USEDEFAULT,client.right-client.left,client.bottom-client.top,NULL,NULL,window_class.hInstance,NULL);
    if(!pilot_window)return HRESULT_FROM_WIN32(GetLastError());
    pilot_window_host_init(&pilot_window_host,pilot_window);
    return S_OK;
#endif
}
int32_t pilot_gfx_create(const uint32_t p[17])
{
    if(pilot_device)return E_INVALIDARG;
    int32_t validation=pilot_gfx_parameters(p);if(validation<0)return validation;
#ifdef PILOT_D3D_PHOBOS
    if(pilot_native_prepared_jobs_enabled() && pilot_native_enabled())
        (void)pilot_native_cb_version_barrier(pilot_native_cb_epoch_barrier);
#endif
    if(!pilot_presentation_parse(p,&pilot_presentation))return E_INVALIDARG;
    pilot_initializer.precision_policy=PILOT_COLOR_NATIVE_RGBA8;pilot_default_color_format=p[2];
    /* Hidden until scene qualification; a successful hidden present is not
     * treated as title cadence evidence. Tests read actual GPU output. */
    if(!pilot_window || !pilot_window_persistent) {
        int32_t result=pilot_window_open(p[0],p[1]);
        if(result<0)return result;
    }
    /* The real graphics thread owns and pumps this window for the title's
     * lifetime. The XBE bootstrap thread may terminate after creating it. */
    const char *startup_module=getenv("XLLE_PILOT_BOOT_MODULE");
    if(startup_module && *startup_module)pilot_window_persistent=1;
    pilot_startup_window();
    pilot_factory=xbox_Direct3DCreate8(0);
    if (!pilot_factory) { pilot_gfx_close(); return E_OUTOFMEMORY; }
    D3DPRESENT_PARAMETERS pp={0};
    pp.BackBufferWidth=p[0]; pp.BackBufferHeight=p[1]; pp.BackBufferFormat=(D3DFORMAT)p[2];
    pp.BackBufferCount=p[3]; pp.MultiSampleType=(D3DMULTISAMPLE_TYPE)p[4]; pp.SwapEffect=p[5];
    pp.hDeviceWindow=pilot_window; pp.Windowed=TRUE; pp.EnableAutoDepthStencil=p[8];
    pp.AutoDepthStencilFormat=(D3DFORMAT)p[9]; pp.Flags=p[10];
    pp.FullScreen_RefreshRateInHz=p[11]; pp.FullScreen_PresentationInterval=p[12];
    HRESULT result=pilot_factory->lpVtbl->CreateDevice(pilot_factory,0,1,pilot_window,0,&pp,&pilot_device);
#ifdef PILOT_D3D_PHOBOS
    if(SUCCEEDED(result) && pilot_native_enabled() && pilot_native_state_owner_enabled()) {
        /* Initial donor setup already bound native state; synchronize once,
         * then every native and private setter owns subsequent transitions. */
        if(prepared_state_attach(d3d8_GetD3D11Context(),0))
            pilot_native_cb_binding_owner(prepared_state_rebind);
    }
#endif
    if(SUCCEEDED(result)) {
        IDXGIFactory *factory=NULL;
        result=IDXGISwapChain_GetParent(d3d8_GetSwapChain(),&IID_IDXGIFactory,(void**)&factory);
        if(SUCCEEDED(result)) {
            result=IDXGIFactory_MakeWindowAssociation(factory,pilot_window,DXGI_MWA_NO_WINDOW_CHANGES|DXGI_MWA_NO_ALT_ENTER);
            IDXGIFactory_Release(factory);
        }
    }
    if (SUCCEEDED(result) && p[8]) {
        ID3D11DeviceContext_OMGetRenderTargets(d3d8_GetD3D11Context(),0,NULL,&pilot_default_depth);
        if(!pilot_default_depth)pilot_d3d_backend_stop("native default depth surface is absent");
        ID3D11Resource *resource=NULL;ID3D11DepthStencilView_GetResource(pilot_default_depth,&resource);
        result=ID3D11Resource_QueryInterface(resource,&IID_ID3D11Texture2D,(void**)&pilot_surfaces[2]);ID3D11Resource_Release(resource);
        pilot_depth_target=UINT32_MAX;
    }
    if (SUCCEEDED(result)) {
#ifdef PILOT_D3D_PHOBOS
        /* Phobos renders into a scene image and resolves it at Swap. The
         * swapchain itself contains the previous resolved presentation. */
        ID3D11Resource *scene=(ID3D11Resource*)rhi_d3d11_native_image(d3d8_GetSceneImage());
        result=scene?ID3D11Resource_QueryInterface(scene,&IID_ID3D11Texture2D,(void**)&pilot_surfaces[0]):E_FAIL;
#else
        result=IDXGISwapChain_GetBuffer(d3d8_GetSwapChain(),0,&IID_ID3D11Texture2D,(void**)&pilot_surfaces[0]);
#endif
        if (SUCCEEDED(result)) {
            D3D11_TEXTURE2D_DESC desc; ID3D11Texture2D_GetDesc(pilot_surfaces[0],&desc);
            pilot_blend_default_shape=pilot_gfx_width()==640 && pilot_gfx_height()==480 &&
                desc.Width==d3d8_GetBackbufferWidth() && desc.Height==d3d8_GetBackbufferHeight() && desc.MipLevels==1 &&
                desc.ArraySize==1 && desc.SampleDesc.Count==1 && !desc.SampleDesc.Quality &&
                !(desc.MiscFlags&D3D11_RESOURCE_MISC_TEXTURECUBE) && desc.Format==DXGI_FORMAT_R8G8B8A8_UNORM;
            pilot_blend_default_depth_shape=pilot_surfaces[2] && pilot_blend_depth_shape(pilot_surfaces[2],0);
#ifdef PILOT_D3D_PHOBOS
            if(p[4]==0x2222) {
                result=pilot_guest_resolve_prepare(p[0],p[1]);
                if(SUCCEEDED(result)) {
                    pilot_surfaces[1]=(ID3D11Texture2D*)rhi_d3d11_native_image(pilot_guest_resolved.image);
                    ID3D11Texture2D_AddRef(pilot_surfaces[1]);
                }
            } else
#endif
            {
                desc.BindFlags=D3D11_BIND_SHADER_RESOURCE; desc.MiscFlags=0;
                result=ID3D11Device_CreateTexture2D(d3d8_GetD3D11Device(),&desc,NULL,&pilot_surfaces[1]);
                if(SUCCEEDED(result) && pilot_presentation.copy_buffers==2)
                    result=ID3D11Device_CreateTexture2D(d3d8_GetD3D11Device(),&desc,NULL,&pilot_surfaces[3]);
            }
        }
    }
    if(SUCCEEDED(result))for(unsigned i=0;i<4;++i)if(pilot_surfaces[i]) {
        pilot_surface_use[i]=pilot_image_use_create();
        if(!pilot_surface_use[i]){result=E_OUTOFMEMORY;break;}
#ifdef PILOT_D3D_PHOBOS
        pilot_native_attach(pilot_surface_use[i],pilot_surfaces[i],p[0],p[1]);
#endif
    }
    if (FAILED(result)) pilot_gfx_close();
    else {free(pilot_saved_display);pilot_saved_display=NULL;
#ifdef PILOT_D3D_PHOBOS
        pilot_donor_output_images(d3d8_GetSceneImage(),pilot_donor_default_depth(),1);
#endif
    }
    if(SUCCEEDED(result))pilot_gpu_measure_open();
    return result;
}
int32_t pilot_gfx_reset(const uint32_t p[17])
{
    pilot_gfx_batch_flush();
    /* The donor keeps this D3D device. Retain submitted snapshot ownership
     * until its GPU event completes, across the guest target replacement. */
    pilot_native_epoch_flush_reason(COST_EPOCH_OTHER);
    pilot_deferred_invalidate();
#ifdef PILOT_D3D_PHOBOS
    if(!pilot_device)return E_FAIL;
    if(pilot_presentation.copy_buffers==2 || (p && p[3]==2))return E_NOTIMPL;
    HRESULT result=pilot_gfx_parameters(p);if(FAILED(result))return result;
    PilotPresentation previous=pilot_presentation,next;
    if(!pilot_presentation_parse(p,&next))return E_INVALIDARG;
    struct PilotImageUse *uses[3]={0};ID3D11Texture2D *front=NULL;
    PilotGuestResolved retained=pilot_guest_resolved,staged={0};
    for(unsigned i=0;i<3;++i)if(pilot_presentation_mask(&next)&(1u<<i)) {
        uses[i]=pilot_image_use_create();if(!uses[i]){result=E_OUTOFMEMORY;goto stage_failed;}
    }
    if(next.sample_type==0x2222) {
        memset(&pilot_guest_resolved,0,sizeof(pilot_guest_resolved));
        result=pilot_guest_resolve_prepare(p[0],p[1]);staged=pilot_guest_resolved;
        pilot_guest_resolved=retained;
        if(FAILED(result))goto stage_failed;
        front=(ID3D11Texture2D*)rhi_d3d11_native_image(staged.image);ID3D11Texture2D_AddRef(front);
    } else {
        uint32_t size[2];
        if(pilot_native_enabled()){size[0]=p[0];size[1]=p[1];}
        else if(!pilot_visual_mods_size(&pilot_visual,p[0],p[1],p[0],p[1],16384,size)){result=E_INVALIDARG;goto stage_failed;}
        D3D11_TEXTURE2D_DESC desc={0};desc.Width=size[0];desc.Height=size[1];desc.MipLevels=desc.ArraySize=1;
        desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;
        desc.Usage=D3D11_USAGE_DEFAULT;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        result=ID3D11Device_CreateTexture2D(d3d8_GetD3D11Device(),&desc,NULL,&front);if(FAILED(result))goto stage_failed;
    }
    /* All fallible adapter allocations precede the donor's transactional reset.
     * Its scene-size callback also updates logical metadata: restore on failure. */
    ID3D11DeviceContext *ctx=d3d8_GetD3D11Context();
    ID3D11RenderTargetView *old_color=NULL;ID3D11DepthStencilView *old_depth=NULL;
    ID3D11DeviceContext_OMGetRenderTargets(ctx,1,&old_color,&old_depth);
    uint32_t old_width=pilot_guest_width,old_height=pilot_guest_height,old_viewport[6];
    memcpy(old_viewport,pilot_guest_viewport,sizeof(old_viewport));pilot_presentation=next;
    extern HRESULT pilot_donor_reset_display(UINT width,UINT height,DWORD format);
    pilot_gpu_measure_end(1);
    result=pilot_donor_reset_display(p[0],p[1],p[2]);
    if(FAILED(result)) {
        ID3D11DeviceContext_OMSetRenderTargets(ctx,1,&old_color,old_depth);
        pilot_presentation=previous;pilot_guest_width=old_width;pilot_guest_height=old_height;
        memcpy(pilot_guest_viewport,old_viewport,sizeof(old_viewport));
    }
    if(old_color)ID3D11RenderTargetView_Release(old_color);
    if(old_depth)ID3D11DepthStencilView_Release(old_depth);
    if(FAILED(result))goto stage_failed;
    pilot_visual_close();
    pilot_native_upload_close();
#if defined(PILOT_GPU_MOVIE_UPLOAD) && PILOT_GPU_MOVIE_UPLOAD && defined(PILOT_D3D_PHOBOS)
    pilot_movie_gpu_close();
#endif
    pilot_default_depth_close();
    for(unsigned i=0;i<3;++i) {
        while(pilot_surface_refs[i]){ID3D11Texture2D_Release(pilot_surfaces[i]);--pilot_surface_refs[i];}
        if(pilot_surfaces[i])ID3D11Texture2D_Release(pilot_surfaces[i]);pilot_surfaces[i]=NULL;
        pilot_image_use_release(pilot_surface_use[i]);pilot_surface_use[i]=uses[i];uses[i]=NULL;
    }
    if(pilot_default_depth)ID3D11DepthStencilView_Release(pilot_default_depth);pilot_default_depth=NULL;
    pilot_guest_resolve_close();pilot_guest_resolved=staged;memset(&staged,0,sizeof(staged));
    pilot_surfaces[1]=front;front=NULL;
    if(next.depth) {
        ID3D11DeviceContext_OMGetRenderTargets(ctx,0,NULL,&pilot_default_depth);
        if(!pilot_default_depth)pilot_d3d_backend_stop("reset did not allocate requested depth storage");
        ID3D11Resource *depth=NULL;ID3D11DepthStencilView_GetResource(pilot_default_depth,&depth);
        pilot_d3d_require(ID3D11Resource_QueryInterface(depth,&IID_ID3D11Texture2D,(void**)&pilot_surfaces[2]),__FILE__,__LINE__);
        ID3D11Resource_Release(depth);
    }
    ID3D11Resource *scene=(ID3D11Resource*)rhi_d3d11_native_image(d3d8_GetSceneImage());
    pilot_d3d_require(ID3D11Resource_QueryInterface(scene,&IID_ID3D11Texture2D,(void**)&pilot_surfaces[0]),__FILE__,__LINE__);
    D3D11_TEXTURE2D_DESC desc;ID3D11Texture2D_GetDesc(pilot_surfaces[0],&desc);
    pilot_blend_default_shape=pilot_gfx_width()==640 && pilot_gfx_height()==480 &&
        desc.Width==d3d8_GetBackbufferWidth() && desc.Height==d3d8_GetBackbufferHeight() && desc.MipLevels==1 &&
        desc.ArraySize==1 && desc.SampleDesc.Count==1 && !desc.SampleDesc.Quality &&
        !(desc.MiscFlags&D3D11_RESOURCE_MISC_TEXTURECUBE) && desc.Format==DXGI_FORMAT_R8G8B8A8_UNORM;
    pilot_blend_default_depth_shape=pilot_surfaces[2] && pilot_blend_depth_shape(pilot_surfaces[2],0);
    pilot_native_frame_degraded=0;
    memset(pilot_native_presented_size,0,sizeof(pilot_native_presented_size));
    for(unsigned i=0;i<3;++i)if(pilot_surfaces[i])pilot_native_attach(pilot_surface_use[i],pilot_surfaces[i],p[0],p[1]);
    pilot_blend_transient=pilot_blend_transient_proof=0;
    pilot_color_target=0;pilot_depth_target=next.depth?UINT32_MAX:0;pilot_default_color_format=p[2];
    pilot_edge_close();
    pilot_gfx_lighting_invalidate();
    memset(&pilot_initializer,0,sizeof(pilot_initializer));pilot_initializer.precision_policy=PILOT_COLOR_NATIVE_RGBA8;
    pilot_donor_output_images(d3d8_GetSceneImage(),pilot_donor_default_depth(),1);
    /* Guest Reset reallocates console presentation storage. The host window
     * belongs to the player: preserve its size, position and maximized state.
     * The donor's next present fits/resizes its swapchain to that client area. */
    free(pilot_saved_display);pilot_saved_display=NULL;
    pilot_gpu_measure_begin();
    return S_OK;
stage_failed:
    if(front)ID3D11Texture2D_Release(front);
    for(unsigned i=0;i<3;++i)pilot_image_use_release(uses[i]);
    pilot_guest_resolved=staged;pilot_guest_resolve_close();pilot_guest_resolved=retained;
    pilot_gpu_measure_begin();
    return result;
#else
    (void)p;return E_NOTIMPL;
#endif
}
int32_t pilot_gfx_clear(uint32_t flags,uint32_t color,float depth,uint32_t stencil)
{
    pilot_gfx_batch_flush();
    pilot_native_epoch_flush_reason(COST_EPOCH_CLEAR);
    if (!pilot_device) return E_FAIL;
    if(!flags)return S_OK;
    ID3D11RenderTargetView *rtv=NULL;ID3D11DepthStencilView *dsv=NULL;
    ID3D11DeviceContext *ctx=d3d8_GetD3D11Context();ID3D11DeviceContext_OMGetRenderTargets(ctx,1,&rtv,&dsv);
    HRESULT hr=S_OK;
    if((flags&1) && !rtv || (flags&6) && !dsv)hr=E_INVALIDARG;
    if(SUCCEEDED(hr)) {
        D3D11_TEXTURE2D_DESC shape={0},depth_shape={0};
        pilot_clear_shape((ID3D11View*)(rtv?(void*)rtv:(void*)dsv),&shape);
        if(flags&6)pilot_clear_shape((ID3D11View*)dsv,&depth_shape);
        D3D11_VIEWPORT viewport;UINT count=1;ID3D11DeviceContext_RSGetViewports(ctx,&count,&viewport);
        if(count!=1)hr=E_INVALIDARG;
        else {
            D3D11_RECT rect={(LONG)fmaxf(0,ceilf(viewport.TopLeftX-.5f)),(LONG)fmaxf(0,ceilf(viewport.TopLeftY-.5f)),
                (LONG)fminf(shape.Width,ceilf(viewport.TopLeftX+viewport.Width-.5f)),(LONG)fminf(shape.Height,ceilf(viewport.TopLeftY+viewport.Height-.5f))};
            int full=!rect.left && !rect.top && rect.right==shape.Width && rect.bottom==shape.Height &&
                (!(flags&6) || (depth_shape.Width==shape.Width && depth_shape.Height==shape.Height));
            if(rect.right>rect.left && rect.bottom>rect.top && flags) {
                if(!full)pilot_clear_rectangle(flags,color,depth,stencil,&rect);
                else {
                    if(flags&1){float rgba[]={((color>>16)&255)/255.0f,((color>>8)&255)/255.0f,(color&255)/255.0f,(color>>24)/255.0f};ID3D11DeviceContext_ClearRenderTargetView(ctx,rtv,rgba);}
                    if(flags&6)ID3D11DeviceContext_ClearDepthStencilView(ctx,dsv,((flags&2)?1:0)|((flags&4)?2:0),depth,(UINT8)stencil);
                }
                pilot_native_clear(rtv,dsv,flags,color,depth,stencil,&rect);
            }
        }
        if((flags&1) && pilot_color_target){pilot_textures[pilot_color_target-1].uploaded=1;pilot_textures[pilot_color_target-1].gpu_written=1;}
        if((flags&6) && pilot_depth_target && pilot_depth_target!=UINT32_MAX){pilot_textures[pilot_depth_target-1].uploaded=1;pilot_textures[pilot_depth_target-1].gpu_written=1;}
    }
    if(SUCCEEDED(hr) && flags)pilot_mark_targets(flags,pilot_mark_work());
    if(rtv)ID3D11RenderTargetView_Release(rtv);if(dsv)ID3D11DepthStencilView_Release(dsv);return hr;
}
/* The original rasterizer keeps window X/Y to 1/16 of a pixel. With elective
 * host upscaling a pixel is smaller, and the original step then moves vertices
 * by a visible part of one: steep surfaces tilt enough to change depth order.
 * Refine it below the host rasterizer's own 1/256 step, by a whole multiple so
 * every original position stays representable. 1x output is unchanged, and
 * grid[2] keeps the average position of the original truncation. */
static unsigned pilot_raster_refine=1;
void pilot_gfx_raster_grid(float grid[4])
{
    grid[0]=16.0f*pilot_raster_refine;grid[1]=1/grid[0];grid[2]=.5f/grid[0]-.03125f;grid[3]=0;
}
int32_t pilot_gfx_viewport(const void *viewport)
{
    pilot_gfx_batch_flush();
    if (!pilot_device) return E_FAIL;
    HRESULT result=pilot_device->lpVtbl->SetViewport(pilot_device,(const D3DVIEWPORT8*)viewport);
    if(SUCCEEDED(result)) {
        memcpy(pilot_guest_viewport,viewport,sizeof(pilot_guest_viewport));
        pilot_raster_refine=1;
        if(pilot_visual_scaled() || pilot_presentation.sample_type==0x2222) {
            /* Resources retained over Reset keep their own physical scale.
             * Derive it from the actual current target, not today's backbuffer. */
            ID3D11RenderTargetView *rtv=NULL;ID3D11Resource *resource=NULL;
            ID3D11DeviceContext *ctx=d3d8_GetD3D11Context();
            ID3D11DeviceContext_OMGetRenderTargets(ctx,1,&rtv,NULL);
            if(!rtv)return E_FAIL;ID3D11RenderTargetView_GetResource(rtv,&resource);ID3D11RenderTargetView_Release(rtv);
            D3D11_TEXTURE2D_DESC desc;ID3D11Texture2D_GetDesc((ID3D11Texture2D*)resource,&desc);ID3D11Resource_Release(resource);
            D3D8Texture *target=pilot_color_target?(D3D8Texture*)pilot_textures[pilot_color_target-1].object:NULL;
            float sx=(float)desc.Width/(target?target->width:pilot_gfx_width());
            float sy=(float)desc.Height/(target?target->height:pilot_gfx_height());
            if(pilot_visual_scaled() && (sx>1 || sy>1))pilot_raster_refine=256;
            const D3DVIEWPORT8 *v=viewport;
            D3D11_VIEWPORT scaled={v->X*sx,v->Y*sy,v->Width*sx,v->Height*sy,v->MinZ,v->MaxZ};
            ID3D11DeviceContext_RSSetViewports(ctx,1,&scaled);
        }
    }
    return result;
}
int32_t pilot_gfx_get_viewport(uint32_t viewport[6])
{
    if (!pilot_device || !viewport) return E_INVALIDARG;
    if(pilot_visual_scaled() || pilot_presentation.sample_type==0x2222){memcpy(viewport,pilot_guest_viewport,sizeof(pilot_guest_viewport));return S_OK;}
    D3D11_VIEWPORT current; UINT count=1;
    ID3D11DeviceContext_RSGetViewports(d3d8_GetD3D11Context(),&count,&current);
    if (count!=1) return E_FAIL;
    viewport[0]=(uint32_t)current.TopLeftX; viewport[1]=(uint32_t)current.TopLeftY;
    viewport[2]=(uint32_t)current.Width; viewport[3]=(uint32_t)current.Height;
    memcpy(viewport+4,&current.MinDepth,4); memcpy(viewport+5,&current.MaxDepth,4);
    return S_OK;
}
int32_t pilot_gfx_transform(unsigned state,const float matrix[16])
{
    pilot_gfx_batch_flush();
    static const D3DTRANSFORMSTATETYPE states[]={D3DTS_VIEW,D3DTS_PROJECTION,
        D3DTS_TEXTURE0,D3DTS_TEXTURE1,D3DTS_TEXTURE2,D3DTS_TEXTURE3,
        D3DTS_WORLD,D3DTS_WORLD1,D3DTS_WORLD2,D3DTS_WORLD3};
    if(!pilot_device || state>=10 || !matrix)return E_INVALIDARG;
    return pilot_device->lpVtbl->SetTransform(pilot_device,states[state],(const D3DMATRIX*)matrix);
}
static int pilot_review_pump(void)
{
#ifdef PILOT_DXVK_NATIVE
    int quit=pilot_window_host_pump(&pilot_window_host);
#else
    MSG message;int quit=0;
    while(PeekMessageW(&message,NULL,0,0,PM_REMOVE)) {
        if(message.message==WM_QUIT){quit=1;break;}
        TranslateMessage(&message);DispatchMessageW(&message);
    }
#endif
#ifdef PILOT_D3D_PHOBOS
    /* Read the existing displayed image without issuing another guest frame. */
    pilot_visual_real_present=1;pilot_debug_capture_presented();pilot_visual_real_present=0;
#endif
    return quit;
}
int32_t pilot_gfx_present(void)
{
    /* This HWND belongs to the rendering thread, not SDL's input/bootstrap
     * thread. Dispatch its ordinary move/resize/close messages every frame. */
#ifdef PILOT_DXVK_NATIVE
    uint32_t quit=pilot_window_host_pump(&pilot_window_host);
#else
    MSG message;uint32_t quit=0;
    while(PeekMessageW(&message,NULL,0,0,PM_REMOVE)) {
        if(message.message==WM_QUIT){quit=1;break;}
        TranslateMessage(&message);DispatchMessageW(&message);
    }
#endif
    if(pilot_debug_quit_requested())quit=1;
    pilot_session_value(PILOT_SESSION_WINDOW,1,&quit,sizeof(quit));
    if(quit){pilot_window_host_save(&pilot_window_host);pilot_session_report_stop("window closed",0);ExitProcess(0);}
    pilot_gfx_batch_flush();
    pilot_strip_batch_profile();
    pilot_native_epoch_flush_reason(COST_EPOCH_PRESENT);
    if (!pilot_device) return E_FAIL;
    uint32_t requested_size[2];
    if(pilot_debug_take_client_size(requested_size)) {
#ifdef PILOT_DXVK_NATIVE
        SDL_SetWindowSize(pilot_window,(int)requested_size[0],(int)requested_size[1]);
#else
        RECT rectangle={0,0,(LONG)requested_size[0],(LONG)requested_size[1]};
        DWORD style=(DWORD)GetWindowLongPtrW(pilot_window,GWL_STYLE);
        DWORD extended=(DWORD)GetWindowLongPtrW(pilot_window,GWL_EXSTYLE);
        if(!AdjustWindowRectEx(&rectangle,style,GetMenu(pilot_window)!=NULL,extended) ||
           !SetWindowPos(pilot_window,NULL,0,0,rectangle.right-rectangle.left,rectangle.bottom-rectangle.top,
                SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE))return HRESULT_FROM_WIN32(GetLastError());
#endif
    }
    if(pilot_presentation.copy_buffers==2) {
        /* Keep each physical image and its completion owner together, just
         * as the original COPY path exchanges Data/Lock in its two scanouts.
         * Public AddRef counts belong to logical surface headers. */
        for(unsigned i=0;i<pilot_surface_refs[1];++i)ID3D11Texture2D_Release(pilot_surfaces[1]);
        for(unsigned i=0;i<pilot_surface_refs[3];++i)ID3D11Texture2D_Release(pilot_surfaces[3]);
        ID3D11Texture2D *image=pilot_surfaces[1];pilot_surfaces[1]=pilot_surfaces[3];pilot_surfaces[3]=image;
        struct PilotImageUse *use=pilot_surface_use[1];pilot_surface_use[1]=pilot_surface_use[3];pilot_surface_use[3]=use;
        for(unsigned i=0;i<pilot_surface_refs[1];++i)ID3D11Texture2D_AddRef(pilot_surfaces[1]);
        for(unsigned i=0;i<pilot_surface_refs[3];++i)ID3D11Texture2D_AddRef(pilot_surfaces[3]);
    }
    const char *visible=getenv("XLLE_PILOT_VISIBLE");
    int boot_handoff=pilot_boot_handoff();
    if(!boot_handoff && !pilot_visible && visible && !strcmp(visible,"1")) {
        pilot_window_host_show(&pilot_window_host);pilot_visible=1;
    }
    uint64_t started=pilot_gpu_call_begin();
    pilot_gpu_measure_split(1);
#ifdef PILOT_D3D_PHOBOS
    if(pilot_presentation.sample_type==0x2222) {
        int32_t resolved=pilot_guest_resolve();if(resolved<0){pilot_gpu_measure_end(1);pilot_gpu_measure_begin();return resolved;}
    } else
#endif
    ID3D11DeviceContext_CopyResource(d3d8_GetD3D11Context(),(ID3D11Resource*)pilot_surfaces[1],(ID3D11Resource*)pilot_surfaces[0]);
#ifdef PILOT_D3D_PHOBOS
    if(pilot_presentation.sample_type!=0x2222)pilot_native_copy_completed((ID3D11Resource*)pilot_surfaces[1],(ID3D11Resource*)pilot_surfaces[0]);
#endif
    pilot_gpu_call_end("present CopyResource",started);
    pilot_surface_use[0]->serial=pilot_surface_use[1]->serial=pilot_mark_work();
    pilot_surface_use[1]->write_serial=pilot_surface_use[1]->serial;
    started=pilot_gpu_call_begin();
#ifdef PILOT_D3D_PHOBOS
    pilot_visual_real_present=1;
    pilot_native_presented_size[0]=d3d8_GetBackbufferWidth();
    pilot_native_presented_size[1]=d3d8_GetBackbufferHeight();
#endif
    pilot_gpu_measure_split(2);
    /* Includes CPU presentation work. Nested waits belong to this span. */
    struct PilotCostSpan cost_swap=pilot_cost_wait_begin();
    int32_t result=pilot_device->lpVtbl->Swap(pilot_device,0);
    pilot_cost_wait_end(COST_HOST_SWAP,cost_swap);
#ifdef PILOT_D3D_PHOBOS
    pilot_visual_real_present=0;
#endif
    pilot_gpu_call_end("donor Swap",started);
    pilot_gpu_measure_present(result);
#ifdef PILOT_D3D_PHOBOS
    pilot_native_frame_degraded=0;
#endif
    if(boot_handoff && SUCCEEDED(result) && !pilot_visible && visible && !strcmp(visible,"1")) {
        /* Show the prepared title window without stealing focus from the
         * retained boot window. An occluded swap may show it, but cannot retire
         * the boot helper; only an actual S_OK presentation acknowledges it. */
        pilot_window_host_show(&pilot_window_host);pilot_visible=1;
    }
    if(boot_handoff && result==S_OK && pilot_visible) {
        if(!SetEvent(pilot_boot_present_event))
            fprintf(stderr,"[STARTUP] first-present acknowledgement failed: %lu\n",GetLastError());
        CloseHandle(pilot_boot_present_event);pilot_boot_present_event=NULL;
    }
    if(SUCCEEDED(result))pilot_debug_frame();
    int review=pilot_debug_review_present(pilot_review_pump);
    if(review<0)pilot_d3d_backend_stop("native review audio barrier failed");
    if(review>0){pilot_window_host_save(&pilot_window_host);pilot_session_report_stop("window closed",0);ExitProcess(0);}
#ifndef PILOT_D3D_PHOBOS
    uint64_t request=pilot_debug_capture_requested();
    if(request)pilot_debug_capture_complete(request,NULL,0,0,E_NOTIMPL);
#endif
    return result;
}
int32_t pilot_gfx_persist_display(const unsigned char *bgra,uint32_t width,uint32_t height,uint32_t pitch)
{
    if(!pilot_device || !bgra || width!=pilot_gfx_width() || height!=pilot_gfx_height() || pitch<width*4)return E_INVALIDARG;
    unsigned char *copy=malloc((size_t)width*height*4);if(!copy)return E_OUTOFMEMORY;
    for(uint32_t y=0;y<height;++y)memcpy(copy+(size_t)y*width*4,bgra+(size_t)y*pitch,width*4);
    free(pilot_saved_display);pilot_saved_display=copy;pilot_saved_width=width;pilot_saved_height=height;
    return S_OK;
}
int32_t pilot_gfx_surface_ref(unsigned surface,int acquire)
{
    if (surface>=4 || !pilot_surfaces[surface]) return E_INVALIDARG;
    if (acquire) {
        ID3D11Texture2D_AddRef(pilot_surfaces[surface]); ++pilot_surface_refs[surface];
    } else {
        if (!pilot_surface_refs[surface]) return E_INVALIDARG;
        ID3D11Texture2D_Release(pilot_surfaces[surface]); --pilot_surface_refs[surface];
    }
    return (int32_t)pilot_surface_refs[surface];
}
static D3D8VertexBuffer *pilot_vertex(uint32_t handle)
{
    if(!handle || handle>pilot_vertex_capacity || !pilot_vertices[handle-1].object)
        pilot_d3d_backend_stop("unowned native vertex buffer");
    return (D3D8VertexBuffer*)pilot_vertices[handle-1].object;
}
#ifdef PILOT_D3D_PHOBOS
/* These DEFAULT buffers have one existing mutation owner below. Pending HD
 * readers are submitted before changed uploads or destruction; state-only
 * rebinds do not alter resident bytes. Unknown/donor buffers are not borrowed. */
static int pilot_native_vertex_borrowable(unsigned stream,ID3D11Buffer *buffer)
{
    if(stream>=16 || !buffer)return 0;
    uint32_t handle=pilot_bound_vertices[stream];
    if(!handle || handle>pilot_vertex_capacity || !pilot_vertices[handle-1].object)return 0;
    return pilot_donor_vertex((D3D8VertexBuffer*)pilot_vertices[handle-1].object)==buffer;
}
#endif
int32_t pilot_gfx_vertex_create(uint32_t bytes,uint32_t *handle)
{
    if(!pilot_device || !handle || !bytes || bytes>64u*1024*1024) return E_INVALIDARG;
    unsigned slot;
    for(slot=0;slot<pilot_vertex_capacity && pilot_vertices[slot].object;++slot) {}
    if(slot==pilot_vertex_capacity) {
        unsigned old=pilot_vertex_capacity;
        if(old>UINT_MAX/2/sizeof(*pilot_vertices))return E_OUTOFMEMORY;
        unsigned capacity=old?old*2:256;
        struct PilotNativeVertex *next=realloc(pilot_vertices,capacity*sizeof(*next));
        if(!next)return E_OUTOFMEMORY;
        memset(next+old,0,(capacity-old)*sizeof(*next));
        pilot_vertices=next;pilot_vertex_capacity=capacity;
    }
    IDirect3DVertexBuffer8 *object=NULL;
    HRESULT hr=d3d8_CreateVertexBufferImpl(bytes,0,0,&object);
    if(FAILED(hr)) return hr;
    pilot_vertices[slot].object=object; pilot_vertices[slot].uploaded=0;
    pilot_vertices[slot].generation=pilot_resource_new_identity();
    *handle=slot+1; return S_OK;
}
void pilot_gfx_vertex_destroy(uint32_t handle)
{
    pilot_gfx_batch_flush();
    pilot_native_epoch_flush_reason(COST_EPOCH_OTHER);
    D3D8VertexBuffer *vertex=pilot_vertex(handle);
    for(unsigned i=0;i<16;++i)if(pilot_bound_vertices[i]==handle)pilot_d3d_backend_stop("destroying a bound vertex buffer");
    if(vertex->iface.lpVtbl->Release(&vertex->iface)!=0)
        pilot_d3d_backend_stop("native vertex buffer still referenced at destruction");
    pilot_resource_pages_clear(&pilot_vertices[handle-1].mirror);
    memset(&pilot_vertices[handle-1],0,sizeof(pilot_vertices[0]));
}
void pilot_gfx_vertex_bind(unsigned stream,uint32_t handle,uint32_t stride)
{
    if(!pilot_device || stream>=16 || stride>2048)pilot_d3d_backend_stop("invalid native vertex binding");
    ID3D11Buffer *buffer=handle?pilot_donor_vertex(pilot_vertex(handle)):NULL;UINT offset=0;
    if(pilot_gfx_native_operation_owner() && pilot_bound_vertices[stream]==handle &&
       pilot_bound_strides[stream]==(handle?stride:0))return;
    pilot_gfx_batch_flush();
    ID3D11DeviceContext_IASetVertexBuffers(d3d8_GetD3D11Context(),stream,1,&buffer,&stride,&offset);
    pilot_bound_vertices[stream]=handle;
    pilot_bound_strides[stream]=handle?stride:0;
}
void pilot_gfx_vertex_upload(uint32_t handle,const void *data,uint32_t bytes)
{
    D3D8VertexBuffer *vertex=pilot_vertex(handle);
    if(!data || bytes!=vertex->size) pilot_d3d_backend_stop("invalid vertex upload range");
    (void)pilot_gfx_resource_mirror_owner();PILOT_RESOURCE_COUNT(vertex_full_calls,1);
    if(pilot_vertices[handle-1].uploaded && !pilot_vertices[handle-1].refetch){
        PILOT_RESOURCE_COUNT(vertex_full_compares,1);PILOT_RESOURCE_COUNT(vertex_full_compare_bytes,bytes);
        if(!memcmp(vertex->sys_mem,data,bytes))return;
    }
    pilot_resource_pages_invalidate_all(&pilot_vertices[handle-1].mirror);
    pilot_gfx_batch_flush();
    /* A prepared whole writer rotates pinned storage before its native
     * upload. Other donors and unsupported owners retain the old barrier. */
    if(!PILOT_NATIVE_BUFFER_FULL_WRITE_OWNED(pilot_donor_vertex(vertex)))
        pilot_native_epoch_flush_reason(COST_EPOCH_OTHER);
    BYTE *destination=NULL;
    pilot_d3d_require(vertex->iface.lpVtbl->Lock(&vertex->iface,0,bytes,&destination,0),__FILE__,__LINE__);
    memcpy(destination,data,bytes);
    pilot_d3d_require(vertex->iface.lpVtbl->Unlock(&vertex->iface),__FILE__,__LINE__);
    pilot_vertices[handle-1].uploaded=1;pilot_vertices[handle-1].refetch=0;
    PILOT_RESOURCE_COUNT(vertex_full_updates,1);PILOT_RESOURCE_COUNT(vertex_full_bytes,bytes);pilot_cost_add(COST_VERTEX_BYTES,bytes);
    pilot_vertices[handle-1].last_use=pilot_mark_work();
}
static PilotResourceIdentity pilot_vertex_mirror_identity(uint32_t handle,uint32_t bytes)
{
    PilotResourceIdentity identity={pilot_vertices[handle-1].generation,1,0,0,bytes,1,1};
    return identity;
}
static void pilot_vertex_mirror_capture(uint32_t handle,D3D8VertexBuffer *vertex,const void *data,uint32_t offset,uint32_t bytes)
{
    PilotResourceIdentity identity=pilot_vertex_mirror_identity(handle,vertex->size);
    pilot_resource_pages_capture(&pilot_vertices[handle-1].mirror,&identity,data,vertex->sys_mem,vertex->size,offset,bytes);
}
void pilot_gfx_vertex_upload_range(uint32_t handle,const void *data,uint32_t offset,uint32_t bytes)
{
    D3D8VertexBuffer *vertex=pilot_vertex(handle);
    if(!data || !bytes || offset>vertex->size || bytes>vertex->size-offset)
        pilot_d3d_backend_stop("invalid vertex synchronization span");
    int use_owner=pilot_gfx_resource_mirror_owner();PILOT_RESOURCE_COUNT(vertex_range_calls,1);
    /* Startup-only A/B selection. Phobos's HLE vertex bridge submits only
     * draw-consumed vertices; retain our multistream bindings and ownership. */
    static int ranges=-1;
    if(ranges<0) {const char *setting=getenv("XLLE_PILOT_VERTEX_RANGES");ranges=!(setting && !strcmp(setting,"0"));}
    if(!ranges || !pilot_vertices[handle-1].uploaded || pilot_vertices[handle-1].refetch) {
        pilot_gfx_vertex_upload(handle,data,vertex->size);
        if(use_owner)pilot_vertex_mirror_capture(handle,vertex,data,offset,bytes);
        return;
    }
    if(use_owner){
        PilotResourceIdentity identity=pilot_vertex_mirror_identity(handle,vertex->size);
        if(pilot_resource_pages_reusable(&pilot_vertices[handle-1].mirror,&identity,data,vertex->size,offset,bytes))return;
    }
    const BYTE *source=(const BYTE*)data+offset;
    PILOT_RESOURCE_COUNT(vertex_range_compares,1);PILOT_RESOURCE_COUNT(vertex_range_compare_bytes,bytes);
    if(!memcmp(vertex->sys_mem+offset,source,bytes)){
        if(use_owner)pilot_vertex_mirror_capture(handle,vertex,data,offset,bytes);
        return;
    }
    pilot_gfx_batch_flush();
    /* Snapshot a bounded page when batching short buffered draws. Subsequent
     * draws still compare their actual consumed bytes; later inline writes
     * flush older reads before updating the same native storage. */
    if(pilot_strip_batch.allowed && bytes<4096) {
        uint32_t end=offset+bytes;
        offset&=~4095u;
        uint64_t rounded=((uint64_t)end+4095)&~4095ull;
        end=rounded>vertex->size?vertex->size:(uint32_t)rounded;
        bytes=end-offset;source=(const BYTE*)data+offset;
    }
    /* Preserve earlier consumers at the actual changed writer. A pinned
     * DEFAULT version copies untouched GPU bytes once; the original range
     * upload and CPU shadow update below remain unchanged. */
    ID3D11Buffer *native=pilot_donor_vertex(vertex);
    ID3D11Buffer *owned=PILOT_NATIVE_BUFFER_BEFORE_RANGE_WRITE(native,d3d8_GetD3D11Context());
    if(owned)native=owned;else pilot_native_epoch_flush_reason(COST_EPOCH_OTHER);
    pilot_resource_pages_invalidate(&pilot_vertices[handle-1].mirror,offset,bytes);
    ++pilot_strip_batch.stats.vertex_updates;pilot_strip_batch.stats.vertex_bytes+=bytes;
    PILOT_RESOURCE_COUNT(vertex_range_updates,1);PILOT_RESOURCE_COUNT(vertex_range_bytes,bytes);pilot_cost_add(COST_VERTEX_BYTES,bytes);
    D3D11_BOX box={offset,0,0,offset+bytes,1,1};
    ID3D11DeviceContext_UpdateSubresource(d3d8_GetD3D11Context(),
        (ID3D11Resource*)native,0,&box,source,0,0);
    memcpy(vertex->sys_mem+offset,source,bytes);
    pilot_vertices[handle-1].last_use=pilot_mark_work();
    if(use_owner)pilot_vertex_mirror_capture(handle,vertex,data,offset,bytes);
}
int32_t pilot_gfx_vertex_readback(uint32_t handle,void *data,uint32_t capacity)
{
    pilot_gfx_batch_flush();
    D3D8VertexBuffer *vertex=pilot_vertex(handle);
    if(!data || capacity<vertex->size || !pilot_vertices[handle-1].uploaded) return E_INVALIDARG;
    D3D11_BUFFER_DESC desc;
    ID3D11Buffer_GetDesc(pilot_donor_vertex(vertex),&desc);
    desc.Usage=D3D11_USAGE_STAGING; desc.BindFlags=0; desc.MiscFlags=0; desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ID3D11Buffer *staging=NULL;
    HRESULT hr=ID3D11Device_CreateBuffer(d3d8_GetD3D11Device(),&desc,NULL,&staging);
    if(FAILED(hr)) return hr;
    ID3D11DeviceContext *context=d3d8_GetD3D11Context();
    ID3D11DeviceContext_CopyResource(context,(ID3D11Resource*)staging,(ID3D11Resource*)pilot_donor_vertex(vertex));
    D3D11_MAPPED_SUBRESOURCE mapped;
    hr=ID3D11DeviceContext_Map(context,(ID3D11Resource*)staging,0,D3D11_MAP_READ,0,&mapped);
    if(SUCCEEDED(hr)) {
        memcpy(data,mapped.pData,vertex->size);
        ID3D11DeviceContext_Unmap(context,(ID3D11Resource*)staging,0);
    }
    ID3D11Buffer_Release(staging); return hr;
}
static D3D8Texture *pilot_texture(uint32_t handle)
{
    if(!handle || handle>pilot_texture_capacity || !pilot_textures[handle-1].object)
        pilot_d3d_backend_stop("unowned native texture");
    return (D3D8Texture*)pilot_textures[handle-1].object;
}
uint64_t pilot_gfx_resource_serial(unsigned kind,uint32_t handle)
{
    if(!pilot_device)pilot_d3d_backend_stop("completion query before device creation");
    uint64_t serial;
    switch(kind) {
    case PILOT_GFX_DEVICE:serial=pilot_submitted;break;
    case PILOT_GFX_SURFACE:
        if(handle>=4 || !pilot_surfaces[handle])pilot_d3d_backend_stop("unowned surface completion query");
        serial=pilot_surface_use[handle]->serial;break;
    case PILOT_GFX_TEXTURE: {
        pilot_texture(handle);serial=pilot_textures[handle-1].use->serial;
        break;
    }
    case PILOT_GFX_VERTEX:pilot_vertex(handle);serial=pilot_vertices[handle-1].last_use;break;
    default:pilot_d3d_backend_stop("invalid completion resource kind");
    }
    return serial;
}
int pilot_gfx_resource_busy(unsigned kind,uint32_t handle)
{return pilot_serial_busy(pilot_gfx_resource_serial(kind,handle));}
uint32_t pilot_gfx_feedback_mask(void)
{
    uint32_t mask=0;
    for(unsigned stage=0;stage<4;++stage)if(pilot_bound_textures[stage]) {
        ID3D11Texture2D *sample=pilot_donor_texture(pilot_texture(pilot_bound_textures[stage]));
        if(sample==(pilot_color_target?pilot_donor_texture(pilot_texture(pilot_color_target)):pilot_surfaces[0]))mask|=1u<<stage;
        if(pilot_depth_target && sample==(pilot_depth_target==UINT32_MAX?pilot_surfaces[2]:pilot_donor_texture(pilot_texture(pilot_depth_target))))mask|=1u<<(stage+8);
    }
    return mask;
}
static uint32_t pilot_feedback_validate(void)
{
    /* A native-size lookup target may borrow the large default depth surface
     * for a depthless pass. It must not test depth using a different pixel
     * grid. Retained resources after Reset have their own real scale. */
    if(pilot_visual_scaled() && pilot_depth_target &&
       (d3d8_GetRenderStates()[D3DRS_ZENABLE] || d3d8_GetRenderStates()[D3DRS_STENCILENABLE])) {
        ID3D11Texture2D *color=pilot_color_target?pilot_donor_texture(pilot_texture(pilot_color_target)):pilot_surfaces[0];
        ID3D11Texture2D *depth=pilot_depth_target==UINT32_MAX?pilot_default_depth_storage():pilot_donor_texture(pilot_texture(pilot_depth_target));
        D3D11_TEXTURE2D_DESC c,d;ID3D11Texture2D_GetDesc(color,&c);ID3D11Texture2D_GetDesc(depth,&d);
        uint64_t cw=pilot_color_target?pilot_texture(pilot_color_target)->width:pilot_gfx_width();
        uint64_t ch=pilot_color_target?pilot_texture(pilot_color_target)->height:pilot_gfx_height();
        uint64_t dw=pilot_depth_target==UINT32_MAX?pilot_gfx_width():pilot_texture(pilot_depth_target)->width;
        uint64_t dh=pilot_depth_target==UINT32_MAX?pilot_gfx_height():pilot_texture(pilot_depth_target)->height;
        int64_t dx=(int64_t)(c.Width*dw)-(int64_t)(d.Width*cw);
        int64_t dy=(int64_t)(c.Height*dh)-(int64_t)(d.Height*ch);
        if(llabs(dx)>(int64_t)(cw>dw?cw:dw) || llabs(dy)>(int64_t)(ch>dh?ch:dh)) {
            fprintf(stderr,"[D3D RASTER GRIDS] color=%08x guest=%llux%llu host=%ux%u depth=%08x guest=%llux%llu host=%ux%u z=%u stencil=%u\n",
                pilot_color_target,(unsigned long long)cw,(unsigned long long)ch,c.Width,c.Height,
                pilot_depth_target,(unsigned long long)dw,(unsigned long long)dh,d.Width,d.Height,
                d3d8_GetRenderStates()[D3DRS_ZENABLE],d3d8_GetRenderStates()[D3DRS_STENCILENABLE]);
            pilot_d3d_backend_stop("enhanced target and depth use incompatible raster grids");
        }
    }
    uint32_t mask=pilot_gfx_feedback_mask();
    if(mask&0xf00u)pilot_d3d_backend_stop("depth-output feedback is unqualified");
    for(unsigned stage=0;stage<4;++stage)if(mask&(1u<<stage)) {
        D3D8Texture *texture=pilot_texture(pilot_bound_textures[stage]);
        if(texture->levels!=1 || texture->d3d8_format!=0x12)
            pilot_d3d_backend_stop("feedback requires a single-level linear ARGB8 texture");
    }
#ifndef PILOT_D3D_PHOBOS
    if(mask)pilot_d3d_backend_stop("selected donor lacks qualified feedback");
#endif
    return mask;
}
void pilot_gfx_texture_bind(unsigned stage,uint32_t handle)
{
    if(!pilot_device || stage>=4)pilot_d3d_backend_stop("invalid native texture binding");
    D3D8Texture *texture=handle?pilot_texture(handle):NULL;
    /* Binding resets a sampling reinterpretation, even when the allocation
     * identity is unchanged. Preserve that effect before eliding a no-op. */
    uint32_t format=texture?pilot_textures[handle-1].guest_format:0;
    if(pilot_gfx_native_operation_owner() && pilot_bound_textures[stage]==handle &&
       pilot_sampling_formats[stage]==format)return;
    pilot_gfx_batch_flush();
    if(handle && (pilot_donor_texture(texture)==(pilot_color_target?pilot_donor_texture(pilot_texture(pilot_color_target)):pilot_surfaces[0]) ||
        (pilot_depth_target && pilot_donor_texture(texture)==(pilot_depth_target==UINT32_MAX?pilot_surfaces[2]:pilot_donor_texture(pilot_texture(pilot_depth_target)))))) {
        if(getenv("XLLE_PILOT_FEEDBACK_TRACE"))fprintf(stderr,"[GPU OVERLAP] stage=%u texture=%u color=%u depth=%u format=%x levels=%u size=%ux%u\n",
            stage,handle,pilot_color_target,pilot_depth_target,texture->d3d8_format,texture->levels,texture->width,texture->height);
        /* Binding alone performs no sampling; draw submission guards overlap. */
    }
    uint64_t started=pilot_gpu_call_begin();
    pilot_d3d_require(pilot_device->lpVtbl->SetTexture(pilot_device,stage,(IDirect3DBaseTexture8*)texture),__FILE__,__LINE__);
    pilot_gpu_call_end("donor SetTexture",started);
    pilot_bound_textures[stage]=handle;
    pilot_sampling_formats[stage]=texture?pilot_textures[handle-1].guest_format:0;
    pilot_sampling_views_dirty|=1u<<stage;
}
void pilot_gfx_texture_sampling_format(unsigned stage,uint32_t format)
{
    if(!pilot_device || stage>=4 || !pilot_bound_textures[stage])
        pilot_d3d_backend_stop("sampling format requires a bound texture");
    D3D8Texture *texture=pilot_texture(pilot_bound_textures[stage]);
    if(format!=pilot_textures[pilot_bound_textures[stage]-1].guest_format && !(format==0x12 && texture->d3d8_format==0x2e))
        pilot_d3d_backend_stop("unqualified texture sampling reinterpretation");
    if(pilot_sampling_formats[stage]!=format) {
        pilot_gfx_batch_flush();
        pilot_sampling_formats[stage]=format;pilot_sampling_views_dirty|=1u<<stage;
    }
}
DWORD pilot_d3d_texture_sampling_format(UINT stage,DWORD allocation)
{
    return stage<4 && pilot_bound_textures[stage]?pilot_sampling_formats[stage]:allocation;
}
/* Clamping sampler MaxLOD to zero also selects the magnification filter on
 * D3D11. A cached one-level resource view keeps the original LOD0 minification
 * filter independent, using the native GPU sampler and unchanged texture bytes. */
void pilot_d3d_texture_sampling_views(void)
{
    ID3D11DeviceContext *context=d3d8_GetD3D11Context();
    for(unsigned stage=0;stage<4;++stage) {
        uint32_t handle=pilot_bound_textures[stage];
        if(!handle) {pilot_sampling_views[stage]=NULL;continue;}
        D3D8Texture *texture=pilot_texture(handle);
#ifdef PILOT_D3D_PHOBOS
        ID3D11ShaderResourceView *view=(ID3D11ShaderResourceView*)rhi_d3d11_native_view(texture->srv);
#else
        ID3D11ShaderResourceView *view=texture->srv;
#endif
        if(texture->d3d8_format==0x2e && pilot_sampling_formats[stage]==0x12)
            view=pilot_depth_texture_argb(handle,view);
        if(texture->levels>1 && !d3d8_GetTSS(stage)[D3DTSS_MIPFILTER]) {
            ID3D11ShaderResourceView **base=&pilot_textures[handle-1].base_srv;
            if(!*base) {
                D3D11_SHADER_RESOURCE_VIEW_DESC desc;ID3D11ShaderResourceView_GetDesc(view,&desc);
                if(desc.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D)pilot_d3d_backend_stop("LOD0 view requires 2D texture");
                desc.Texture2D.MipLevels=1;
                pilot_d3d_require(ID3D11Device_CreateShaderResourceView(d3d8_GetD3D11Device(),
                    (ID3D11Resource*)pilot_donor_texture(texture),&desc,base),__FILE__,__LINE__);
            }
            view=*base;
        }
        ID3D11ShaderResourceView *replacement=pilot_replacement_view(handle,!d3d8_GetTSS(stage)[D3DTSS_MIPFILTER]);
        if(replacement)view=replacement;
        if((pilot_sampling_views_dirty&(1u<<stage)) || pilot_sampling_views[stage]!=view)
            ID3D11DeviceContext_PSSetShaderResources(context,stage,1,&view);
        pilot_sampling_views[stage]=view;
    }
    pilot_sampling_views_dirty=0;
}
void pilot_gfx_texture_prepare_sample(uint32_t handle,uint32_t level,const void *data,uint32_t bytes,int cpu_exposed)
{
    D3D8Texture *texture=pilot_texture(handle);
    if(level>=texture->levels)pilot_d3d_backend_stop("invalid sampled texture level");
    uint64_t started=pilot_gpu_call_begin();
    if(cpu_exposed || !(pilot_textures[handle-1].uploaded&(1u<<level)))pilot_gfx_texture_upload(handle,level,data,bytes);
    pilot_gpu_call_end("texture upload",started);
}
uint64_t pilot_gfx_texture_cpu_snapshot_revision(uint32_t handle)
{return pilot_gfx_texture_cpu_snapshot_identity(handle,NULL);}
uint64_t pilot_gfx_texture_cpu_snapshot_identity(uint32_t handle,uint64_t *identity)
{
    D3D8Texture *texture=pilot_texture(handle);
    if(identity)*identity=pilot_textures[handle-1].use->identity;
    uint32_t levels=texture->levels;
    if(!levels || levels>=32 || pilot_textures[handle-1].gpu_written ||
       (pilot_textures[handle-1].uploaded&((1u<<levels)-1))!=((1u<<levels)-1))return 0;
    return pilot_textures[handle-1].use->write_serial;
}
static HRESULT pilot_depth_match_color(uint32_t handle,ID3D11Texture2D *color,unsigned width,unsigned height);
int32_t pilot_gfx_targets(uint32_t color,uint32_t depth)
{
    pilot_gfx_batch_flush();
    if(color!=pilot_color_target || depth!=pilot_depth_target)pilot_native_epoch_flush_reason(COST_EPOCH_OTHER);
    if(pilot_initializer.dither && color && !pilot_initializer_format(pilot_texture(color)->d3d8_format))return E_NOTIMPL;
    pilot_sampling_views_dirty=15;
#ifndef PILOT_D3D_PHOBOS
    for(unsigned i=0;i<4;++i)if(pilot_bound_textures[i]) {
        ID3D11Texture2D *sample=pilot_donor_texture(pilot_texture(pilot_bound_textures[i]));
        if(sample==(color?pilot_donor_texture(pilot_texture(color)):pilot_surfaces[0]) ||
           (depth && sample==(depth==UINT32_MAX?pilot_surfaces[2]:pilot_donor_texture(pilot_texture(depth)))))return E_INVALIDARG;
    }
#endif
    uint64_t started=pilot_gpu_call_begin();
    ID3D11RenderTargetView *rtv=d3d8_GetDefaultRTV();
    if(depth==UINT32_MAX && !pilot_default_depth)return E_INVALIDARG;
    ID3D11DepthStencilView *dsv=depth==UINT32_MAX?pilot_default_depth:NULL;
    unsigned width=pilot_gfx_width(),height=pilot_gfx_height();
    if(color){D3D8Texture *t=pilot_texture(color);rtv=pilot_textures[color-1].rtv;if(!rtv)return E_INVALIDARG;width=t->width;height=t->height;}
    if(depth && depth!=UINT32_MAX) {
        D3D8Texture *t=pilot_texture(depth);
        if(!pilot_textures[depth-1].dsv || t->width<width || t->height<height)return E_INVALIDARG;
        HRESULT hr=pilot_depth_match_color(depth,color?pilot_donor_texture(pilot_texture(color)):pilot_surfaces[0],width,height);
        if(FAILED(hr))return hr;
        dsv=pilot_textures[depth-1].dsv;
    }
    if(depth==UINT32_MAX && (width>pilot_gfx_width() || height>pilot_gfx_height()))return E_INVALIDARG;
    if(depth==UINT32_MAX) {
        HRESULT hr=pilot_default_depth_match_color(color?pilot_donor_texture(pilot_texture(color)):pilot_surfaces[0],width,height,&dsv);
        if(FAILED(hr))return hr;
    }
#ifdef PILOT_D3D_PHOBOS
    /* Remove old outputs before restoring their sampled views. Overlapping
     * stages keep their real guest/donor bindings; a draw uses the snapshot. */
    ID3D11DeviceContext_OMSetRenderTargets(d3d8_GetD3D11Context(),0,NULL,NULL);
    pilot_donor_output_images(color?pilot_texture(color)->image:d3d8_GetSceneImage(),
        depth==UINT32_MAX?pilot_default_depth_image():(depth?pilot_texture(depth)->image:NULL),1);
#endif
    ID3D11DeviceContext_OMSetRenderTargets(d3d8_GetD3D11Context(),1,&rtv,dsv);
    pilot_gpu_call_end("targets",started);
    pilot_color_target=color;pilot_depth_target=depth;return S_OK;
}
int32_t pilot_gfx_texture_create(uint32_t width,uint32_t height,uint32_t levels,uint32_t format,uint32_t *handle)
{return pilot_gfx_texture_create_usage(width,height,levels,format,0,handle);}
static int32_t pilot_texture_create_policy(uint32_t width,uint32_t height,uint32_t levels,uint32_t format,uint32_t usage,const uint32_t *depth_size,uint32_t *handle)
{
    if(!pilot_device || !handle) return E_INVALIDARG;
    int yuv=format==0x24 || format==0x25;
#ifndef PILOT_D3D_PHOBOS
    if(yuv)return E_NOTIMPL;
#endif
    if(yuv && (usage || (width&1)))return E_INVALIDARG;
    int linear=format==0x11 || format==0x12 || format==0x1e || format==0x2e || yuv;
    if(!width || !height || width>4096 || height>4096 || (!linear && ((width&(width-1)) || (height&(height-1)))))return E_NOTIMPL;
    if(!levels || levels>13 || (linear && levels!=1) || (format==0x2e?usage!=2:(usage && (usage!=1 || !linear))) ||
       !(linear || (format==0 || (format>=2 && format<=7)) || format==0xc || format==0xe || format==0xf || format==0x28))return E_NOTIMPL;
    unsigned slot;
    for(slot=0;slot<pilot_texture_capacity && pilot_textures[slot].object;++slot) {}
    if(slot==pilot_texture_capacity) {
        if(pilot_texture_capacity>UINT_MAX/2/sizeof(*pilot_textures))return E_OUTOFMEMORY;
        unsigned capacity=pilot_texture_capacity?pilot_texture_capacity*2:256;
        struct PilotNativeTexture *next=realloc(pilot_textures,capacity*sizeof(*next));
        if(!next)return E_OUTOFMEMORY;
        memset(next+pilot_texture_capacity,0,(capacity-pilot_texture_capacity)*sizeof(*next));
        pilot_textures=next;pilot_texture_capacity=capacity;
    }
    IDirect3DTexture8 *object=NULL;
    /* NV2A G8B8 (0x28) samples unsigned (B,G,B,G), including alpha=G.
     * Keep guest layout/format in the bridge; use ordinary BGRA storage on
     * either donor and expand only changed CPU uploads. This is not V8U8.
     * Reference: xemu GL/Vulkan SZ_G8B8 swizzles, Cxbx G8B8 conversion. */
    pilot_depth_allocation_size=depth_size;
    HRESULT hr=d3d8_CreateTextureImpl(width,height,levels,usage,(D3DFORMAT)(format==0x28?6:format),&object);
    pilot_depth_allocation_size=NULL;
    if(FAILED(hr)) return hr;
    ID3D11RenderTargetView *rtv=NULL;
    ID3D11DepthStencilView *dsv=NULL;
    if(usage==1) {
        hr=ID3D11Device_CreateRenderTargetView(d3d8_GetD3D11Device(),(ID3D11Resource*)pilot_donor_texture((D3D8Texture*)object),NULL,&rtv);
        if(FAILED(hr)){object->lpVtbl->Release(object);return hr;}
    }
    if(usage==2) {
        D3D11_DEPTH_STENCIL_VIEW_DESC desc={0};desc.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;desc.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
        hr=ID3D11Device_CreateDepthStencilView(d3d8_GetD3D11Device(),(ID3D11Resource*)pilot_donor_texture((D3D8Texture*)object),&desc,&dsv);
        if(FAILED(hr)){object->lpVtbl->Release(object);return hr;}
    }
    struct PilotImageUse *use=pilot_image_use_create();
    if(!use) {
        if(rtv)ID3D11RenderTargetView_Release(rtv);
        if(dsv)ID3D11DepthStencilView_Release(dsv);
        object->lpVtbl->Release(object);return E_OUTOFMEMORY;
    }
    pilot_textures[slot].use=use;
#ifdef PILOT_D3D_PHOBOS
    if(usage)pilot_native_attach(use,pilot_donor_texture((D3D8Texture*)object),width,height);
#endif
    pilot_textures[slot].rtv=rtv;
    pilot_textures[slot].dsv=dsv;
    pilot_textures[slot].object=object; pilot_textures[slot].uploaded=0;
    pilot_textures[slot].guest_format=format;
    pilot_textures[slot].standalone_depth=depth_size!=NULL;
    pilot_textures[slot].blend_depth_shape=pilot_blend_depth_shape(pilot_donor_texture((D3D8Texture*)object),1);
    pilot_textures[slot].blend_color_shape=pilot_blend_color_shape(pilot_donor_texture((D3D8Texture*)object));
    *handle=slot+1;
    return S_OK;
}
int32_t pilot_gfx_texture_create_usage(uint32_t width,uint32_t height,uint32_t levels,uint32_t format,uint32_t usage,uint32_t *handle)
{return pilot_texture_create_policy(width,height,levels,format,usage,0,handle);}
int32_t pilot_gfx_depth_surface_create(uint32_t width,uint32_t height,uint32_t *handle)
{uint32_t size[]={width,height};return pilot_texture_create_policy(width,height,1,0x2e,2,size,handle);}
#include "graphics_depth_grid_backend.inc"
void pilot_gfx_texture_destroy(uint32_t handle)
{
    pilot_gfx_batch_flush();pilot_native_epoch_flush_reason(COST_EPOCH_OTHER);
    D3D8Texture *texture=pilot_texture(handle);
    if(handle==pilot_color_target || handle==pilot_depth_target)pilot_d3d_backend_stop("destroying a bound target");
    for(unsigned i=0;i<4;++i)if(pilot_bound_textures[i]==handle)pilot_d3d_backend_stop("destroying a sampled texture");
    if(pilot_textures[handle-1].rtv)ID3D11RenderTargetView_Release(pilot_textures[handle-1].rtv);
    if(pilot_textures[handle-1].dsv)ID3D11DepthStencilView_Release(pilot_textures[handle-1].dsv);
    if(pilot_textures[handle-1].base_srv)ID3D11ShaderResourceView_Release(pilot_textures[handle-1].base_srv);
    pilot_replacement_atlas_release(&pilot_textures[handle-1]);
    pilot_depth_texture_destroy(&pilot_textures[handle-1]);
    if(texture->iface.lpVtbl->Release(&texture->iface)!=0)
        pilot_d3d_backend_stop("native texture still referenced at destruction");
    pilot_image_use_release(pilot_textures[handle-1].use);
    memset(&pilot_textures[handle-1],0,sizeof(pilot_textures[0]));
}
int32_t pilot_gfx_texture_alias(unsigned kind,uint32_t source,uint32_t format,uint32_t *handle)
{
#ifdef PILOT_D3D_PHOBOS
    if(!pilot_device || !handle || format!=0x12)return E_NOTIMPL;
    ID3D11Texture2D *native=NULL;RhiImage *image=NULL;struct PilotImageUse *use=NULL;
    if(kind==PILOT_GFX_SURFACE && source<4 && source!=2 && pilot_surfaces[source]){native=pilot_surfaces[source];use=pilot_surface_use[source];}
    else if(kind==PILOT_GFX_TEXTURE){D3D8Texture *t=pilot_texture(source);native=pilot_donor_texture(t);image=t->image;use=pilot_textures[source-1].use;}
    if(!native)return E_INVALIDARG;
    D3D11_TEXTURE2D_DESC desc;ID3D11Texture2D_GetDesc(native,&desc);
    if(desc.MipLevels!=1 || desc.ArraySize!=1 || desc.SampleDesc.Count!=1 || !(desc.BindFlags&D3D11_BIND_SHADER_RESOURCE))return E_NOTIMPL;
    /* Borrow the donor's actual reference-counted RHI storage and sampled view.
     * No GPU/CPU copy and no independent pixel cache: later writes stay visible. */
    image=image?rhi_image_retain(image):rhi_d3d11_wrap_image(native);
    if(!image)return E_OUTOFMEMORY;
    RhiView *view=rhi_view_create(image,RHI_VIEW_SAMPLED,NULL);
    if(!view){rhi_image_destroy(image);return E_FAIL;}
    unsigned logical_width=kind==PILOT_GFX_SURFACE?pilot_presentation.width*(source==0?pilot_presentation_axis(&pilot_presentation):1):pilot_texture(source)->width;
    unsigned logical_height=kind==PILOT_GFX_SURFACE?pilot_presentation.height*(source==0?pilot_presentation_axis(&pilot_presentation):1):pilot_texture(source)->height;
    HRESULT hr=pilot_gfx_texture_create(logical_width,logical_height,1,format,handle);
    if(FAILED(hr)){rhi_view_destroy(view);rhi_image_destroy(image);return hr;}
    D3D8Texture *texture=pilot_texture(*handle);
    rhi_view_destroy(texture->srv);rhi_image_destroy(texture->image);
    texture->image=image;texture->srv=view;
    pilot_image_use_retain(use);pilot_image_use_release(pilot_textures[*handle-1].use);
    pilot_textures[*handle-1].use=use;
    RhiImageDesc info;rhi_image_get_desc(image,&info);texture->host_format=info.format;
    pilot_textures[*handle-1].uploaded=1;pilot_textures[*handle-1].gpu_written=1;
    return S_OK;
#else
    (void)kind;(void)source;(void)format;(void)handle;return E_NOTIMPL;
#endif
}
static int pilot_texture_compare(const void *a,const void *b,size_t bytes)
{
    PILOT_RESOURCE_COUNT(texture_compare_spans,1);PILOT_RESOURCE_COUNT(texture_compare_bytes,bytes);
    return memcmp(a,b,bytes);
}
void pilot_gfx_texture_upload(uint32_t handle,uint32_t level,const void *data,uint32_t bytes)
{
    D3D8Texture *texture=pilot_texture(handle);
    (void)pilot_gfx_resource_mirror_owner();PILOT_RESOURCE_COUNT(texture_upload_calls,1);
    if(level>=texture->levels || !data) pilot_d3d_backend_stop("invalid texture upload level/data");
    UINT width=texture->width>>level,height=texture->height>>level;
    if(!width)width=1; if(!height)height=1;
    UINT rows=d3d8_format_is_compressed(texture->d3d8_format)?(height+3)/4:height;
    int depth=texture->d3d8_format==0x2e;
    int yuv=texture->d3d8_format==0x24 || texture->d3d8_format==0x25;
    int pair=pilot_textures[handle-1].guest_format==0x28;
    int linear=texture->d3d8_format==0x11 || texture->d3d8_format==0x12 || texture->d3d8_format==0x1e || depth || yuv;
    UINT pitch=d3d8_row_pitch(texture->d3d8_format,width),guest_pitch=pair?width*2:(linear?(pitch+63)&~63u:pitch);
    if(bytes!=guest_pitch*rows)
        pilot_d3d_backend_stop("texture upload size does not match subresource");
    if(depth) {
        int changed=!pilot_textures[handle-1].uploaded || pilot_textures[handle-1].gpu_written;
        for(UINT row=0;row<rows && !changed;++row)changed=pilot_texture_compare(texture->sys_mem+row*pitch,(const BYTE*)data+row*guest_pitch,pitch)!=0;
        if(!changed)return;
        pilot_gfx_batch_flush();
        pilot_native_epoch_flush_reason(COST_EPOCH_OTHER);
        /* Xbox Z24S8 stores stencil in the low byte; native D24S8 stores it
         * in the high byte. CPU writes use real staging copies, since D3D11
         * forbids UpdateSubresource on a depth-stencil destination. */
        D3D11_TEXTURE2D_DESC desc;ID3D11Texture2D_GetDesc(pilot_donor_texture(texture),&desc);
        desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        ID3D11Texture2D *staging=NULL;
        pilot_d3d_require(ID3D11Device_CreateTexture2D(d3d8_GetD3D11Device(),&desc,NULL,&staging),__FILE__,__LINE__);
        D3D11_MAPPED_SUBRESOURCE mapped;ID3D11DeviceContext *ctx=d3d8_GetD3D11Context();
        pilot_d3d_require(ID3D11DeviceContext_Map(ctx,(ID3D11Resource*)staging,0,D3D11_MAP_WRITE,0,&mapped),__FILE__,__LINE__);
        for(UINT y=0;y<desc.Height;++y)for(UINT x=0;x<desc.Width;++x) {
            unsigned sx=pilot_visual_sample(x,desc.Width,width),sy=pilot_visual_sample(y,desc.Height,height);
            uint32_t value;memcpy(&value,(const BYTE*)data+(size_t)sy*guest_pitch+sx*4,4);value=(value>>8)|(value<<24);
            memcpy((BYTE*)mapped.pData+y*mapped.RowPitch+x*4,&value,4);
        }
        ID3D11DeviceContext_Unmap(ctx,(ID3D11Resource*)staging,0);
        ID3D11DeviceContext_CopyResource(ctx,(ID3D11Resource*)pilot_donor_texture(texture),(ID3D11Resource*)staging);
        for(UINT row=0;row<rows;++row)memcpy(texture->sys_mem+row*pitch,(const BYTE*)data+row*guest_pitch,pitch);
        ID3D11Texture2D_Release(staging);pilot_textures[handle-1].uploaded=1;pilot_textures[handle-1].gpu_written=0;
#ifdef PILOT_D3D_PHOBOS
        pilot_native_written(pilot_donor_texture(texture),0);
#endif
        PILOT_RESOURCE_COUNT(texture_payload_updates,1);PILOT_RESOURCE_COUNT(texture_payload_bytes,(uint64_t)pitch*rows);pilot_cost_add(COST_TEXTURE_BYTES,(uint64_t)pitch*rows);
        pilot_textures[handle-1].content_serial=pilot_textures[handle-1].use->serial=
            pilot_textures[handle-1].use->write_serial=pilot_mark_work();return;
    }
    D3DLOCKED_RECT lock;
    pilot_d3d_require(texture->iface.lpVtbl->LockRect(&texture->iface,level,&lock,NULL,0),__FILE__,__LINE__);
    int changed=!(pilot_textures[handle-1].uploaded&(1u<<level));
    if(pair) {
        const BYTE *src=data;const BYTE *dst=lock.pBits;
        for(UINT i=0;i<width*height && !changed;++i){
            PILOT_RESOURCE_COUNT(texture_compare_spans,1);PILOT_RESOURCE_COUNT(texture_compare_bytes,2);
            changed=dst[i*4]!=src[i*2] || dst[i*4+1]!=src[i*2+1];
        }
    } else if(texture->d3d8_format==3) {
        const BYTE *src=data;const BYTE *dst=lock.pBits;
        for(UINT i=0;i<width*height && !changed;++i){
            PILOT_RESOURCE_COUNT(texture_compare_spans,1);PILOT_RESOURCE_COUNT(texture_compare_bytes,2);
            changed=dst[i*2]!=src[i*2] || dst[i*2+1]!=(src[i*2+1]|0x80);
        }
    } else if(!changed && pitch==guest_pitch) {
        /* Compressed/swizzled and equally pitched linear levels are contiguous.
         * Compare the identical byte range once rather than calling memcmp for
         * every logical row. Padded guest rows retain their existing row walk. */
        changed=pilot_texture_compare(lock.pBits,data,bytes)!=0;
    } else for(UINT row=0;row<rows && !changed;++row)changed=pilot_texture_compare((BYTE*)lock.pBits+row*pitch,(const BYTE*)data+row*guest_pitch,pitch)!=0;
    if(!changed) {
        texture->locked=FALSE; return; /* No changed CPU work to upload. */
    }
    pilot_gfx_batch_flush();
    pilot_native_epoch_flush_reason(COST_EPOCH_OTHER);
    if(pair) {
        /* Both streams retain the same Morton texel order. The existing
         * donor upload unswizzles the expanded four-byte texels once. */
        const BYTE *src=data;BYTE *dst=lock.pBits;
        for(UINT i=0;i<width*height;++i) {
            dst[i*4]=dst[i*4+2]=src[i*2];
            dst[i*4+1]=dst[i*4+3]=src[i*2+1];
        }
    } else {
        if(pitch==guest_pitch)memcpy(lock.pBits,data,bytes);
        else for(UINT row=0;row<rows;++row)memcpy((BYTE*)lock.pBits+row*pitch,(const BYTE*)data+row*guest_pitch,pitch);
        /* X1R5G5B5 samples opaque even when the CPU's ignored X bit is zero.
         * Native B5G5R5A1 uses that bit as alpha. Only the native upload copy
         * changes; preserve caller bytes and compare with this bit masked in
         * on subsequent uploads so unchanged XRGB does not re-upload. */
        if(texture->d3d8_format==3)for(UINT i=0;i<width*height;++i)
            ((BYTE*)lock.pBits)[i*2+1]|=0x80;
    }
#if defined(PILOT_GPU_MOVIE_UPLOAD) && PILOT_GPU_MOVIE_UPLOAD && defined(PILOT_D3D_PHOBOS)
    if(yuv && pilot_movie_gpu_upload(texture,level,width,height,lock.pBits,pitch)) {
        /* Match the donor UnlockRect publication after our image update. */
        texture->locked=FALSE;texture->dirty=FALSE;
    }
    else
#endif
    pilot_d3d_require(texture->iface.lpVtbl->UnlockRect(&texture->iface,level),__FILE__,__LINE__);
    PILOT_RESOURCE_COUNT(texture_payload_updates,1);PILOT_RESOURCE_COUNT(texture_payload_bytes,(uint64_t)pitch*rows);pilot_cost_add(COST_TEXTURE_BYTES,(uint64_t)pitch*rows);
    if(!level)pilot_replacement_match(handle,data,bytes);
    pilot_textures[handle-1].uploaded|=1u<<level;
    pilot_textures[handle-1].gpu_written=0;
#ifdef PILOT_D3D_PHOBOS
    if(!level)pilot_native_written(pilot_donor_texture(texture),1);
#endif
    pilot_textures[handle-1].content_serial=pilot_textures[handle-1].use->serial=
        pilot_textures[handle-1].use->write_serial=pilot_mark_work();
    if(pilot_event_trace_enabled())fprintf(stderr,"[TEXTURE UPLOAD] native=%u level=%u %ux%u bytes=%u\n",handle,level,width,height,bytes);
    /* Diagnostic readback is opt-in and absent from production upload work. */
    const char *capture=getenv("XLLE_PILOT_TEXTURE_CAPTURE");
    if(capture && *capture) {
        static unsigned sequence;
        UINT capture_bytes=yuv?width*height*4:pitch*rows;
        char path[1024]; unsigned char *pixels=malloc(capture_bytes);
        if(!pixels || snprintf(path,sizeof(path),"%s/texture-%u-level-%u-%u.bin",capture,handle,level,++sequence)>=(int)sizeof(path))
            pilot_d3d_backend_stop("texture capture allocation/path failed");
        pilot_d3d_require(pilot_gfx_texture_readback(handle,level,pixels,capture_bytes),__FILE__,__LINE__);
        FILE *output=fopen(path,"wb");
        uint32_t header[]={0x58544558,1,handle,level,width,height,yuv?0x12u:(uint32_t)texture->d3d8_format,capture_bytes};
        if(!output || fwrite(header,sizeof(header),1,output)!=1 || fwrite(pixels,capture_bytes,1,output)!=1 || fclose(output))
            pilot_d3d_backend_stop("texture capture write failed");
        free(pixels);
    }
}
int32_t pilot_gfx_movie_luma(uint32_t handle,unsigned step,unsigned char *samples,unsigned bytes)
{
    D3D8Texture *t=pilot_texture(handle);
    if(!step || !samples || (t->d3d8_format!=0x24 && t->d3d8_format!=0x25) ||
       !(pilot_textures[handle-1].uploaded&1) || pilot_textures[handle-1].gpu_written)return E_INVALIDARG;
    unsigned columns=(t->width+step-1)/step,rows=(t->height+step-1)/step;
    if(bytes!=(uint64_t)columns*rows)return E_INVALIDARG;
    unsigned pitch=d3d8_row_pitch(t->d3d8_format,t->width),offset=t->d3d8_format==0x25;
    for(unsigned y=0;y<rows;++y)for(unsigned x=0;x<columns;++x) {
        unsigned sx=x*step+step/2,sy=y*step+step/2;
        if(sx>=t->width)sx=t->width-1;if(sy>=t->height)sy=t->height-1;
        samples[y*columns+x]=t->sys_mem[sy*pitch+sx*2+offset];
    }
    return S_OK;
}
int32_t pilot_gfx_texture_clear(uint32_t handle,uint32_t color)
{
    pilot_gfx_batch_flush();
    pilot_native_epoch_flush_reason(COST_EPOCH_OTHER);
    pilot_texture(handle);ID3D11RenderTargetView *rtv=pilot_textures[handle-1].rtv;
    if(!rtv)return E_INVALIDARG;
    float rgba[]={((color>>16)&255)/255.0f,((color>>8)&255)/255.0f,(color&255)/255.0f,(color>>24)/255.0f};
    ID3D11DeviceContext_ClearRenderTargetView(d3d8_GetD3D11Context(),rtv,rgba);
#ifdef PILOT_D3D_PHOBOS
    pilot_native_clear(rtv,NULL,1,color,0,0,NULL);
#endif
    pilot_textures[handle-1].uploaded=1;
    pilot_textures[handle-1].gpu_written=1;
    pilot_textures[handle-1].use->serial=pilot_textures[handle-1].use->write_serial=pilot_mark_work();
    return S_OK;
}
void pilot_gfx_texture_download(uint32_t handle,void *data,uint32_t bytes)
{
    pilot_gfx_batch_flush();
    pilot_native_epoch_flush_reason(COST_EPOCH_OTHER);
    D3D8Texture *texture=pilot_texture(handle);
    if(texture->levels!=1 || !(texture->d3d8_format==0x11 || texture->d3d8_format==0x12 || texture->d3d8_format==0x1e || texture->d3d8_format==0x2e))
        pilot_d3d_backend_stop("unqualified GPU texture download format");
    UINT pitch=d3d8_row_pitch(texture->d3d8_format,texture->width),guest_pitch=(pitch+63)&~63u;
    if(bytes!=guest_pitch*texture->height || !data)pilot_d3d_backend_stop("invalid GPU texture download range");
    if(!pilot_textures[handle-1].uploaded) {
        /* A newly created texture has no GPU-produced contents. Initialize it
         * from its actual guest storage before making it available to readers. */
        pilot_gfx_texture_upload(handle,0,data,bytes);return;
    }
    if(!pilot_textures[handle-1].gpu_written)return;
    pilot_d3d_require(pilot_gfx_texture_readback(handle,0,texture->sys_mem,pitch*texture->height),__FILE__,__LINE__);
    for(UINT row=0;row<texture->height;++row)memcpy((BYTE*)data+row*guest_pitch,texture->sys_mem+row*pitch,pitch);
    pilot_textures[handle-1].gpu_written=0;
}
int32_t pilot_gfx_texture_clear_depth(uint32_t handle,uint32_t flags,float depth,uint32_t stencil)
{
    pilot_gfx_batch_flush();pilot_native_epoch_flush_reason(COST_EPOCH_OTHER);
    pilot_texture(handle);ID3D11DepthStencilView *dsv=pilot_textures[handle-1].dsv;
    if(!dsv || !(flags&3) || (flags&~3u) || !(depth>=0 && depth<=1) || stencil>255)return E_INVALIDARG;
    ID3D11DeviceContext_ClearDepthStencilView(d3d8_GetD3D11Context(),dsv,flags,depth,(UINT8)stencil);
#ifdef PILOT_D3D_PHOBOS
    pilot_native_clear(NULL,dsv,((flags&1)?2:0)|((flags&2)?4:0),0,depth,stencil,NULL);
#endif
    pilot_textures[handle-1].uploaded=1;pilot_textures[handle-1].gpu_written=1;
    pilot_textures[handle-1].content_serial=pilot_textures[handle-1].use->serial=
        pilot_textures[handle-1].use->write_serial=pilot_mark_work();return S_OK;
}
int32_t pilot_gfx_texture_readback(uint32_t handle,uint32_t level,void *data,uint32_t capacity)
{
    pilot_gfx_batch_flush();pilot_native_epoch_flush_reason(COST_EPOCH_OTHER);
    D3D8Texture *texture=pilot_texture(handle);
    if(level>=texture->levels || !data) return E_INVALIDARG;
    UINT width=texture->width>>level,height=texture->height>>level;
    if(!width)width=1; if(!height)height=1;
    UINT pitch=d3d8_row_pitch(texture->d3d8_format,width);
    /* Diagnostic readback exposes the donor's decoded BGRA movie image. Guest
     * YUV bytes remain CPU-owned and unchanged; YUV render targets are excluded. */
    if(texture->d3d8_format==0x24 || texture->d3d8_format==0x25)pitch=width*4;
    UINT rows=d3d8_format_is_compressed(texture->d3d8_format)?(height+3)/4:height;
    if(capacity<pitch*rows || !(pilot_textures[handle-1].uploaded&(1u<<level))) return E_INVALIDARG;
    D3D11_TEXTURE2D_DESC desc;
    ID3D11Texture2D_GetDesc(pilot_donor_texture(texture),&desc);
    /* Retain the complete mip shape: a BC 1x1/2x2 tail cannot be the top
     * level of a standalone BC texture, but is valid inside this chain. */
    desc.BindFlags=0; desc.MiscFlags=0; desc.Usage=D3D11_USAGE_STAGING; desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D *staging=NULL;
    HRESULT hr=ID3D11Device_CreateTexture2D(d3d8_GetD3D11Device(),&desc,NULL,&staging);
    if(FAILED(hr)) return hr;
    ID3D11DeviceContext *context=d3d8_GetD3D11Context();
    ID3D11DeviceContext_CopySubresourceRegion(context,(ID3D11Resource*)staging,level,0,0,0,
        (ID3D11Resource*)pilot_donor_texture(texture),level,NULL);
    D3D11_MAPPED_SUBRESOURCE mapped;
    hr=ID3D11DeviceContext_Map(context,(ID3D11Resource*)staging,level,D3D11_MAP_READ,0,&mapped);
    if(SUCCEEDED(hr)) {
        if(texture->d3d8_format==0) {
            /* Donor upload expands L8 into BGRA so all RGB channels sample
             * luminance. Return its original single byte per texel here. */
            if(desc.Format!=DXGI_FORMAT_B8G8R8A8_UNORM)pilot_d3d_backend_stop("unqualified native luminance storage");
            for(UINT y=0;y<height;++y)for(UINT x=0;x<width;++x)
                ((BYTE*)data)[(size_t)y*pitch+x]=((BYTE*)mapped.pData)[(size_t)y*mapped.RowPitch+x*4];
        } else if(level==0 && (desc.Width!=width || desc.Height!=height)) {
            UINT bpp=d3d8_format_bpp(texture->d3d8_format)/8;
            if((bpp!=2 && bpp!=4) || pitch!=width*bpp || rows!=height)
                pilot_d3d_backend_stop("scaled readback requires an uncompressed color/depth target");
            for(UINT y=0;y<height;++y)for(UINT x=0;x<width;++x) {
                unsigned sx=pilot_visual_sample(x,width,desc.Width),sy=pilot_visual_sample(y,height,desc.Height);
                memcpy((BYTE*)data+(size_t)y*pitch+x*bpp,(BYTE*)mapped.pData+(size_t)sy*mapped.RowPitch+sx*bpp,bpp);
            }
        } else for(UINT row=0;row<rows;++row)memcpy((char*)data+row*pitch,(char*)mapped.pData+row*mapped.RowPitch,pitch);
        if(texture->d3d8_format==0x12 && desc.Format==DXGI_FORMAT_R8G8B8A8_UNORM)
            for(UINT i=0;i<width*height;++i){BYTE *p=(BYTE*)data+i*4,t=p[0];p[0]=p[2];p[2]=t;}
        if(texture->d3d8_format==0x2e)for(UINT i=0;i<width*height;++i) {
            uint32_t value;memcpy(&value,(BYTE*)data+i*4,4);value=(value<<8)|(value>>24);memcpy((BYTE*)data+i*4,&value,4);
        }
        ID3D11DeviceContext_Unmap(context,(ID3D11Resource*)staging,level);
    }
    ID3D11Texture2D_Release(staging);
    return hr;
}
void pilot_gfx_set_state(uint32_t state,uint32_t value)
{
    if (!pilot_device) pilot_d3d_backend_stop("state change before device creation");
    if(state==D3DRS_ALPHABLENDENABLE) {
        pilot_requested_blend=value;
        if(pilot_logic_copy)value=0;
    }
#ifdef PILOT_D3D_PHOBOS
    if(state>=256 || d3d8_GetRenderStates()[state]!=value)pilot_gfx_batch_flush();
    switch(state) {
    case D3DRS_FOGENABLE:case D3DRS_FOGTABLEMODE:case D3DRS_FOGSTART:
    case D3DRS_FOGEND:case D3DRS_FOGDENSITY:case D3DRS_RANGEFOGENABLE:
    case D3DRS_LIGHTING:case D3DRS_SPECULARENABLE:case D3DRS_AMBIENT:
        if(d3d8_GetRenderStates()[state]!=value)++pilot_deferred_revision[0];
        break;
    }
#endif
    pilot_d3d_require(pilot_device->lpVtbl->SetRenderState(pilot_device,(D3DRENDERSTATETYPE)state,value),__FILE__,__LINE__);
}
int pilot_gfx_scalar_current(uint32_t state,uint32_t *value)
{
    if(!pilot_device || !value || (state!=144 && state!=147))return 0;
    DWORD current=0;HRESULT result=pilot_device->lpVtbl->GetRenderState(pilot_device,
        state==144?D3DRS_STENCILENABLE:D3DRS_CULLMODE,&current);
    if(result<0)return 0;*value=current;return 1;
}
int pilot_gfx_logic_op(uint32_t value)
{
    if(value && value!=0x1503)return 0;
    /* Logic COPY writes source color, overriding blending but retaining write
     * masks. Reuse the donor's actual blend-state cache/creation. Keep the
     * requested blend state so disabling logic restores it, including writes
     * made while COPY was enabled. Other bitwise operations are not ignored. */
    pilot_logic_copy=value!=0;
    pilot_gfx_set_state(D3DRS_ALPHABLENDENABLE,pilot_requested_blend);
    return 1;
}
void pilot_gfx_set_texture_state(uint32_t stage,uint32_t state,uint32_t value)
{
    if (!pilot_device) pilot_d3d_backend_stop("texture state before device creation");
#ifdef PILOT_D3D_PHOBOS
    if(stage<4 && state<32 && d3d8_GetTSS(stage)[state]!=value) {
        pilot_gfx_batch_flush();++pilot_deferred_revision[stage+1];
    }
#endif
    pilot_d3d_require(pilot_device->lpVtbl->SetTextureStageState(pilot_device,stage,(D3DTEXTURESTAGESTATETYPE)state,value),__FILE__,__LINE__);
}
int32_t pilot_gfx_draw_up(uint32_t primitive,uint32_t count,const void *data,uint32_t stride,uint32_t fvf)
{
    pilot_gfx_batch_flush();
    if (!pilot_device) return E_FAIL;
    if(pilot_edge_requested)return E_NOTIMPL; /* The internal donor UP path owns its raster setup. */
    if((pilot_initializer.controls || pilot_initializer.dither) &&
       !pilot_gfx_initializer_consumer(0,primitive==4?5:primitive==5?6:0,fvf))return E_NOTIMPL;
    pilot_gfx_shader_fixed_binding();
#ifdef PILOT_D3D_PHOBOS
    pilot_donor_blend_candidate(0);
#endif
    pilot_feedback_validate();
    pilot_d3d_raster_texture_mode(0,NULL);
    pilot_d3d_program_fog_mode(0);
    HRESULT status=pilot_device->lpVtbl->SetVertexShader(pilot_device,fvf);
    if (SUCCEEDED(status)) status=pilot_flat_prepare(primitive==4?5:primitive==5?6:0);
    if (SUCCEEDED(status)) status=pilot_device->lpVtbl->DrawPrimitiveUP(pilot_device,(D3DPRIMITIVETYPE)primitive,count,data,stride);
    ID3D11DeviceContext_GSSetShader(d3d8_GetD3D11Context(),NULL,NULL,0);
    if(SUCCEEDED(status)) {
        pilot_mark_draw();
        if(pilot_color_target){pilot_textures[pilot_color_target-1].uploaded=1;pilot_textures[pilot_color_target-1].gpu_written=1;}
        if(pilot_depth_target && pilot_depth_target!=UINT32_MAX){pilot_textures[pilot_depth_target-1].uploaded=1;pilot_textures[pilot_depth_target-1].gpu_written=1;}
    }
    return status;
}
static uint32_t pilot_fvf_layout(uint32_t fvf,struct PilotVertexElement elements[16],int float_betas)
{
    unsigned textures=(fvf>>8)&15,position=fvf&15;
    unsigned betas=float_betas && position>=6 && position<=12 && !(position&1)?(position-4)/2:0;
    uint32_t forbidden=position==4?0xf030u:betas?0xe020u:0xf020u;
    if((position!=2 && position!=4 && !betas) || (fvf&forbidden) || textures>4) {
        fprintf(stderr,"[D3D FVF] rejected format=%08x\n",fvf);
        pilot_d3d_backend_stop("unqualified FVF: expected XYZ or XYZRHW with admitted normal/colors/coordinates");
    }
    if((fvf>>16)>>(textures*2))pilot_d3d_backend_stop("FVF coordinate size without coordinate");
    struct PilotVertexElement layout[16]={0};
    layout[0]=(struct PilotVertexElement){position==4?0x42:0x32,0,0};
    unsigned extent=position==4?16:12;
    if(betas) {
        layout[1]=(struct PilotVertexElement){(betas<<4)|2,0,extent};extent+=betas*4;
    }
    /* The original FVF decoder uses FLOAT3 normals. Packed CMP normals are
     * a declaration format; the existing typed core supports both. */
    if(fvf&0x10){layout[2]=(struct PilotVertexElement){0x32,0,extent};extent+=12;}
    for(unsigned i=0;i<2;++i)if(fvf&(0x40u<<i)) {
        layout[3+i]=(struct PilotVertexElement){0x40,0,extent};extent+=4;
    }
    for(unsigned i=0;i<textures;++i) {
        unsigned lanes=((((fvf>>(16+i*2))+1)&3)+1);
        layout[9+i]=(struct PilotVertexElement){(lanes<<4)|2,0,extent};extent+=lanes*4;
    }
    if(elements)memcpy(elements,layout,sizeof(layout));
    return extent;
}
uint32_t pilot_gfx_fvf_layout(uint32_t fvf,struct PilotVertexElement elements[16])
{return pilot_fvf_layout(fvf,elements,0);}
/* Explicit original-XDK declaration capability. The checked decoder describes
 * all beta slots as FLOATn and ignores bit1000; desktop LASTBETA_UBYTE4 rules
 * must not reinterpret those bytes. This API does not admit weighted draws. */
uint32_t pilot_gfx_fvf_float_beta_layout(uint32_t fvf,struct PilotVertexElement elements[16])
{return pilot_fvf_layout(fvf,elements,1);}
uint32_t pilot_gfx_fvf_extent(uint32_t fvf){return pilot_gfx_fvf_layout(fvf,NULL);}
int32_t pilot_gfx_fvf_prepare(uint32_t fvf,float screen_x,float screen_y)
{return pilot_gfx_fvf_placement(fvf,screen_x,screen_y,1,0);}
int32_t pilot_gfx_fvf_placement(uint32_t fvf,float screen_x,float screen_y,float x_scale,float x_anchor)
{
    if(!pilot_device)return E_FAIL;
    pilot_gfx_shader_fixed_binding();
    pilot_gfx_fvf_extent(fvf);
    if((fvf&15)!=4)return E_NOTIMPL; /* XYZ uses the transform owner, not screen placement. */
    uint32_t viewport[6];HRESULT hr=pilot_gfx_get_viewport(viewport);if(FAILED(hr))return hr;
    float low,high;memcpy(&low,viewport+4,4);memcpy(&high,viewport+5,4);
    if(!viewport[2] || !viewport[3] || !(high>low))return E_INVALIDARG;
    /* Original pretransformed screen+bias is rounded before four-bit
     * truncation. The VS owns that operation; spare w lanes carry the bias. */
    float scale[]={2.0f/viewport[2],-2.0f/viewport[3],1/(high-low),screen_x};
    float offset[]={-1-viewport[0]*scale[0],1-viewport[1]*scale[1],-low/(high-low),screen_y};
    offset[0]+=(1-x_scale)*x_anchor*scale[0];scale[0]*=x_scale;
    pilot_d3d_program_fog_mode(0);
    pilot_d3d_fvf_prepare(fvf,scale,offset);return S_OK;
}
#include "graphics_blend_backend.inc"
static int32_t pilot_gfx_draw_submit(unsigned primitive,unsigned first,unsigned count,const void *indices,int32_t base)
{
#ifdef PILOT_D3D_PHOBOS
    pilot_donor_blend_candidate(0);
#endif
    if(!pilot_device || !count || (uint64_t)first+count>UINT32_MAX)return E_INVALIDARG;
    if(pilot_initializer.dither && !pilot_initializer_target_format())return E_NOTIMPL;
    /* Every changed native input flushes before mutation. Prepared native
     * inputs survive only a capacity drain, whose temporary index binding is
     * restored. Queries/observations and resource/state changes invalidate
     * preparation. Never reuse a geometry-dependent blend admission. */
    if(pilot_strip_group_reuse() && pilot_strip_batch.prepared &&
       pilot_strip_batch.allowed && (pilot_strip_batch.count || pilot_gfx_native_operation_owner()) && !indices && primitive==6 &&
       !pilot_edge_requested && !pilot_logic_copy && pilot_strip_batch_room(first,count) &&
       (pilot_strip_batch.count || pilot_gfx_native_operation_owner())) {
        pilot_strip_batch_queue(first,count);
        ++pilot_strip_batch.stats.prepared_reuses;
        pilot_mark_draw();
        if(pilot_color_target){pilot_textures[pilot_color_target-1].uploaded=1;pilot_textures[pilot_color_target-1].gpu_written=1;}
        if(pilot_depth_target && pilot_depth_target!=UINT32_MAX){pilot_textures[pilot_depth_target-1].uploaded=1;pilot_textures[pilot_depth_target-1].gpu_written=1;}
        return S_OK;
    }
    uint32_t feedback=pilot_feedback_validate();
    if(pilot_edge_requested && feedback)return E_NOTIMPL;
    const DWORD *batch_states=d3d8_GetRenderStates();
    int blend_candidate=0;
#ifdef PILOT_D3D_PHOBOS
    blend_candidate=!indices && pilot_gfx_blend_candidate_geometry(primitive,first,count);
#endif
    int batchable=pilot_strip_batch.allowed && !indices && primitive==6 &&
        !feedback && !pilot_edge_requested && !pilot_logic_copy && !blend_candidate &&
        batch_states[D3DRS_SHADEMODE]==2 && pilot_strip_batch_room(first,count);
    if(!batchable)pilot_gfx_batch_flush();
    if(batchable && pilot_strip_batch.count) {
        pilot_strip_batch_queue(first,count);
        pilot_mark_draw();
        if(pilot_color_target){pilot_textures[pilot_color_target-1].uploaded=1;pilot_textures[pilot_color_target-1].gpu_written=1;}
        if(pilot_depth_target && pilot_depth_target!=UINT32_MAX){pilot_textures[pilot_depth_target-1].uploaded=1;pilot_textures[pilot_depth_target-1].gpu_written=1;}
        return S_OK;
    }
    D3D11_PRIMITIVE_TOPOLOGY topology;
    if(primitive==1 && !indices && !pilot_edge_requested)topology=D3D11_PRIMITIVE_TOPOLOGY_POINTLIST;
    else if(primitive==5 && count>=3 && count%3==0)topology=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    else if(primitive==6 && count>=3)topology=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
    else if(primitive==7 && count>=3 && count-2<=UINT32_MAX/12 && first<=INT32_MAX)
        topology=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    else if(primitive==8 && count>=4 && !(count%4) && first<=INT32_MAX && count<=UINT32_MAX/6)
        topology=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    else return E_NOTIMPL;
    float scale[4][4];
    for(unsigned stage=0;stage<4;++stage) {
        scale[stage][0]=scale[stage][1]=scale[stage][2]=scale[stage][3]=1;
        if(pilot_bound_textures[stage]) {
            D3D8Texture *texture=pilot_texture(pilot_bound_textures[stage]);
            if(texture->d3d8_format==0x11 || texture->d3d8_format==0x12 || texture->d3d8_format==0x1e || texture->d3d8_format==0x2e ||
               texture->d3d8_format==0x24 || texture->d3d8_format==0x25) {
                scale[stage][0]=1.0f/texture->width;scale[stage][1]=1.0f/texture->height;
            }
        }
    }
#ifdef PILOT_D3D_PHOBOS
    pilot_donor_blend_candidate(blend_candidate);
#endif
    pilot_d3d_raster_texture_mode(1,scale);d3d8_shaders_prepare_pixel();d3d8_states_apply();
    ID3D11DeviceContext *context=d3d8_GetD3D11Context();
    struct PilotPointDraw point_draw={0};
    HRESULT flat_result=primitive==1?pilot_point_prepare(&point_draw):pilot_flat_prepare(primitive);if(FAILED(flat_result)) {
#ifdef PILOT_D3D_PHOBOS
        pilot_donor_blend_candidate(0);
#endif
        return flat_result;
    }
    int flat_quad=primitive==8 && d3d8_GetRenderStates()[D3DRS_SHADEMODE]==1;
    unsigned index_words=0;ID3D11Buffer *index_buffer=NULL;
    if(indices) {
        HRESULT hr=pilot_index_prepare(primitive,indices,count,flat_quad,&index_words,&index_buffer);
        if(FAILED(hr))return hr;
    }
    if(flat_quad)topology=D3D11_PRIMITIVE_TOPOLOGY_LINELIST_ADJ;
    ID3D11DeviceContext_IASetPrimitiveTopology(context,topology);
#ifdef PILOT_D3D_PHOBOS
    uint32_t copied=pilot_donor_feedback_begin();
    if(copied!=feedback)pilot_d3d_backend_stop("feedback copy did not cover bound aliases");
    ID3D11BlendState *saved_blend=NULL;FLOAT saved_factors[4]={0};UINT saved_mask=0;
    int explicit_blend=pilot_donor_blend_active();
    if(pilot_edge_requested && explicit_blend) {
        pilot_donor_blend_candidate(0);return E_NOTIMPL;
    }
    if(explicit_blend) {
        if(copied)pilot_d3d_backend_stop("explicit blend cannot share an aliased sampling draw");
        RhiView *view=pilot_donor_blend_destination();
        ID3D11ShaderResourceView *native=(ID3D11ShaderResourceView*)rhi_d3d11_native_view(view);
        ID3D11DeviceContext_PSSetShaderResources(context,4,1,&native);
        ID3D11DeviceContext_OMGetBlendState(context,&saved_blend,saved_factors,&saved_mask);
        ID3D11DeviceContext_OMSetBlendState(context,NULL,NULL,saved_mask);
    }
#endif
    struct PilotEdgeDraw edge_draw;
    HRESULT edge_result=pilot_edge_begin(&edge_draw);if(FAILED(edge_result)) {
        pilot_point_end(&point_draw);
#ifdef PILOT_D3D_PHOBOS
        pilot_donor_blend_candidate(0);
#endif
        return edge_result;
    }
    if(indices) {
        ID3D11Buffer *previous=NULL;DXGI_FORMAT format;UINT offset;
        ID3D11DeviceContext_IAGetIndexBuffer(context,&previous,&format,&offset);
        ID3D11DeviceContext_IASetIndexBuffer(context,index_buffer,DXGI_FORMAT_R32_UINT,0);
        pilot_native_draw_indexed(index_words,0,base);
        ID3D11DeviceContext_IASetIndexBuffer(context,previous,format,offset);
        if(previous)ID3D11Buffer_Release(previous);
    } else if(batchable) {
        pilot_strip_batch_queue(first,count);
#ifdef PILOT_D3D_PHOBOS
        /* A later strip can qualify as a blend rectangle even if the first
         * did not. Such profiles keep per-draw geometry qualification. */
        pilot_strip_batch.prepared=!pilot_blend_profile();
#endif
    }
    else if(primitive==7)pilot_fan_draw(first,count);
    else if(primitive==8 && !flat_quad)pilot_quad_draw(first,count);
    else pilot_native_draw(count,first);
    pilot_edge_end(&edge_draw);
    pilot_point_end(&point_draw);
#ifdef PILOT_D3D_PHOBOS
    if(explicit_blend) {
        ID3D11ShaderResourceView *none=NULL;
        ID3D11DeviceContext_PSSetShaderResources(context,4,1,&none);
        ID3D11DeviceContext_OMSetBlendState(context,saved_blend,saved_factors,saved_mask);
        if(saved_blend)ID3D11BlendState_Release(saved_blend);
        ++pilot_blend_draws;
    }
    pilot_donor_blend_candidate(0);
    pilot_donor_feedback_end(copied);
#endif
    ID3D11DeviceContext_GSSetShader(context,NULL,NULL,0);
    pilot_mark_draw();
    if(pilot_color_target){pilot_textures[pilot_color_target-1].uploaded=1;pilot_textures[pilot_color_target-1].gpu_written=1;}
    if(pilot_depth_target && pilot_depth_target!=UINT32_MAX){pilot_textures[pilot_depth_target-1].uploaded=1;pilot_textures[pilot_depth_target-1].gpu_written=1;}
    return S_OK;
}
int32_t pilot_gfx_draw_vertices(unsigned primitive,unsigned first,unsigned count)
{return pilot_gfx_draw_submit(primitive,first,count,NULL,0);}
int32_t pilot_gfx_draw_indexed(unsigned primitive,unsigned count,const void *indices,int32_t base)
{return indices?pilot_gfx_draw_submit(primitive,0,count,indices,base):E_INVALIDARG;}
uint32_t pilot_gfx_width(void) { return pilot_guest_width?pilot_guest_width:d3d8_GetBackbufferWidth(); }
int32_t pilot_gfx_draw_memory(unsigned primitive,unsigned count,const void *vertices,unsigned stride)
{
#ifdef PILOT_D3D_PHOBOS
    HRESULT pilot_donor_upload_vertices(const void*,UINT,UINT);
    if(!pilot_device)return E_FAIL;
    if(!vertices || !stride || !count || (uint64_t)count*stride>UINT32_MAX)return E_INVALIDARG;
    if(pilot_blend_transient)return E_INVALIDARG;
    pilot_blend_transient=1;
    pilot_blend_transient_proof=pilot_gfx_shader_blend_rectangle(vertices,count*stride,stride,primitive,count);
    ID3D11DeviceContext *ctx=d3d8_GetD3D11Context();ID3D11Buffer *saved=NULL;UINT old_stride=0,offset=0;
    ID3D11DeviceContext_IAGetVertexBuffers(ctx,0,1,&saved,&old_stride,&offset);
    HRESULT hr=pilot_donor_upload_vertices(vertices,count*stride,stride);
    if(SUCCEEDED(hr))hr=pilot_gfx_draw_vertices(primitive,0,count);
    ID3D11DeviceContext_IASetVertexBuffers(ctx,0,1,&saved,&old_stride,&offset);
    if(saved)ID3D11Buffer_Release(saved);
    pilot_blend_transient=pilot_blend_transient_proof=0;
    pilot_donor_blend_candidate(0);
    return hr;
#else
    (void)primitive;(void)count;(void)vertices;(void)stride;return E_NOTIMPL;
#endif
}
uint32_t pilot_gfx_height(void) { return pilot_guest_height?pilot_guest_height:d3d8_GetBackbufferHeight(); }
int32_t pilot_gfx_readback(unsigned char *rgba,uint32_t capacity)
{
    pilot_gfx_batch_flush();
    return pilot_gfx_surface_readback(pilot_presentation.sample_type==0x2222?1:0,rgba,capacity);
}
int32_t pilot_gfx_surface_readback(unsigned surface,unsigned char *rgba,uint32_t capacity)
{
    pilot_gfx_batch_flush();
    pilot_native_epoch_flush_reason(COST_EPOCH_OTHER);
    if (!pilot_device || !rgba || (surface>=4 || surface==2) || !pilot_surfaces[surface]) return E_INVALIDARG;
    ID3D11Texture2D *back=pilot_surfaces[surface],*staging=NULL;
    ID3D11Texture2D_AddRef(back);
    D3D11_TEXTURE2D_DESC desc; ID3D11Texture2D_GetDesc(back,&desc);
    uint32_t extent[3];if(!pilot_presentation_surface(&pilot_presentation,surface,extent)){ID3D11Texture2D_Release(back);return E_INVALIDARG;}
    unsigned width=extent[0],height=extent[1];
    if (desc.Format!=DXGI_FORMAT_R8G8B8A8_UNORM || capacity<(uint64_t)width*height*4) { ID3D11Texture2D_Release(back); return E_INVALIDARG; }
    desc.Usage=D3D11_USAGE_STAGING; desc.BindFlags=0; desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ; desc.MiscFlags=0;
    HRESULT status=ID3D11Device_CreateTexture2D(d3d8_GetD3D11Device(),&desc,NULL,&staging);
    if (SUCCEEDED(status)) {
        ID3D11DeviceContext_CopyResource(d3d8_GetD3D11Context(),(ID3D11Resource*)staging,(ID3D11Resource*)back);
        D3D11_MAPPED_SUBRESOURCE mapped;
        status=ID3D11DeviceContext_Map(d3d8_GetD3D11Context(),(ID3D11Resource*)staging,0,D3D11_MAP_READ,0,&mapped);
        if (SUCCEEDED(status)) {
            if(width==desc.Width && height==desc.Height) {
                for(UINT y=0;y<height;++y)memcpy(rgba+(size_t)y*width*4,(BYTE*)mapped.pData+(size_t)y*mapped.RowPitch,width*4);
            } else for(UINT y=0;y<height;++y)for(UINT x=0;x<width;++x) {
                unsigned sx=pilot_visual_sample(x,width,desc.Width),sy=pilot_visual_sample(y,height,desc.Height);
                memcpy(rgba+((size_t)y*width+x)*4,(BYTE*)mapped.pData+(size_t)sy*mapped.RowPitch+sx*4,4);
            }
            ID3D11DeviceContext_Unmap(d3d8_GetD3D11Context(),(ID3D11Resource*)staging,0);
        }
        ID3D11Texture2D_Release(staging);
    }
    ID3D11Texture2D_Release(back); return status;
}
int32_t pilot_gfx_reference_raster(struct PilotRasterObservation *out)
{
    if(!out)return E_INVALIDARG;
    memset(out,0,sizeof(*out));if(!pilot_device)return E_FAIL;
    ID3D11DeviceContext *context=d3d8_GetD3D11Context();
    D3D11_VIEWPORT viewport={0};UINT count=1;
    ID3D11DeviceContext_RSGetViewports(context,&count,&viewport);
    if(count==1) {
        out->available|=1;out->viewport[0]=viewport.TopLeftX;out->viewport[1]=viewport.TopLeftY;
        out->viewport[2]=viewport.Width;out->viewport[3]=viewport.Height;
        out->viewport[4]=viewport.MinDepth;out->viewport[5]=viewport.MaxDepth;
    }
    D3D11_RECT rect={0};count=1;ID3D11DeviceContext_RSGetScissorRects(context,&count,&rect);
    if(count==1) {
        out->available|=2;out->scissor[0]=rect.left;out->scissor[1]=rect.top;
        out->scissor[2]=rect.right;out->scissor[3]=rect.bottom;
    }
    ID3D11RasterizerState *raster=NULL;ID3D11DeviceContext_RSGetState(context,&raster);
    if(raster) {
        D3D11_RASTERIZER_DESC desc;ID3D11RasterizerState_GetDesc(raster,&desc);
        out->available|=4;out->scissor_enabled=desc.ScissorEnable!=0;ID3D11RasterizerState_Release(raster);
    }
    ID3D11ShaderResourceView *view=NULL;ID3D11DeviceContext_PSGetShaderResources(context,0,1,&view);
    if(view) {
        ID3D11Resource *resource=NULL;ID3D11ShaderResourceView_GetResource(view,&resource);
        ID3D11ShaderResourceView_Release(view);
        if(resource) {
            ID3D11Texture2D *image=NULL;
            HRESULT result=ID3D11Resource_QueryInterface(resource,&IID_ID3D11Texture2D,(void**)&image);
            ID3D11Resource_Release(resource);
            if(FAILED(result))return result;
            D3D11_TEXTURE2D_DESC desc;ID3D11Texture2D_GetDesc(image,&desc);ID3D11Texture2D_Release(image);
            out->available|=8;out->source_width=desc.Width;out->source_height=desc.Height;
        }
    }
    return S_OK;
}
int32_t pilot_gfx_reference_target_readback(unsigned depth,void *data,uint32_t capacity,uint32_t metadata[3])
{
    pilot_gfx_batch_flush();
    pilot_native_epoch_flush_reason(COST_EPOCH_OTHER);
    if(!pilot_device || depth>1 || !metadata)return E_INVALIDARG;
    memset(metadata,0,3*sizeof(*metadata));
    ID3D11DeviceContext *context=d3d8_GetD3D11Context();
    ID3D11RenderTargetView *color=NULL;ID3D11DepthStencilView *zeta=NULL;
    ID3D11DeviceContext_OMGetRenderTargets(context,1,&color,&zeta);
    ID3D11Resource *resource=NULL;
    if(depth && zeta)ID3D11DepthStencilView_GetResource(zeta,&resource);
    if(!depth && color)ID3D11RenderTargetView_GetResource(color,&resource);
    if(color)ID3D11RenderTargetView_Release(color);if(zeta)ID3D11DepthStencilView_Release(zeta);
    if(!resource)return S_FALSE;
    ID3D11Texture2D *source=NULL,*staging=NULL;
    HRESULT status=ID3D11Resource_QueryInterface(resource,&IID_ID3D11Texture2D,(void**)&source);
    ID3D11Resource_Release(resource);if(FAILED(status))return status;
#ifdef PILOT_D3D_PHOBOS
    struct PilotNativePlane *plane=pilot_native_plane_find((ID3D11Resource*)source);
    if(pilot_native_enabled() && plane && plane->coherent){ID3D11Texture2D_Release(source);source=plane->enhanced;ID3D11Texture2D_AddRef(source);}
#endif
    D3D11_TEXTURE2D_DESC desc;ID3D11Texture2D_GetDesc(source,&desc);
    /* The captured Blinx targets are one 2D image. Reject other views before
     * returning a base-level shape that might describe the wrong subresource. */
    if(desc.MipLevels!=1 || desc.ArraySize!=1 || desc.SampleDesc.Count!=1 ||
        (desc.Format!=DXGI_FORMAT_R8G8B8A8_UNORM && desc.Format!=DXGI_FORMAT_B8G8R8A8_UNORM &&
         desc.Format!=DXGI_FORMAT_R24G8_TYPELESS && desc.Format!=DXGI_FORMAT_D24_UNORM_S8_UINT)) {
        ID3D11Texture2D_Release(source);return E_INVALIDARG;
    }
    metadata[0]=desc.Width;metadata[1]=desc.Height;metadata[2]=desc.Format;
    if(!data && !capacity){ID3D11Texture2D_Release(source);return S_OK;}
    if(!data || capacity<(uint64_t)desc.Width*desc.Height*4) {
        ID3D11Texture2D_Release(source);return E_INVALIDARG;
    }
    desc.Usage=D3D11_USAGE_STAGING;desc.BindFlags=0;desc.MiscFlags=0;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    status=ID3D11Device_CreateTexture2D(d3d8_GetD3D11Device(),&desc,NULL,&staging);
    if(SUCCEEDED(status)) {
        ID3D11DeviceContext_CopySubresourceRegion(context,(ID3D11Resource*)staging,0,0,0,0,(ID3D11Resource*)source,0,NULL);
        D3D11_MAPPED_SUBRESOURCE mapped;
        status=ID3D11DeviceContext_Map(context,(ID3D11Resource*)staging,0,D3D11_MAP_READ,0,&mapped);
        if(SUCCEEDED(status)) {
            for(UINT y=0;y<desc.Height;++y)memcpy((BYTE*)data+y*desc.Width*4,(BYTE*)mapped.pData+y*mapped.RowPitch,desc.Width*4);
            ID3D11DeviceContext_Unmap(context,(ID3D11Resource*)staging,0);
        }
        ID3D11Texture2D_Release(staging);
    }
    ID3D11Texture2D_Release(source);return status;
}

/* Both admitted guest modes are non-multisampled rasters (ordinary or 2x2
 * supersampled). Original SetRenderTarget leaves device bit 0x8000 clear
 * for SSAA, so either requested enable value leaves that raster unchanged.
 * Partial masks and actual guest MSAA formats remain unqualified. */
int pilot_gfx_multisample(unsigned enable,uint32_t mask)
{
    if(!pilot_device || enable>1 || mask!=UINT32_MAX)return 0;
    return pilot_presentation.sample_type==0x11 || pilot_presentation.sample_type==0x2222;
}

/* Only native RGBA8 quantization is admitted. Dither requests remain visible
 * under that explicit approximation policy; no ignored donor enum is used. */
static int pilot_initializer_target_format(void)
{
    return pilot_initializer_format(pilot_color_target?
        pilot_texture(pilot_color_target)->d3d8_format:pilot_default_color_format);
}
static int pilot_initializer_zero_bias(void)
{
    ID3D11DeviceContext *context=d3d8_GetD3D11Context();ID3D11RasterizerState *old=NULL;
    ID3D11DeviceContext_RSGetState(context,&old);
    if(!old)return 1; /* D3D11's actual default has all three coefficients zero. */
    D3D11_RASTERIZER_DESC desc;ID3D11RasterizerState_GetDesc(old,&desc);ID3D11RasterizerState_Release(old);
    if(!desc.DepthBias && desc.DepthBiasClamp==0 && desc.SlopeScaledDepthBias==0)return 1;
    desc.DepthBias=0;desc.DepthBiasClamp=desc.SlopeScaledDepthBias=0;
    ID3D11RasterizerState *zero=NULL;
    HRESULT result=ID3D11Device_CreateRasterizerState(d3d8_GetD3D11Device(),&desc,&zero);
    if(FAILED(result))return 0;
    ID3D11DeviceContext_RSSetState(context,zero);ID3D11RasterizerState_Release(zero);return 1;
}
int pilot_gfx_initializer_admits(uint32_t state,uint32_t value)
{
    if(!pilot_device || !pilot_initializer_value(state,value))return 0;
    if(state==65 && value && !pilot_initializer_target_format())return 0;
    if(state==149 && !pilot_initializer_zero_bias())return 0;
    return 1;
}
int pilot_gfx_initializer_set(uint32_t state,uint32_t value)
{return pilot_gfx_initializer_admits(state,value) && pilot_initializer_observe(&pilot_initializer,state,value);}
int pilot_gfx_vertex_cache_break(int apply)
{
    if(!pilot_device)return 0;
    // Whole native draws have no partially assembled primitive. Discard only
    // source-upload reuse: the next draw snapshots/refetches its vertex bytes.
    // Existing GPU draws retain their ordered D3D11 resources and work.
    if(apply)for(unsigned i=0;i<pilot_vertex_capacity;++i)
        if(pilot_vertices[i].object){
            pilot_vertices[i].refetch=1;
            pilot_resource_pages_invalidate_all(&pilot_vertices[i].mirror);
            PILOT_RESOURCE_COUNT(vertex_refetches,1);
        }
    return 1;
}
int pilot_gfx_command_submit(void)
{
    if(!pilot_device)return 0;
    ID3D11DeviceContext_Flush(d3d8_GetD3D11Context());
    return SUCCEEDED(ID3D11Device_GetDeviceRemovedReason(d3d8_GetD3D11Device()));
}
int pilot_gfx_initializer_snapshot(struct PilotInitializerState *out)
{
    if(!pilot_device || !out)return 0;*out=pilot_initializer;return 1;
}
int pilot_gfx_initializer_consumer(unsigned program,uint32_t primitive,uint32_t fvf)
{
    if(!pilot_device || !pilot_initializer_consumer(program,primitive,fvf))return 0;
    if(program==2 && d3d8_GetRenderStates()[D3DRS_LIGHTING] && !pilot_gfx_lighting_ready())return 0;
    return !pilot_initializer.dither || pilot_initializer_target_format();
}

/* Bounded diagnostic fixture: caller binds the known two-quad scene and
 * opens its native visibility query. No production draw calls this probe. */
int pilot_gfx_native_packet_rollback_probe(void *enhanced,uint32_t capacity,uint32_t physical[2])
{
#ifdef PILOT_D3D_PHOBOS
    if(!pilot_native_enabled() || !pilot_native_prepared_jobs_enabled() || !pilot_native_epoch_enabled())return -1;
#define PACKET_CHECK(c) do { if(!(c)) { fprintf(stderr,"FAIL packet rollback line %d: %s\n",__LINE__,#c); return 1; } } while(0)
    /* Exhaust only the optional admission budget, without allocating
     * a large buffer. A real borrowed VB is followed by a real scratch
     * reservation; the later index reservation must decline. The
     * earlier draw and the next draw must survive in the same packet. */
    ID3D11DeviceContext *context=d3d8_GetD3D11Context();struct PreparedState original={0};
    PACKET_CHECK(pilot_native_epoch_state_capture(&original,context));
    PACKET_CHECK(original.vertices[0] && original.constants[0][0]);
    /* Unused high slots are real API bindings. Capture them in the first
     * packet, clear them, and force an unknown-boundary repair before the
     * second packet so replay must clear through max(old,new) extents. */
    D3D11_TEXTURE2D_DESC texture_desc={0};texture_desc.Width=texture_desc.Height=1;
    texture_desc.MipLevels=texture_desc.ArraySize=1;texture_desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    texture_desc.SampleDesc.Count=1;texture_desc.Usage=D3D11_USAGE_IMMUTABLE;texture_desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    UINT color=0xff123456;D3D11_SUBRESOURCE_DATA initial={&color,4,4};
    ID3D11Texture2D *texture=NULL;ID3D11ShaderResourceView *view=NULL;
    ID3D11SamplerState *sampler=NULL;D3D11_SAMPLER_DESC sampler_desc={0};
    sampler_desc.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;
    sampler_desc.AddressU=sampler_desc.AddressV=sampler_desc.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler_desc.ComparisonFunc=D3D11_COMPARISON_NEVER;sampler_desc.MaxLOD=D3D11_FLOAT32_MAX;sampler_desc.MaxAnisotropy=1;
    PACKET_CHECK(SUCCEEDED(ID3D11Device_CreateTexture2D(d3d8_GetD3D11Device(),&texture_desc,&initial,&texture)));
    PACKET_CHECK(SUCCEEDED(ID3D11Device_CreateShaderResourceView(d3d8_GetD3D11Device(),(ID3D11Resource*)texture,NULL,&view)));
    PACKET_CHECK(SUCCEEDED(ID3D11Device_CreateSamplerState(d3d8_GetD3D11Device(),&sampler_desc,&sampler)));
    ID3D11DeviceContext_IASetVertexBuffers(context,31,1,&original.vertices[0],&original.strides[0],&original.offsets[0]);
    ID3D11DeviceContext_VSSetConstantBuffers(context,13,1,&original.constants[0][0]);
    ID3D11DeviceContext_PSSetShaderResources(context,127,1,&view);
    ID3D11DeviceContext_PSSetSamplers(context,15,1,&sampler);
    PACKET_CHECK(!pilot_gfx_draw_vertices(6,0,4));
    unsigned packet=pilot_native_epoch.recording;PACKET_CHECK(packet);
    struct PilotNativeEpochGroup *pending=&pilot_native_epoch.groups[packet-1];
    unsigned count_before=pending->job_count,draws_before=pilot_native_epoch.draws;
    unsigned bytes_before=pilot_native_epoch.bytes;PACKET_CHECK(count_before && count_before<PILOT_NATIVE_EPOCH_DRAWS);
    const struct PreparedState *first=&pending->jobs[count_before-1].state;
    PACKET_CHECK(first->vertex_count==32 && first->constant_count[0]==14 && first->resource_count[2]==128 && first->sampler_count[2]==16);
    PACKET_CHECK(first->resources[2][127]==view && first->samplers[2][15]==sampler);
    ID3D11Buffer *no_buffer=NULL;ID3D11ShaderResourceView *no_view=NULL;ID3D11SamplerState *no_sampler=NULL;
    UINT zero=0;
    ID3D11DeviceContext_IASetVertexBuffers(context,31,1,&no_buffer,&zero,&zero);
    ID3D11DeviceContext_VSSetConstantBuffers(context,13,1,&no_buffer);
    ID3D11DeviceContext_PSSetShaderResources(context,127,1,&no_view);
    ID3D11DeviceContext_PSSetSamplers(context,15,1,&no_sampler);
    struct PreparedState cleared={0};PACKET_CHECK(pilot_native_epoch_state_capture(&cleared,context));
    PACKET_CHECK(cleared.vertex_count==original.vertex_count && cleared.constant_count[0]==original.constant_count[0]);
    PACKET_CHECK(cleared.resource_count[2]==original.resource_count[2] && cleared.sampler_count[2]==original.sampler_count[2]);
    pilot_native_epoch_state_release(&cleared);
    prepared_state_invalidate(context);
    struct PreparedState saved={0};PACKET_CHECK(pilot_native_epoch_state_capture(&saved,context));
    PACKET_CHECK(saved.vertex_count==original.vertex_count && saved.resource_count[2]==original.resource_count[2]);
    void *registered_vertex=NULL;
    PACKET_CHECK(pilot_native_cb_version_borrow(saved.vertices[0],&registered_vertex));
    pilot_native_cb_version_release(&registered_vertex);
    D3D11_BUFFER_DESC scratch_desc={0};scratch_desc.ByteWidth=16;
    scratch_desc.Usage=D3D11_USAGE_DYNAMIC;scratch_desc.BindFlags=D3D11_BIND_VERTEX_BUFFER;
    scratch_desc.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
    ID3D11Buffer *scratch_vertex=NULL,*scratch_index=NULL;
    PACKET_CHECK(SUCCEEDED(ID3D11Device_CreateBuffer(d3d8_GetD3D11Device(),&scratch_desc,NULL,&scratch_vertex)));
    scratch_desc.Usage=D3D11_USAGE_DEFAULT;scratch_desc.BindFlags=D3D11_BIND_INDEX_BUFFER;scratch_desc.CPUAccessFlags=0;
    PACKET_CHECK(SUCCEEDED(ID3D11Device_CreateBuffer(d3d8_GetD3D11Device(),&scratch_desc,NULL,&scratch_index)));
    UINT extra_stride=4,extra_offset=0;
    ID3D11DeviceContext_IASetVertexBuffers(context,1,1,&scratch_vertex,&extra_stride,&extra_offset);
    ID3D11DeviceContext_IASetIndexBuffer(context,scratch_index,DXGI_FORMAT_R16_UINT,0);
    struct PilotNativeDrawState declined;
    PACKET_CHECK(pilot_native_draw_prepare(&declined,0)==S_OK);
    PACKET_CHECK(pilot_native_epoch.recording==packet && pending->job_count==count_before);
    pilot_native_epoch.bytes=PILOT_NATIVE_EPOCH_BYTES-256;
    PACKET_CHECK(!pilot_native_epoch_record(&declined,3,0,0,1));
    PACKET_CHECK(pilot_native_epoch.recording==packet && pending->job_count==count_before && pilot_native_epoch.draws==draws_before);
    PACKET_CHECK(pilot_native_epoch.bytes==PILOT_NATIVE_EPOCH_BYTES-256 && !pilot_native_epoch.copy_count);
    PACKET_CHECK(pilot_native_epoch.copies[0].source==scratch_vertex && pilot_native_epoch.copies[0].bytes==16);
    struct PreparedState empty={0};struct PilotNativeEpochJob *refused=&pending->jobs[count_before];
    PACKET_CHECK(!memcmp(&refused->state,&empty,sizeof(empty)) && !refused->index_version);
    for(unsigned i=0;i<D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT;++i)PACKET_CHECK(!refused->vertex_versions[i]);
    for(unsigned stage=0;stage<PILOT_NATIVE_EPOCH_STAGES;++stage)
        for(unsigned i=0;i<D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT;++i)PACKET_CHECK(!refused->constant_versions[stage][i]);
    for(struct PilotNativeEpochBuffer *buffer=pilot_native_epoch.buffers;buffer;buffer=buffer->next)
        PACKET_CHECK(buffer->used!=pilot_native_epoch.serial);
    pilot_native_epoch.bytes=bytes_before;
    pilot_native_draw_release(&declined);
    pilot_native_epoch_state_bind(context,&saved);pilot_native_epoch_state_release(&saved);
    ID3D11Buffer_Release(scratch_vertex);ID3D11Buffer_Release(scratch_index);
    PACKET_CHECK(!pilot_gfx_draw_vertices(6,4,4));
    PACKET_CHECK(pilot_native_epoch.recording==packet && pending->job_count==count_before+1);
    PACKET_CHECK(!pending->jobs[count_before].state.vertices[31] && !pending->jobs[count_before].state.constants[0][13]);
    PACKET_CHECK(!pending->jobs[count_before].state.resources[2][127] && !pending->jobs[count_before].state.samplers[2][15]);
    /* Observe the actual changed-range replay before final restoration can
     * hide a missing high-slot clear. This emits no draw or success flags. */
    struct PreparedState native_before_probe={0};
    PACKET_CHECK(pilot_native_epoch_state_capture(&native_before_probe,context));
    pilot_native_epoch_state_bind(context,first);
    pilot_native_epoch_state_bind_changes(context,first,&pending->jobs[count_before].state);
    ID3D11ShaderResourceView *observed_view=NULL;ID3D11SamplerState *observed_sampler=NULL;
    ID3D11Buffer *observed_buffer=NULL;
    context->lpVtbl->PSGetShaderResources(context,127,1,&observed_view);PACKET_CHECK(!observed_view);
    context->lpVtbl->PSGetSamplers(context,15,1,&observed_sampler);PACKET_CHECK(!observed_sampler);
    context->lpVtbl->VSGetConstantBuffers(context,13,1,&observed_buffer);PACKET_CHECK(!observed_buffer);
    context->lpVtbl->IAGetVertexBuffers(context,31,1,&observed_buffer,&zero,&zero);PACKET_CHECK(!observed_buffer);
    pilot_native_epoch_state_bind(context,&native_before_probe);
    pilot_native_epoch_state_release(&native_before_probe);
    PACKET_CHECK(!pilot_gfx_reference_target_readback(0,enhanced,capacity,physical));
    PACKET_CHECK(pilot_native_cb_version_barrier(pilot_native_cb_epoch_barrier));
    pilot_native_epoch_state_release(&original);
    ID3D11ShaderResourceView_Release(view);ID3D11SamplerState_Release(sampler);ID3D11Texture2D_Release(texture);
    fprintf(stderr,"BINDING EXTENTS: VB31 CB13 SRV127 sampler15 bound_cleared=1 raw_resync=1 replay_tail_clear=1\n");
#undef PACKET_CHECK
    return 0;
#else
    (void)enhanced;(void)capacity;(void)physical;return -1;
#endif
}

int pilot_gfx_native_decline_create_probe(uint32_t *handle)
{
#ifdef PILOT_D3D_PHOBOS
    if(!handle || !pilot_native_enabled())return E_INVALIDARG;
    /* Single-threaded renderer fixture: exhaust accounting, not actual VRAM.
     * The real companion factory must decline while canonical creation works. */
    uint64_t admitted=pilot_native_admitted_bytes;pilot_native_admitted_bytes=UINT64_MAX;
    HRESULT result=pilot_gfx_texture_create_usage(pilot_gfx_width(),pilot_gfx_height(),1,0x12,1,handle);
    pilot_native_admitted_bytes=admitted;
    if(SUCCEEDED(result) && pilot_textures[*handle-1].use->native_map)return E_FAIL;
    return result;
#else
    (void)handle;return E_NOTIMPL;
#endif
}
/* Regression fixture for the real private presentation owner. Holding cached
 * view facts and the currently bound backbuffer must not prevent resize. */
int pilot_gfx_native_present_resize_probe(uint32_t render_width,uint32_t render_height)
{
#ifdef PILOT_D3D_PHOBOS
#define PRESENT_CHECK(c) do { if(!(c)) { fprintf(stderr,"FAIL present resize line %d: %s\n",__LINE__,#c); return 1; } } while(0)
    RECT before;PRESENT_CHECK(GetClientRect(pilot_window,&before));
    UINT wanted[2][2]={{997,613},{(UINT)(before.right-before.left),(UINT)(before.bottom-before.top)}};
    /* Capture the resolved image before Present; flip/discard backbuffers do
     * not retain defined pixels after the swap. */
    xbox_D3D8KeepPresented(TRUE);
    for(unsigned pass=0;pass<2;++pass) {
        RhiView *view=rhi_swapchain_view();PRESENT_CHECK(view);
        ID3D11RenderTargetView *native=(ID3D11RenderTargetView*)rhi_d3d11_native_view(view);PRESENT_CHECK(native);
        struct PreparedViewFacts facts;PRESENT_CHECK(prepared_state_view_facts((ID3D11View*)native,2,&facts));
        ID3D11DeviceContext_OMSetRenderTargets(d3d8_GetD3D11Context(),1,&native,NULL);
#ifdef PILOT_DXVK_NATIVE
        SDL_SetWindowSize(pilot_window,(int)wanted[pass][0],(int)wanted[pass][1]);
        SDL_PumpEvents();
#else
        RECT rectangle={0,0,(LONG)wanted[pass][0],(LONG)wanted[pass][1]};
        DWORD style=(DWORD)GetWindowLongPtrW(pilot_window,GWL_STYLE),extended=(DWORD)GetWindowLongPtrW(pilot_window,GWL_EXSTYLE);
        PRESENT_CHECK(AdjustWindowRectEx(&rectangle,style,GetMenu(pilot_window)!=NULL,extended));
        PRESENT_CHECK(SetWindowPos(pilot_window,NULL,0,0,rectangle.right-rectangle.left,rectangle.bottom-rectangle.top,
            SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE));
#endif
        PRESENT_CHECK(!pilot_gfx_present());
        UINT width=0,height=0;uint32_t render[2]={0};
        const unsigned char *pixels=xbox_D3D8Presented(&width,&height);PRESENT_CHECK(pixels);
        PRESENT_CHECK(width==wanted[pass][0] && height==wanted[pass][1]);
        uint64_t bytes=(uint64_t)width*height*4;PRESENT_CHECK(bytes && bytes<=64*1024*1024);
        unsigned nonblack=0;
        for(uint64_t i=0;i<bytes;i+=4)nonblack+=pixels[i] || pixels[i+1] || pixels[i+2];
        PRESENT_CHECK(nonblack>128);
        pilot_gfx_render_size(render);PRESENT_CHECK(render[0]==render_width && render[1]==render_height);
    }
    xbox_D3D8KeepPresented(FALSE);
    fprintf(stderr,"BOUND PRESENT RESIZE: cached_view=1 bound_backbuffer=1 client=997x613 restored=%ux%u enhanced=%ux%u pixels=1\n",
        wanted[1][0],wanted[1][1],render_width,render_height);
#undef PRESENT_CHECK
    return 0;
#else
    (void)render_width;(void)render_height;return -1;
#endif
}
