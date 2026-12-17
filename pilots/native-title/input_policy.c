/* Xbox adapter over the pinned recomp-input-core. The core owns controller
 * selection, reconnect identity, bindings and held-state policy; this file owns
 * only the Xbox gamepad payload and the existing launcher selection modes. */
#include "input_policy.h"
#include "input_sdl.h"
#include <windows.h>
#include <recomp_input.h>
#include <stdio.h>
#include <string.h>

/* One logical action per Xbox control. Digital bits, analog buttons and
 * triggers are one action each; each stick axis is a negative/positive pair. */
enum {
    ACT_UP,ACT_DOWN,ACT_LEFT,ACT_RIGHT,ACT_START,ACT_BACK,ACT_LTHUMB,ACT_RTHUMB,
    ACT_A,ACT_B,ACT_X,ACT_Y,ACT_BLACK,ACT_WHITE,ACT_LTRIGGER,ACT_RTRIGGER,
    ACT_LX_NEG,ACT_LX_POS,ACT_LY_NEG,ACT_LY_POS,ACT_RX_NEG,ACT_RX_POS,ACT_RY_NEG,ACT_RY_POS,
    ACT_COUNT
};
_Static_assert(ACT_COUNT<=RI_MAX_ACTIONS,"Xbox actions exceed the shared action mask");
/* SDL standard game-controller indices (the core's binding vocabulary). */
enum {SDL_A,SDL_B,SDL_X,SDL_Y,SDL_BACK,SDL_GUIDE,SDL_START,SDL_LSTICK,SDL_RSTICK,
      SDL_LSHOULDER,SDL_RSHOULDER,SDL_DPAD_UP,SDL_DPAD_DOWN,SDL_DPAD_LEFT,SDL_DPAD_RIGHT};
enum {SDL_LEFTX,SDL_LEFTY,SDL_RIGHTX,SDL_RIGHTY,SDL_TRIGGERLEFT,SDL_TRIGGERRIGHT};
/* Default controller bindings: the previous fixed SDL mapping. SDL's
 * down-positive Y axes become Xbox up-positive through the axis pairs. */
static const uint32_t default_pad[ACT_COUNT]={
    RI_BUTTON(SDL_DPAD_UP),RI_BUTTON(SDL_DPAD_DOWN),RI_BUTTON(SDL_DPAD_LEFT),RI_BUTTON(SDL_DPAD_RIGHT),
    RI_BUTTON(SDL_START),RI_BUTTON(SDL_BACK),RI_BUTTON(SDL_LSTICK),RI_BUTTON(SDL_RSTICK),
    RI_BUTTON(SDL_A),RI_BUTTON(SDL_B),RI_BUTTON(SDL_X),RI_BUTTON(SDL_Y),
    RI_BUTTON(SDL_LSHOULDER),RI_BUTTON(SDL_RSHOULDER),
    RI_AXIS(SDL_TRIGGERLEFT,1),RI_AXIS(SDL_TRIGGERRIGHT,1),
    RI_AXIS(SDL_LEFTX,0),RI_AXIS(SDL_LEFTX,1),RI_AXIS(SDL_LEFTY,1),RI_AXIS(SDL_LEFTY,0),
    RI_AXIS(SDL_RIGHTX,0),RI_AXIS(SDL_RIGHTX,1),RI_AXIS(SDL_RIGHTY,1),RI_AXIS(SDL_RIGHTY,0)};
/* Default keyboard bindings, as Windows virtual-key codes: the previous
 * startup-selected virtual gamepad (independent of Phobos's keyboard source,
 * phobos665/xboxrecomp bcccf8c src/input/input_bindings.c). */
static const uint16_t default_keys[ACT_COUNT]={
    0x26,0x28,0x25,0x27,0x0d,0x08,0,0,          /* arrows, Return, Backspace */
    0x20,0x10,'Q','E','1','2','Z','C',          /* Space, Shift */
    'A','D','S','W','J','L','K','I'};

static SRWLOCK policy_lock=SRWLOCK_INIT;
static ri_context *policy;
static enum PilotInputPolicySource policy_source;
static int policy_devices;
static char policy_guid[33];
static ri_device policy_snapshot[RI_MAX_DEVICES];
static size_t policy_count;
static int policy_connected;
static uint32_t policy_device;
static uint16_t policy_low,policy_high;

