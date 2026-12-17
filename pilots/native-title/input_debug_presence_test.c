/* Exercise the actual host boundary with a hot-unplugged SDL device. */
#include "input_host.c"
#include "input_sdl.h"
static int debug_enabled,leased,connected;
static unsigned debug_mask=1,leased_port;
static uint8_t leased_pad[18],physical_pad[18];
static const char fixture_guid[]="030000005e0400008e02000000007200";
int pilot_debug_active(void){return debug_enabled;}
int pilot_debug_connected(unsigned port){return debug_enabled && port<4 && (debug_mask&(1u<<port));}
int pilot_debug_input(uint8_t pad[18])
{if(!debug_enabled || !leased)return 0;memcpy(pad,leased_pad,18);return 1;}
int pilot_debug_input_port(unsigned port,uint8_t pad[18])
{return port==leased_port && pilot_debug_connected(port)?pilot_debug_input(pad):0;}
/* Controller backend double: one standard controller holding B while connected.
 * Selection and the Xbox report come from the real shared-core policy. */
uint32_t pilot_input_sdl_start(void){return ERROR_SUCCESS;}
size_t pilot_input_sdl_devices(ri_device *out,size_t capacity)
{
    if(!connected || !capacity)return 0;
    memset(out,0,sizeof(*out));out->id=7;out->buttons=1u<<1;
    strcpy(out->name,"Fixture controller");strcpy(out->guid,fixture_guid);return 1;
}
int pilot_input_sdl_has_rumble(uint32_t id){return id==7;}
void pilot_input_sdl_rumble(int routed,uint32_t id,uint16_t low,uint16_t high){(void)routed;(void)id;(void)low;(void)high;}
void pilot_input_sdl_shutdown(void){}
#define CHECK(v) do {if(!(v)){fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#v);return 1;}}while(0)
int main(int argc,char **argv)
{
    CHECK(argc==2);CHECK(!_putenv_s("XLLE_PILOT_INPUT",argv[1]));
    CHECK(!_putenv_s("XLLE_PILOT_INPUT_GUID",fixture_guid));
    uint8_t pad[18],caps[18],rumble[4],neutral[18]={0};
    memset(pad,0xcc,18);CHECK(pilot_input_host_state(0,pad)==ERROR_DEVICE_NOT_CONNECTED);
    CHECK(pad[0]==0xcc);debug_enabled=1;
    if(!strcmp(argv[1],"none")) {
        CHECK(pilot_input_host_state(0,pad)==ERROR_DEVICE_NOT_CONNECTED);
        CHECK(pilot_input_host_caps(0,caps,rumble)==ERROR_DEVICE_NOT_CONNECTED);
        puts("PASS explicit absent-controller fixture remains absent");return 0;
    }
    for(unsigned cycle=0;cycle<4;++cycle) {
        CHECK(!pilot_input_host_state(0,pad));CHECK(!memcmp(pad,neutral,18));
        CHECK(!pilot_input_host_caps(0,caps,rumble));
        for(unsigned i=0;i<18;++i)CHECK(caps[i]==(i==1?0:255));
        for(unsigned i=0;i<4;++i)CHECK(!rumble[i]);
        leased_pad[0]=16;leased_pad[2]=255;leased=1;
        CHECK(!pilot_input_host_state(0,pad));CHECK(!memcmp(pad,leased_pad,18));
        CHECK(!pilot_input_host_caps(0,caps,rumble));
        leased=0;CHECK(!pilot_input_host_state(0,pad));CHECK(!memcmp(pad,neutral,18));
        connected=1;physical_pad[3]=255; /* B held by the fixture controller */
        CHECK(!pilot_input_host_state(0,pad));CHECK(!memcmp(pad,physical_pad,18));
        CHECK(!pilot_input_host_caps(0,caps,rumble));CHECK(caps[0]==255&&caps[1]==0&&rumble[0]==255);
        CHECK(!pilot_input_host_rumble(0,120,240));connected=0;
    }
    CHECK(!pilot_input_host_rumble(0,0,0));
    CHECK(pilot_input_host_rumble(0,120,240)==ERROR_NOT_SUPPORTED);
    for(unsigned port=1;port<4;++port) {
        CHECK(pilot_input_host_state(port,pad)==ERROR_DEVICE_NOT_CONNECTED);
        CHECK(pilot_input_host_caps(port,caps,rumble)==ERROR_DEVICE_NOT_CONNECTED);
        CHECK(pilot_input_host_rumble(port,0,0)==ERROR_DEVICE_NOT_CONNECTED);
    }
    debug_mask=3;
    CHECK(!pilot_input_host_state(1,pad));CHECK(!memcmp(pad,neutral,18));
    CHECK(!pilot_input_host_caps(1,caps,rumble));CHECK(!pilot_input_host_rumble(1,0,0));
    leased_port=1;leased=1;leased_pad[3]=255;
    CHECK(!pilot_input_host_state(1,pad));CHECK(!memcmp(pad,leased_pad,18));
    CHECK(!pilot_input_host_state(0,pad));CHECK(!memcmp(pad,neutral,18));
    leased=0;debug_mask=1;CHECK(pilot_input_host_state(1,pad)==ERROR_DEVICE_NOT_CONNECTED);
    debug_enabled=0;
    CHECK(pilot_input_host_state(0,pad)==ERROR_DEVICE_NOT_CONNECTED);
    pilot_input_diagnostic_flush();puts("PASS virtual P1 presence, hotplug, neutral releases and port isolation");return 0;
}
