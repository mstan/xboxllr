/* A loader view never replaces the identity-checked source image. Its owned
 * bytes live for the process, including unload/reload of deferred sections. */
static unsigned char *image_loader_view;
static size_t image_loader_length;
static const unsigned char *image_load_bytes(void)
{return image_loader_view?image_loader_view:image_bytes;}
static size_t image_load_size(void)
{return image_loader_view?image_loader_length:image_size;}
#ifdef PILOT_SECTION_MODS
#include "section_mods.h"
#include "section_mods_hash.inc"
static int section_mod_contains_code(void *context,uint32_t address,uint32_t bytes)
{
    (void)context;
    /* This runs before guest memory/code bounds are published. Inspect the
     * immutable original descriptors, including on older generations. */
    uint32_t base,count,table;
    if(image_size<0x124)return 1;
    memcpy(&base,image_bytes+0x104,4);memcpy(&count,image_bytes+0x11c,4);memcpy(&table,image_bytes+0x120,4);
    if(table<base || count>4096 || (uint64_t)table-base+count*56ull>image_size)return 1;
    for(unsigned i=0;i<count;++i) {
        uint32_t flags,start,size;const unsigned char *s=image_bytes+table-base+i*56;
        memcpy(&flags,s,4);memcpy(&start,s+4,4);memcpy(&size,s+8,4);
        if((flags&4) && start<(uint64_t)address+bytes && (uint64_t)start+size>address)return 1;
    }
    if(package_code_overlaps(address,bytes))return 1;
#ifndef PILOT_MOD_CODE_TABLE
    for(uint64_t at=address;at<(uint64_t)address+bytes;++at)if(recomp_lookup((uint32_t)at))return 1;
#endif
    return 0;
}
static void image_mod_initialize(const char *verified_sha256)
{
    const struct PilotSectionModPlan *plan=pilot_title_section_mods();
    if(!plan)return;
    if(image_loader_view)stop("section mod initialized twice",0);
    const struct PilotSectionModChecks checks={section_mod_hash,section_mod_contains_code,NULL,package_code_supported()};
    const char *error=pilot_section_mods_create(image_bytes,image_size,verified_sha256,plan,
        &checks,&image_loader_view,&image_loader_length);
    if(error)stop(error,0);
    fprintf(stderr,"[SECTION MOD] id=%s count=%u original_sha256=%s loader_bytes=%zu\n",
        plan->id,plan->count,verified_sha256,image_loader_length);
}
#else
static void image_mod_initialize(const char *verified_sha256)
{(void)verified_sha256;}
#endif