static int valid_guid(const char *guid)
{return guid && strlen(guid)==32 && strspn(guid,"0123456789abcdef")==32;}
uint32_t pilot_input_policy_open(enum PilotInputPolicySource source,const char *guid)
{
    if(source<PILOT_INPUT_POLICY_KEYBOARD || source>PILOT_INPUT_POLICY_AUTO)return ERROR_INVALID_PARAMETER;
    if(source==PILOT_INPUT_POLICY_GAMEPAD?!valid_guid(guid):guid!=NULL)return ERROR_INVALID_PARAMETER;
    if(policy)return ERROR_ALREADY_INITIALIZED;
    ri_context *context=ri_create(1,ACT_COUNT,NULL,NULL);
    if(!context)return ERROR_NOT_ENOUGH_MEMORY;
    ri_player player;memset(&player,0,sizeof(player));
    player.sources=((source&PILOT_INPUT_POLICY_KEYBOARD)?RI_SOURCE_KEYBOARD:0u)|
                   ((source&PILOT_INPUT_POLICY_GAMEPAD)?RI_SOURCE_GAMEPAD:0u);
    /* Digital actions bound to axes use recomp-ui's 25% band; analog actions
     * take raw axis values, as the previous transport did. */
    player.deadzone_pct=25;
    for(unsigned a=0;a<ACT_COUNT;++a){player.pad_binding[a]=default_pad[a];player.key_binding[a]=default_keys[a];}
    if(source==PILOT_INPUT_POLICY_GAMEPAD)snprintf(player.guid,sizeof(player.guid),"%s",guid);
    if(!ri_restore(context,&player,1)){ri_destroy(context);return ERROR_INVALID_PARAMETER;}
    if(source&PILOT_INPUT_POLICY_GAMEPAD) {
        uint32_t status=pilot_input_sdl_start();
        if(status && status!=ERROR_ALREADY_INITIALIZED){ri_destroy(context);return status;}
    }
    AcquireSRWLockExclusive(&policy_lock);
    policy=context;policy_source=source;policy_devices=(source&PILOT_INPUT_POLICY_GAMEPAD)!=0;
    snprintf(policy_guid,sizeof(policy_guid),"%s",guid?guid:"");
    policy_connected=0;policy_low=policy_high=0;
    ReleaseSRWLockExclusive(&policy_lock);
    if(source==PILOT_INPUT_POLICY_GAMEPAD)fprintf(stderr,"[INPUT SDL] Player 1 selected guid=%s; hot-plug enabled\n",guid);
    return 0;
}
void pilot_input_policy_close(void)
{
    AcquireSRWLockExclusive(&policy_lock);
    ri_context *context=policy;policy=NULL;policy_count=0;policy_connected=0;
    ReleaseSRWLockExclusive(&policy_lock);
    if(context && policy_devices)pilot_input_sdl_shutdown();
    ri_destroy(context);
}
static const ri_device *find_device(uint32_t id)
{
    for(size_t i=0;i<policy_count;++i)if(policy_snapshot[i].id==id)return &policy_snapshot[i];
    return NULL;
}
/* Publish one snapshot to the core under policy_lock. A selection that the
 * core cannot resolve alone keeps the previous launcher behavior: automatic
 * play adopts the first available controller and a saved model adopts the
 * first controller of that model when several identical ones are present. */
