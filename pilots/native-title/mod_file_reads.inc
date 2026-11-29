/* Package overlays are applied after original/cache/resident reads. Cached and
 * pinned bytes therefore stay original, and every returned read is guarded. */
static void package_code_changed(uint32_t address,size_t bytes);
static int media_mod_path(HANDLE file,char out[1024])
{
    WCHAR *names=malloc(65536*sizeof(WCHAR));if(!names)return 0;
    WCHAR *root=names,*name=names+32768;
    DWORD base=GetFinalPathNameByHandleW(media_root,root,32768,FILE_NAME_NORMALIZED);
    DWORD count=GetFinalPathNameByHandleW(file,name,32768,FILE_NAME_NORMALIZED);
    int ok=base && base<32768 && count<32768 && count>=base;
    if(ok) {
        for(DWORD i=0;i<base;++i) {
            WCHAR a=root[i],b=name[i];
            if(a>='A'&&a<='Z')a+='a'-'A';if(b>='A'&&b<='Z')b+='a'-'A';
            if(a!=b){ok=0;break;}
        }
    }
    DWORD start=base;
    if(ok && count>base) {
        if(base && root[base-1]!='\\' && root[base-1]!='/') {
            if(name[start]!='\\'&&name[start]!='/')ok=0;else ++start;
        }
        if(count-start>=1024)ok=0;
    }
    if(ok) {
        for(DWORD i=start;i<count;++i) {
            unsigned c=(unsigned)name[i];
            if(c<32 || c>=127){ok=0;break;}
            if(c=='\\')c='/';else if(c>='A'&&c<='Z')c+='a'-'A';
            out[i-start]=(char)c;
        }
        if(ok)out[count-start]=0;
    }
    free(names);return ok;
}
/* The caller holds the file's IO lock. Explicit guard reads preserve a sync
 * handle's cursor and use a private event for an asynchronous handle. No host
 * file is opened for writing, and guard reads never enter the guest cache. */
