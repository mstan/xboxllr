/* Real file-service reads: guards must not alter file cursors, pinned/cache
 * bytes or completion ordering. All files are disposable fixtures in TEMP. */
static void test_package_files(void)
{
    char temp[MAX_PATH],directory[MAX_PATH],path[MAX_PATH],plan_path[MAX_PATH];
    CHECK(GetTempPathA(MAX_PATH,temp) && GetTempFileNameA(temp,"xlp",0,directory));
    CHECK(DeleteFileA(directory) && CreateDirectoryA(directory,NULL));
    unsigned char original[8192];for(unsigned i=0;i<sizeof(original);++i)original[i]=(unsigned char)i;
    sprintf(path,"%s\\default.xbe",directory);FILE *f=fopen(path,"wb");
    CHECK(f && fwrite(original,1,16,f)==16);fclose(f);
    sprintf(path,"%s\\asset.bin",directory);f=fopen(path,"wb");
    CHECK(f && fwrite(original,1,sizeof(original),f)==sizeof(original));fclose(f);
    unsigned char hash[32];char expected[65];
    CHECK(BCryptHash(BCRYPT_SHA256_ALG_HANDLE,NULL,0,original,16,hash,32)>=0);
    for(unsigned i=0;i<32;++i)sprintf(expected+2*i,"%02x",hash[i]);
    media_content_path=directory;CHECK(!media_verify(expected));
    CHECK(!namespace_create("\\??\\D:","\\Device\\CdRom0"));
    sprintf(plan_path,"%s\\files.plan",directory);f=fopen(plan_path,"wb");CHECK(f);
    fprintf(f,"xlle-package-plan 1\ntarget %s\nselection %064x\nfile 61737365742e62696e 0000000000000ffe feff0001 11ff3301\nend\n",expected,1);
    fclose(f);
    package_plan=pilot_mod_plan_open(plan_path,"fixture",expected);
    CHECK(!pilot_mod_plan_error(package_plan)[0] && pilot_mod_plan_apply(package_plan,&package_memory_host)==1);
    const uint32_t out=0x1b000,iosb=0x1b010,info=0x1b020,offset=0x1b060,buffer=0x03000000;
    commit(buffer,8192);CHECK(!package_code_overlaps(buffer,8192));
    uint32_t open[]={out,GENERIC_READ|SYNCHRONIZE,0x1a000,iosb,FILE_SHARE_READ,0x60};
    test_media_name("D:\\ASSET.BIN",0);call_kernel(202,open,6);CHECK(!g_eax);
    uint32_t file=MEM32(out),read[]={file,0,0,0,iosb,buffer,1,offset};MEM64(offset)=4094;
    uint32_t query[]={file,iosb,info,8,14};
    for(unsigned repeat=0;repeat<2;++repeat) {
        call_kernel(219,read,8);CHECK(!g_eax && MEM32(iosb+4)==1 && MEM8(buffer)==0x11);
        call_kernel(211,query,5);CHECK(!g_eax && MEM64(info)==4095);
    }
    read[6]=4;call_kernel(219,read,8);
    CHECK(!g_eax && MEM32(iosb+4)==4 && MEM32(buffer)==0x0133ff11u);
    call_kernel(187,&file,1);CHECK(!g_eax);
    // Both ordinary and nonbuffered asynchronous reads publish patched data
    // before their event. The nonbuffered read splits the four-byte guard.
    uint32_t create_event[]={out+4,0,0,0};call_kernel(189,create_event,4);CHECK(!g_eax);
    uint32_t event=MEM32(out+4),event_status=0;HANDLE retained=event_duplicate(event,&event_status);CHECK(retained&&!event_status);
    for(unsigned nonbuffered=0;nonbuffered<2;++nonbuffered) {
        open[5]=nonbuffered?0x848:0x840;call_kernel(202,open,6);CHECK(!g_eax);file=MEM32(out);
        read[0]=file;read[1]=event;read[6]=nonbuffered?4096:1;MEM64(offset)=nonbuffered?0:4094;
        call_kernel(219,read,8);CHECK(!g_eax || g_eax==0x103u);
        CHECK(WaitForSingleObject(retained,INFINITE)==WAIT_OBJECT_0);
        CHECK(!MEM32(iosb) && MEM32(iosb+4)==read[6] && MEM8(buffer+(nonbuffered?4094:0))==0x11);
        call_kernel(187,&file,1);CHECK(!g_eax);
    }
    CHECK(CloseHandle(retained));call_kernel(187,&event,1);CHECK(!g_eax);
    CHECK(media_resident_configure(1,NULL,0));media_resident_prepare();CHECK(media_resident_ready());
    open[5]=0x60;call_kernel(202,open,6);CHECK(!g_eax);file=MEM32(out);
    CHECK(media_owned(file)->resident!=NULL);
    read[0]=file;read[1]=0;read[6]=4;MEM64(offset)=4094;
    call_kernel(219,read,8);CHECK(!g_eax && MEM32(buffer)==0x0133ff11u);
    call_kernel(187,&file,1);CHECK(!g_eax);
    unsigned char after[8192];f=fopen(path,"rb");CHECK(f&&fread(after,1,sizeof(after),f)==sizeof(after));fclose(f);
    CHECK(!memcmp(original,after,sizeof(original)));
    char actual[65];CHECK(!media_hash(media_identity,actual)&&!strcmp(actual,expected));
    media_resident_close();pilot_mod_plan_destroy(package_plan);package_plan=NULL;
    CHECK(CloseHandle(media_identity)&&CloseHandle(media_root));media_identity=media_root=NULL;media_content_path=NULL;
    CHECK(DeleteFileA(path)&&DeleteFileA(plan_path));sprintf(path,"%s\\default.xbe",directory);
    CHECK(DeleteFileA(path)&&RemoveDirectoryA(directory));
    fprintf(stderr,"PASS: guarded file-package sync/cache/resident/async/nonbuffered reads, split-guard cursor preservation, completed-byte publication and unchanged originals\n");
}