static void policy_refresh(const uint8_t keys[256])
{
    policy_count=policy_devices?pilot_input_sdl_devices(policy_snapshot,RI_MAX_DEVICES):0;
    ri_update(policy,policy_snapshot,policy_count,keys,keys?256u:0u);
    uint32_t id=0;
    if(policy_devices && !ri_player_device_id(policy,0,&id)) {
        ri_player player;ri_get_player(policy,0,&player);
        for(size_t i=0;i<policy_count;++i)
            if(policy_source==PILOT_INPUT_POLICY_AUTO || !strcmp(policy_snapshot[i].guid,policy_guid)) {
                ri_assign(policy,0,player.sources,policy_snapshot[i].id);break;
            }
    }
    const int connected=ri_player_device_id(policy,0,&id);
    if(connected!=policy_connected || (connected && id!=policy_device)) {
        if(connected) {
            const ri_device *device=find_device(id);
            fprintf(stderr,"[INPUT SDL] connected name=\"%s\" guid=%s\n",device?device->name:"",device?device->guid:"");
        } else if(policy_connected)
            fprintf(stderr,"[INPUT SDL] selected controller disconnected; waiting for guid=%s\n",
                policy_source==PILOT_INPUT_POLICY_AUTO?"auto":policy_guid);
        policy_connected=connected;policy_device=id;
        pilot_input_sdl_rumble(connected,id,policy_low,policy_high);
    }
}
static void held(const ri_player *player,const ri_device *device,const uint8_t keys[256],unsigned action,int32_t *magnitude)
{
    /* 0..32768 for an axis direction (raw, no deadzone), 32767 for a held
     * button, combo or key. Sources combine by maximum. */
    int32_t value=0;
    const uint16_t key=player->key_binding[action];
    if((player->sources&RI_SOURCE_KEYBOARD) && keys && key && key<256u && keys[key])value=32767;
    const uint32_t binding=player->pad_binding[action];
    if((player->sources&RI_SOURCE_GAMEPAD) && device && binding) {
        int32_t pad=0;
        if(binding>=100u && binding<1000u) {
            const int axis=device->axes[(binding-100u)/2u];
            pad=((binding-100u)&1u)?(axis>0?axis:0):(axis<0?-axis:0);
        } else if(ri_binding_held(device,binding,0))pad=32767;
        if(pad>value)value=pad;
    }
    *magnitude=value;
}
static uint8_t analog_byte(int32_t magnitude)
{
    /* Existing trigger rounding: 0..32767 onto 0..255, saturating. */
    uint32_t value=((uint32_t)magnitude*255u+16383u)/32767u;
    return (uint8_t)(value>255u?255u:value);
}
static void put_axis(uint8_t *out,int32_t value)
{
    if(value>32767)value=32767;
    if(value<-32768)value=-32768;
    const int16_t axis=(int16_t)value;memcpy(out,&axis,2);
}
uint32_t pilot_input_policy_state(const uint8_t keys[256],uint8_t report[18])
{
    AcquireSRWLockExclusive(&policy_lock);
    if(!policy){ReleaseSRWLockExclusive(&policy_lock);return ERROR_DEVICE_NOT_CONNECTED;}
    policy_refresh(keys);
    if(!ri_connected(policy,0)){ReleaseSRWLockExclusive(&policy_lock);return ERROR_DEVICE_NOT_CONNECTED;}
    ri_player player;ri_get_player(policy,0,&player);
    const ri_device *device=policy_connected?find_device(policy_device):NULL;
    const uint32_t mask=ri_sample(policy,0);
    memset(report,0,18);
    report[0]=(uint8_t)(mask&0xffu);
    int32_t magnitude[ACT_COUNT];
    for(unsigned a=ACT_A;a<ACT_COUNT;++a)held(&player,device,keys,a,&magnitude[a]);
    for(unsigned a=ACT_A;a<=ACT_RTRIGGER;++a)report[2+a-ACT_A]=analog_byte(magnitude[a]);
    for(unsigned i=0;i<4;++i)put_axis(report+10+i*2,magnitude[ACT_LX_POS+2*i]-magnitude[ACT_LX_NEG+2*i]);
    ReleaseSRWLockExclusive(&policy_lock);
    return ERROR_SUCCESS;
}
uint32_t pilot_input_policy_caps(uint8_t report[18],uint8_t rumble[4])
{
    AcquireSRWLockExclusive(&policy_lock);
    if(!policy){ReleaseSRWLockExclusive(&policy_lock);return ERROR_DEVICE_NOT_CONNECTED;}
    policy_refresh(NULL);
    ri_player player;ri_get_player(policy,0,&player);
    uint32_t status=ERROR_SUCCESS;
    if(policy_connected) {
        memset(report,255,18);report[1]=0;
        memset(rumble,pilot_input_sdl_has_rumble(policy_device)?255:0,4);
    } else if(player.sources&RI_SOURCE_KEYBOARD) {
        /* Capabilities encode supported bits, not a positive axis position.
         * The virtual source can emit signed values spanning all 16 bits. */
        memset(report,0,18);
        for(unsigned a=0;a<=ACT_RTHUMB;++a)if(player.key_binding[a])report[0]|=(uint8_t)(1u<<a);
        for(unsigned a=ACT_A;a<=ACT_RTRIGGER;++a)report[2+a-ACT_A]=player.key_binding[a]?255:0;
        memset(report+10,255,8);memset(rumble,0,4);
    } else status=ERROR_DEVICE_NOT_CONNECTED;
    ReleaseSRWLockExclusive(&policy_lock);
    return status;
}
uint32_t pilot_input_policy_rumble(uint16_t left,uint16_t right)
{
    AcquireSRWLockExclusive(&policy_lock);
    if(!policy){ReleaseSRWLockExclusive(&policy_lock);return ERROR_DEVICE_NOT_CONNECTED;}
    policy_refresh(NULL);
    ri_player player;ri_get_player(policy,0,&player);
    uint32_t status;
    if(policy_connected) {
        policy_low=left;policy_high=right;
        status=pilot_input_sdl_has_rumble(policy_device)||(!left && !right)?ERROR_SUCCESS:ERROR_NOT_SUPPORTED;
        pilot_input_sdl_rumble(1,policy_device,left,right);
    } else if(player.sources&RI_SOURCE_KEYBOARD) {
        policy_low=policy_high=0;
        status=(left || right)?ERROR_NOT_SUPPORTED:ERROR_SUCCESS;
    } else status=ERROR_DEVICE_NOT_CONNECTED;
    ReleaseSRWLockExclusive(&policy_lock);
    return status;
}