static int media_mod_original(void *user,uint64_t offset,void *out,size_t bytes)
{
    struct MediaFile *file=user;
    LARGE_INTEGER saved;IO_STATUS_BLOCK io={0};
    if(!file->asynchronous && media_nt_query(file->host,&io,&saved,sizeof(saved),14))return 0;
    uint64_t alignment=1;
    if(file->nonbuffered) {
        struct {LARGE_INTEGER total,available;ULONG sectors,bytes;} geometry;
        if(media_nt_volume(file->host,&io,&geometry,sizeof(geometry),3))return 0;
        alignment=geometry.bytes;
        if(!alignment || (alignment&(alignment-1)) || alignment>65536)return 0;
    }
    uint64_t first=offset&~(alignment-1),last=(offset+bytes+alignment-1)&~(alignment-1);
    if(last>INT64_MAX || last-first>UINT32_MAX)return 0;
    size_t length=(size_t)(last-first);
    unsigned char *allocation=VirtualAlloc(NULL,length+(size_t)alignment,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
    HANDLE done=CreateEventW(NULL,FALSE,FALSE,NULL);int ok=0;
    if(allocation && done) {
        unsigned char *data=(unsigned char*)(((uintptr_t)allocation+alignment-1)&~(uintptr_t)(alignment-1));
        LARGE_INTEGER at;at.QuadPart=(int64_t)first;
        uint32_t status=(uint32_t)media_nt_read(file->host,done,NULL,NULL,&io,data,(ULONG)length,&at,NULL);
        if(status==0x103u) {
            if(WaitForSingleObject(done,INFINITE)!=WAIT_OBJECT_0)stop("file patch guard completion failed",file->id);
            status=(uint32_t)io.Status;
        }
        if(!status && io.Information>=offset-first+bytes) {
            memcpy(out,data+(size_t)(offset-first),bytes);ok=1;
        }
    }
    if(!file->asynchronous && media_nt_set(file->host,&io,&saved,sizeof(saved),14))
        stop("file patch guard cursor restore failed",file->id);
    if(done && !CloseHandle(done))stop("file patch guard event release failed",file->id);
    if(allocation && !VirtualFree(allocation,0,MEM_RELEASE))stop("file patch guard buffer release failed",file->id);
    return ok;
}
struct MediaModCheck {uint32_t address;int supported;};
static void media_mod_check_range(void *user,size_t offset,size_t bytes)
{
    struct MediaModCheck *check=user;
    if(!package_patch_validate(NULL,"ram",check->address+(uint32_t)offset,bytes))check->supported=0;
}
static int media_mod_apply(struct MediaFile *file,uint64_t offset,void *buffer,size_t bytes,void *guest_buffer)
{
    if(!file->mod_path[0] || !bytes)return 0;
    uintptr_t address=(uintptr_t)guest_buffer,base=(uintptr_t)memory;
    if(address>=base && address-base<UINT64_C(0x100000000) && bytes<=UINT64_C(0x100000000)-(address-base)) {
        struct MediaModCheck check={(uint32_t)(address-base),1};
        if(!pilot_mod_plan_file_changed_ranges(package_plan,file->mod_path,offset,bytes,&check,media_mod_check_range) || !check.supported)
            stop("file code patch cannot execute in this mode",file->id);
    }
    const struct PilotModFileHost host={file,media_mod_original};int changed=0;
    int result=pilot_mod_plan_patch_file(package_plan,file->mod_path,offset,buffer,bytes,&host,&changed);
    if(result!=1) {
        fprintf(stderr,"[MOD PACKAGES] %s\n",pilot_mod_plan_error(package_plan));
        stop(result<0?"file patch rollback failed":"file patch guard transaction failed",file->id);
    }
    return changed;
}
static void media_mod_code_range(void *user,size_t offset,size_t bytes)
{
    package_code_changed(*(uint32_t*)user+(uint32_t)offset,bytes);
}
static void media_mod_guest_changed(struct MediaFile *file,uint64_t offset,void *buffer,size_t bytes)
{
    uintptr_t at=(uintptr_t)buffer,base=(uintptr_t)memory;
    if(at>=base && at-base<UINT64_C(0x100000000) && bytes<=UINT64_C(0x100000000)-(at-base))
    {
        uint32_t address=(uint32_t)(at-base);
        if(!pilot_mod_plan_file_changed_ranges(package_plan,file->mod_path,offset,bytes,&address,media_mod_code_range))
            stop("file patch code visibility failed",file->id);
        unsigned char hash[32];
        if(BCryptHash(BCRYPT_SHA256_ALG_HANDLE,NULL,0,buffer,(ULONG)bytes,hash,32)<0)
            stop("file patch read identity failed",file->id);
        fprintf(stderr,"[MOD FILE] path=%s offset=%llu bytes=%llu guest=%08x sha256=",
            file->mod_path,(unsigned long long)offset,(unsigned long long)bytes,address);
        for(unsigned i=0;i<32;++i)fprintf(stderr,"%02x",hash[i]);
        fputc('\n',stderr);
    }
}
static uint32_t fsc_read(struct MediaFile *file,IO_STATUS_BLOCK *io,void *buffer,unsigned length,
                         LARGE_INTEGER *offset,struct MediaReadProfile *profile)
{
    if(!file->mod_path[0])return fsc_read_original(file,io,buffer,length,offset,profile);
    LARGE_INTEGER start;
    if(offset && offset->QuadPart!=-2)start=*offset;
    else {
        IO_STATUS_BLOCK position={0};uint32_t status=(uint32_t)media_nt_query(file->host,&position,&start,sizeof(start),14);
        if(status)return status;
    }
    uint32_t status=fsc_read_original(file,io,buffer,length,offset,profile);
    if(!status && start.QuadPart>=0 && io->Information &&
       media_mod_apply(file,(uint64_t)start.QuadPart,buffer,(size_t)io->Information,buffer))
        media_mod_guest_changed(file,(uint64_t)start.QuadPart,buffer,(size_t)io->Information);
    return status;
}
