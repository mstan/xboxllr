#include "mod_packages.h"
static PilotModPlan *package_plan;
static int package_loading_section;
static struct PilotSection *package_image_section(uint32_t address,size_t bytes)
{
    if(!bytes || bytes>65536 || (uint64_t)address+bytes>UINT64_C(0x100000000))return NULL;
    for(unsigned i=0;i<section_count;++i)if(address>=sections[i].address &&
        (uint64_t)address+bytes<=(uint64_t)sections[i].address+sections[i].size)return &sections[i];
    return NULL;
}
/* Full committed ranges, including read-only pages, are valid mod memory.
 * Check the complete range before changing the first protection or byte. */
static int package_memory_readable(uint32_t address,size_t bytes)
{
    if(!memory || !bytes || bytes>65536 || (uint64_t)address+bytes>UINT64_C(0x100000000))return 0;
    uintptr_t at=(uintptr_t)(memory+address),end=at+bytes;
    while(at<end) {
        MEMORY_BASIC_INFORMATION info;
        if(!VirtualQuery((void*)at,&info,sizeof(info)) || info.State!=MEM_COMMIT ||
           (info.Protect&(PAGE_GUARD|PAGE_NOACCESS)))return 0;
        uintptr_t next=(uintptr_t)info.BaseAddress+info.RegionSize;
        if(next<=at)return 0;at=next;
    }
    return 1;
}
static int package_memory_write(uint32_t address,const void *data,size_t bytes)
{
    if(!data || !package_memory_readable(address,bytes))return 0;
    /* Plugins may write before preload finalization initializes VM services.
     * Portable hosts use this protection path without the commit ledger. */
    vm_ensure();
    uint64_t first=address&~4095u,last=((uint64_t)address+bytes+4095)&~UINT64_C(4095);
    ULONG protections[17];unsigned changed=0;int ok=1;
    for(uint64_t page=first;page<last;page+=4096) {
        PVOID host=memory+page;SIZE_T span=4096;
        if(vm_owner_protect(GetCurrentProcess(),&host,&span,PAGE_READWRITE,&protections[changed])){ok=0;break;}
        ++changed;
    }
    if(ok)memcpy(memory+address,data,bytes);
    while(changed) {
        --changed;PVOID host=memory+first+changed*4096;SIZE_T span=4096;ULONG ignored;
        if(vm_owner_protect(GetCurrentProcess(),&host,&span,protections[changed],&ignored))
            stop("mod memory protection restore failed",address);
    }
    return ok;
}
static int package_patch_validate(void *user,const char *space,uint32_t address,size_t bytes)
{
    (void)user;
    struct PilotSection *section=package_image_section(address,bytes);
    /* This base adds data transactions. The dependent code-dispatch change
     * replaces this capability check before executable patches are exposed. */
    if(section && (section->flags&4))return 0;
    if(!strcmp(space,"image"))return section!=NULL;
    return !strcmp(space,"ram") && package_memory_readable(address,bytes);
}
static int package_patch_read(void *user,const char *space,uint32_t address,void *out,size_t bytes)
{
    (void)user;
    if(!strcmp(space,"image")) {
        struct PilotSection *s=package_image_section(address,bytes);if(!s)return 0;
        if(!s->refs && !package_loading_section) {
            uint32_t offset=address-s->address;
            size_t available=offset<s->bytes?s->bytes-offset:0;if(available>bytes)available=bytes;
            if(available)memcpy(out,image_load_bytes()+s->raw+offset,available);
            memset((unsigned char*)out+available,0,bytes-available);return 1;
        }
    }
    if(!package_memory_readable(address,bytes))return 0;
    memcpy(out,memory+address,bytes);return 1;
}
static int package_patch_write(void *user,const char *space,uint32_t address,const void *data,size_t bytes)
{
    (void)user;
    if(!strcmp(space,"image")) {
        struct PilotSection *s=package_image_section(address,bytes);if(!s)return 0;
        /* Deferred image bytes are activated by the same guarded plan at the
         * loader seam. The original image backing remains immutable. */
        if(!s->refs && !package_loading_section)return 1;
    }
    return package_memory_write(address,data,bytes);
}
static int package_patch_begin(void *user){(void)user;return 1;}
static void package_patch_finish(void *user,int committed){(void)user;(void)committed;}
static const struct PilotModMemoryHost package_memory_host={NULL,package_patch_validate,
    package_patch_read,package_patch_write,package_patch_begin,package_patch_finish};
static void package_mod_section_loaded(uint32_t address,size_t bytes)
{
    if(!package_plan)return;
    package_loading_section=1;
    int result=pilot_mod_plan_reapply_image(package_plan,&package_memory_host,address,bytes);
    package_loading_section=0;
    if(result!=1){fprintf(stderr,"[MOD PACKAGES] %s\n",pilot_mod_plan_error(package_plan));stop("deferred section mod activation failed",address);}
}
static void package_mod_initialize(void)
{
    const char *path=getenv("XLLE_PILOT_PACKAGE_PLAN");if(!path || !*path)return;
    package_plan=pilot_mod_plan_open(path,PILOT_TITLE_ID,PILOT_XBE_SHA256);
    int result=pilot_mod_plan_error(package_plan)[0]?0:pilot_mod_plan_apply(package_plan,&package_memory_host);
    if(result!=1) {
        fprintf(stderr,"[MOD PACKAGES] %s; original game retained\n",pilot_mod_plan_error(package_plan));
        if(result<0)stop("mod package rollback failed",0);
        pilot_mod_plan_destroy(package_plan);package_plan=NULL;
    }
}
