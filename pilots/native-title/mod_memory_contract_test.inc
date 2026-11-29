static void test_mod_memory(const char *directory)
{
    image_base=0x10000;header_bytes=0x1000;section_table=0x10180;section_count=2;
    free(image_bytes);image_size=0x8000;image_bytes=calloc(1,image_size);CHECK(image_bytes);
    *(uint32_t*)(image_bytes+0x10c)=0x218000;
    uint32_t descriptors[2][14]={
        {0x32,0x220000,0x3000,0x2000,0x3000,0,0,0x10700,0x10702},
        {0x30,0x225000,0x1000,0x5000,0x1000,0,0,0x10704,0x10706}
    };
    memcpy(image_bytes+section_table-image_base,descriptors,sizeof(descriptors));
    memset(image_bytes+0x2000,0x11,0x3000);memset(image_bytes+0x5000,0x22,0x1000);
    memcpy(memory+image_base,image_bytes,header_bytes);commit(0x220000,0x3000);
    memcpy(memory+0x220000,image_bytes+0x2000,0x3000);commit(0x224000,0x1000);sections_initialize();sections_finalize_preloads();
    char path[32768];CHECK(snprintf(path,sizeof(path),"%s/mod-memory.plan",directory)>0);
    FILE *plan=fopen(path,"wb");CHECK(plan);
    fprintf(plan,"xlle-package-plan 1\ntarget %s\nselection %064u\npatch image 00220ff0 ",PILOT_XBE_SHA256,0u);
    for(unsigned i=0;i<48;++i)fprintf(plan,"11");fputc(' ',plan);
    for(unsigned i=0;i<48;++i)fprintf(plan,"33");
    fprintf(plan,"\npatch image 00225001 22 44\npatch ram 00224000 00000000 78563412\nend\n");CHECK(!fclose(plan));
    package_plan=pilot_mod_plan_open(path,PILOT_TITLE_ID,PILOT_XBE_SHA256);CHECK(!pilot_mod_plan_error(package_plan)[0]);
    CHECK(pilot_mod_plan_apply(package_plan,&package_memory_host)==1);
    for(unsigned i=0;i<48;++i)CHECK(MEM8(0x220ff0+i)==0x33);
    CHECK(MEM32(0x224000)==0x12345678 && test_write_faults(0x220fff) && test_write_faults(0x221000));
    CHECK(image_bytes[0x2ff0]==0x11 && image_bytes[0x5001]==0x22);
    CHECK(!section_change(section_table+56,1) && MEM8(0x225001)==0x44 && test_write_faults(0x225001));
    CHECK(!section_change(section_table+56,0));
    CHECK(!section_change(section_table+56,1) && MEM8(0x225001)==0x44 && test_write_faults(0x225001));
    CHECK(!section_change(section_table+56,0));
    pilot_mod_plan_destroy(package_plan);package_plan=NULL;
    fprintf(stderr,"PASS: actual adapter multi-page read-only image/RAM patches, protections, immutable input backing and guarded deferred reload\n");
}
#ifdef PILOT_MOD_CODE_TABLE
static uint32_t test_mod_entry;
static unsigned test_mod_native_calls;
static void test_mod_generated_body(void)
{
    RECOMP_TRACE_ENTER("mod-entry-fixture",test_mod_entry);
    ++test_mod_native_calls;g_eax=1;g_esp+=4;
}
static void test_mod_code(const char *directory,int unavailable)
{
    int strict=unavailable==1;
    test_mod_entry=pilot_mod_functions[0].start;
    CHECK(test_mod_entry>=0x10000 && test_mod_entry<0x1fff0);
    const unsigned char original[]={0xb8,1,0,0,0,0xc3};
    memcpy(memory+test_mod_entry,original,sizeof(original));
    g_xbox_code_lo=test_mod_entry;g_xbox_code_hi=test_mod_entry+sizeof(original);
    CHECK(!_putenv_s("XLLE_PILOT_INTERPRETER",strict?"strict":"bridge"));
    interp_bridge_init();
    if(unavailable==2)CHECK(interp_strict && !package_code_supported());
    /* Blinx's original .data has EXECUTE as well as WRITE. Accurate function
     * metadata must keep ordinary data mods available in strict mode. */
    struct PilotSection data_section={0};data_section.address=0x220000;data_section.size=4096;data_section.flags=7;
    struct PilotSection *saved_sections=sections;unsigned saved_count=section_count;
    sections=&data_section;section_count=1;commit(data_section.address,data_section.size);
    CHECK(package_patch_validate(NULL,"ram",data_section.address,4));
    sections=saved_sections;section_count=saved_count;
    char path[32768];CHECK(snprintf(path,sizeof(path),"%s/mod-code.plan",directory)>0);
    FILE *file=fopen(path,"wb");CHECK(file);
    fprintf(file,"xlle-package-plan 1\ntarget %s\nselection %064u\npatch ram 00220000 00000000 78563412\npatch ram %08x b801000000c3 b878563412c3\nend\n",PILOT_XBE_SHA256,0u,test_mod_entry);
    CHECK(!fclose(file));
    PilotModPlan *plan=pilot_mod_plan_open(path,PILOT_TITLE_ID,PILOT_XBE_SHA256);
    CHECK(!pilot_mod_plan_error(plan)[0]);
    int result=pilot_mod_plan_apply(plan,&package_memory_host);
    if(unavailable) {
        CHECK(result==0 && !MEM32(0x220000) && !memcmp(memory+test_mod_entry,original,sizeof(original)) && !g_pilot_mod_code_active);
        fprintf(stderr,"PASS: unavailable interpretation rejects mixed data/code at apply time with all original bytes and native dispatch retained\n");
    } else {
        CHECK(result==1 && MEM32(0x220000)==0x12345678 && package_code_contains(test_mod_entry));
        g_esp=0x18000;MEM32(g_esp)=0x1ff00;g_eax=0;test_mod_generated_body();
        CHECK(g_eax==0x12345678 && g_esp==0x18004 && !test_mod_native_calls);
        g_esp=0x18000;MEM32(g_esp)=0x1ff00;g_eax=0;recomp_func_t indirect=test_mod_generated_body;indirect();
        CHECK(g_eax==0x12345678 && g_esp==0x18004 && !test_mod_native_calls && package_code_entries==2);
        CHECK(!package_code_contains(pilot_mod_functions[1].start));
        interp_report();fprintf(stderr,"PASS: patched instructions execute in the actual x86 interpreter through direct and indirect compiled entries; unrelated entries remain native\n");
    }
    pilot_mod_plan_destroy(plan);
}
#endif
