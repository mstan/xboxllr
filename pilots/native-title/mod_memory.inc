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
    if(!data || !bytes || bytes>65536 || (uint64_t)address+bytes>UINT64_C(0x100000000))return 0;
    unsigned permissions;
    if(pilot_commit_owner_permissions(address,(uint32_t)bytes,&permissions) && (permissions&PILOT_MEMORY_DATA_WRITE)) {
        memcpy(memory+address,data,bytes);package_code_memory_changed(address,bytes);return 1;
    }
    if(!package_memory_readable(address,bytes))return 0;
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
    if(ok){memcpy(memory+address,data,bytes);package_code_memory_changed(address,bytes);}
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
    int code=package_code_overlaps(address,bytes);
#ifndef PILOT_MOD_CODE_TABLE
    /* Some original data sections also carry EXECUTE. With recovered function
     * metadata, only translated bytes require interpretation; older inputs
     * must conservatively retain executable-section admission checks. */
    code|=section && (section->flags&4);
#endif
    if(code && !package_code_supported()) {
        fprintf(stderr,"[MOD PACKAGES] code patch requires enabled interpretation and regenerated function/SEH metadata\n");
        return 0;
    }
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
static int package_patch_begin(void *user){(void)user;package_code_begin();return 1;}
static void package_patch_finish(void *user,int committed){(void)user;package_code_finish(committed);}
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
    if(image_loader_view)for(unsigned i=0;i<section_count;++i) {
        const struct PilotSection *s=&sections[i];
        if(!package_code_overlaps(s->address,s->size))continue;
        size_t descriptor=section_table-image_base+i*56;uint32_t original_address,original_raw,original_bytes;
        memcpy(&original_address,image_bytes+descriptor+4,4);memcpy(&original_raw,image_bytes+descriptor+12,4);
        memcpy(&original_bytes,image_bytes+descriptor+16,4);
        if(s->address!=original_address || (uint64_t)original_raw+original_bytes>image_size)
            stop("code section replacement changed original address ownership",s->address);
        for(uint32_t at=0;at<s->size;) {
            unsigned char before=at<original_bytes?image_bytes[original_raw+at]:0;
            unsigned char after=at<s->bytes?image_loader_view[s->raw+at]:0;
            if(before==after){++at;continue;}
            uint32_t first=at++;
            while(at<s->size) {
                before=at<original_bytes?image_bytes[original_raw+at]:0;
                after=at<s->bytes?image_loader_view[s->raw+at]:0;
                if(before==after)break;++at;
            }
            package_code_changed(s->address+first,at-first);
        }
    }
    const char *path=getenv("XLLE_PILOT_PACKAGE_PLAN");if(!path || !*path)return;
    package_plan=pilot_mod_plan_open(path,PILOT_TITLE_ID,PILOT_XBE_SHA256);
#ifdef PILOT_FILES_LLE
    if(!pilot_mod_plan_error(package_plan)[0] && pilot_mod_plan_has_file_patches(package_plan)) {
        fprintf(stderr,"[MOD PACKAGES] This file-service mode cannot apply content patches; this patch plan was not applied\n");
        pilot_mod_plan_destroy(package_plan);package_plan=NULL;return;
    }
#endif
    int result=pilot_mod_plan_error(package_plan)[0]?0:pilot_mod_plan_apply(package_plan,&package_memory_host);
    if(result!=1) {
        fprintf(stderr,"[MOD PACKAGES] %s; original game retained\n",pilot_mod_plan_error(package_plan));
        if(result<0)stop("mod package rollback failed",0);
        pilot_mod_plan_destroy(package_plan);package_plan=NULL;
    }
    else if(!pilot_mod_plan_has_operations(package_plan)) {
        pilot_mod_plan_destroy(package_plan);package_plan=NULL;
    }
}
