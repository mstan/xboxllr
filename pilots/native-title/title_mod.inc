#include "title_mod.h"
#include <fenv.h>
#if defined(_M_X64) || defined(__x86_64__)
#include <xmmintrin.h>
#endif
static int title_mod_write_image(uint32_t address,const void *data,uint32_t bytes)
{
    /* Native plugins use the same range/protection and patched-code contract
     * as data-only packages. Deferred package writes replay at section load. */
    if(!data || !bytes || !sections || !section_preloads_finalized)return 0;
    int ok=0;
    AcquireSRWLockExclusive(&section_lock);AcquireSRWLockExclusive(&vm_lock);
    struct PilotSection *s=package_image_section(address,bytes);
    if(s && s->refs && package_patch_validate(NULL,"image",address,bytes))ok=package_memory_write(address,data,bytes);
    ReleaseSRWLockExclusive(&vm_lock);ReleaseSRWLockExclusive(&section_lock);
    return ok;
}
#ifdef PILOT_TITLE_MODS
static const struct PilotTitleMod *title_mod;
static int title_mod_access(uint32_t address,void *data,uint32_t bytes,int write)
{
    if(!data || !package_memory_readable(address,bytes))return 0;
    if(!write){memcpy(data,memory+address,bytes);return 1;}
    if(!package_patch_validate(NULL,"ram",address,bytes))return 0;
    AcquireSRWLockExclusive(&section_lock);AcquireSRWLockExclusive(&vm_lock);
    int ok=package_memory_write(address,data,bytes);
    ReleaseSRWLockExclusive(&vm_lock);ReleaseSRWLockExclusive(&section_lock);return ok;
}
static int title_mod_read(uint32_t address,void *data,uint32_t bytes)
{return title_mod_access(address,data,bytes,0);}
static int title_mod_write(uint32_t address,const void *data,uint32_t bytes)
{return title_mod_access(address,(void*)data,bytes,1);}
#include "title_functions.inc"
static void title_mod_initialize(void)
{
    static const struct PilotTitleModHost host={PILOT_TITLE_MOD_ABI,PILOT_XBE_SHA256,
        title_mod_read,title_mod_write,
#ifdef PILOT_D3D_NATIVE
        pilot_gfx_presentation,pilot_gfx_client_size,pilot_gfx_frame_shape,pilot_gfx_visual_mods,pilot_gfx_frame_scope,
#else
        NULL,NULL,NULL,NULL,NULL,
#endif
        title_mod_invoke,
#ifdef PILOT_D3D_NATIVE
        pilot_gfx_radial_blur,
#else
        NULL,
#endif
        media_resident_configure,media_resident_ready,dispatch_monotonic,
        title_mod_write_image};
    title_mod=pilot_title_mod_open(&host);
    if(title_mod && title_mod->abi!=PILOT_TITLE_MOD_ABI)stop("title mod ABI mismatch",0);
#ifndef PILOT_D3D_NATIVE
    if(title_mod && (title_mod->transform || title_mod->draw || title_mod->present))
        stop("selected graphics callbacks require the native renderer",0);
#endif
}
#endif
