/* Exercise selected runtime owners against an original image and catalog plan.
 * No generated guest body or renderer needs to execute to validate admission. */
static void test_mod_original_package(char **argv)
{
    uint32_t image_address=(uint32_t)strtoul(argv[4],NULL,0);
    uint32_t image_value=(uint32_t)strtoul(argv[5],NULL,0);
    uint32_t ram_address=(uint32_t)strtoul(argv[6],NULL,0);
    uint32_t ram_value=(uint32_t)strtoul(argv[7],NULL,0);
    CHECK(!_putenv_s("XLLE_PILOT_PACKAGE_PLAN",argv[3]));
    interp_bridge_init();load_image(argv[2]);sections_finalize_preloads();
    package_mod_initialize();
    CHECK(package_plan && MEM32(image_address)==image_value && MEM32(ram_address)==ram_value);
    uint32_t changed=image_value^1u;
    CHECK(title_mod_write_image(image_address,&changed,4) && MEM32(image_address)==changed);
    CHECK(title_mod_write_image(image_address,&image_value,4) && MEM32(image_address)==image_value);
    fprintf(stderr,"PASS: selected mode applies original-image catalog RAM/image plan and compiled image-write host\n");
}
