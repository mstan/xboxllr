#ifdef PILOT_D3D_PHOBOS
/* A thin quad stands .25 unit in front of a larger wall, as a shadow caster's
 * visible face stands in front of its stencil volume cap. World matrices turn
 * and move from frame to frame, near=1 and far=5000. The near face is drawn
 * first; the wall must then lose at every covered pixel. Case 0 faces the
 * camera from far away, where separately rounded clip Z and W swap the order.
 * Case 1 is steep and upscaled, where the original 1/16 pixel step does. */
static int test_fixed_perspective_depth_case(unsigned steep)
{
    struct PilotVisualMods options;pilot_visual_mods_default(&options);
    if(steep)options.internal_height=1440;
    CHECK(pilot_gfx_visual_mods(&options));
    enum { WIDTH=640,HEIGHT=480,PIXELS=WIDTH*HEIGHT,FRAMES=60 };
    static unsigned char near_face[PIXELS*4],both[PIXELS*4];
    uint32_t parameters[17]={WIDTH,HEIGHT,7,1,0x11,1,0,0,1,0x2e,0,60,1};CHECK(!pilot_gfx_create(parameters));
    pilot_gfx_set_state(D3DRS_CULLMODE,D3DCULL_NONE);pilot_gfx_set_state(D3DRS_LIGHTING,0);
    pilot_gfx_set_state(D3DRS_ALPHABLENDENABLE,0);pilot_gfx_set_state(D3DRS_ALPHATESTENABLE,0);
    pilot_gfx_set_state(D3DRS_FOGENABLE,0);pilot_gfx_set_state(D3DRS_STENCILENABLE,0);
    pilot_gfx_set_state(D3DRS_SPECULARENABLE,0);
    for(unsigned stage=0;stage<4;++stage) {
        pilot_gfx_texture_bind(stage,0);
        pilot_gfx_set_texture_state(stage,D3DTSS_COLOROP,stage?D3DTOP_DISABLE:D3DTOP_SELECTARG1);
        pilot_gfx_set_texture_state(stage,D3DTSS_COLORARG1,D3DTA_DIFFUSE);
        pilot_gfx_set_texture_state(stage,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1);
        pilot_gfx_set_texture_state(stage,D3DTSS_ALPHAARG1,D3DTA_DIFFUSE);
    }
    pilot_gfx_pixel_fixed();
    uint32_t viewport[]={0,0,WIDTH,HEIGHT,0,0x3f800000};CHECK(!pilot_gfx_viewport(viewport));
    const float identity[16]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    float projection[16]={1,0,0,0, 0,1.3333333730697632f,0,0, 0,0,.6205468773841858f,.6204227805137634f, 0,0,-.6205468773841858f,0};
    float scale[]={WIDTH*.5f,HEIGHT*-.5f,0,1},offset[]={WIDTH*.5f+.53125f,HEIGHT*.5f+.53125f,WIDTH*.5f,HEIGHT*.5f};
    pilot_gfx_set_state(D3DRS_ZENABLE,1);pilot_gfx_set_state(D3DRS_ZWRITEENABLE,1);pilot_gfx_set_state(D3DRS_ZFUNC,D3DCMP_LESSEQUAL);
    unsigned wrong=0,covered=0,frames=0;
    for(unsigned frame=0;frame<FRAMES;++frame) {
        const float angle=(steep?1.4f:.001f)+frame*.0002f,c=cosf(angle),s=sinf(angle);
        /* Level geometry sits far from its model origin; the world matrix
         * carries it back to the camera, as the original title submits it. */
        const double at[3]={2600.25,-150.5,-1900.75},to[3]={frame*.507-30,-14.559-frame*.031,(steep?2600:1200)-frame*.955};
        const float world[16]={c,0,s,0, 0,1,0,0, -s,0,c,0, (float)(to[0]-at[0]*c+at[2]*s),(float)(to[1]-at[1]),(float)(to[2]-at[0]*s-at[2]*c),1};
        CHECK(!pilot_gfx_transform(0,identity) && !pilot_gfx_transform(1,projection) && !pilot_gfx_transform(6,world));
        struct {float x,y,z;uint32_t color;} quad[2][4];
        for(unsigned layer=0;layer<2;++layer)for(unsigned i=0;i<4;++i) {
            float half=layer?600.f:300.f;
            quad[layer][i].x=(float)at[0]+((i&2)?half:-half);quad[layer][i].y=(float)at[1]+((i&1)?half:-half);
            quad[layer][i].z=(float)at[2]+(layer?.25f:0);quad[layer][i].color=layer?0xffff0000:0xff00ff00;
        }
        CHECK(!pilot_gfx_clear(3,0xff102030,1,0));
        for(unsigned layer=0;layer<2;++layer) {
            CHECK(!pilot_gfx_fixed_window(scale,offset) && !pilot_gfx_fvf_prepare_fixed(0x42));
            CHECK(!pilot_gfx_draw_memory(6,4,quad[layer],sizeof(quad[0][0])));
            CHECK(!pilot_gfx_readback(layer?both:near_face,sizeof(both)));
        }
        unsigned bad=0;
        for(unsigned i=0;i<PIXELS;++i)if(near_face[i*4+1]==255 && !near_face[i*4+2]) {
            ++covered;bad+=memcmp(near_face+i*4,both+i*4,4)!=0;
        }
        wrong+=bad;frames+=bad!=0;
    }
    if(wrong)fprintf(stderr,"[FIXED DEPTH] case=%u wrong=%u of %u pixels, %u of %u frames\n",steep,wrong,covered,frames,(unsigned)FRAMES);
    CHECK(covered>FRAMES*100u && !wrong);
    pilot_gfx_close();
    fprintf(stderr,"PASS fixed perspective depth: .25 unit separation holds %s in %u moving frames (%u pixels)\n",
        steep?"on a steep upscaled surface":"at 1200 units",(unsigned)FRAMES,covered);
    return 0;
}
static int test_fixed_perspective_depth(void)
{
    for(unsigned steep=0;steep<2;++steep)CHECK(!test_fixed_perspective_depth_case(steep));
    return 0;
}
#endif
