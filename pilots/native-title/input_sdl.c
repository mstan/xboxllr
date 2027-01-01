#include "input_sdl.h"
#ifdef PILOT_HAVE_SDL2
#include <windows.h>
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <recomp_input_effects.h>

/* One owner thread pumps SDL and owns every open controller handle. Guest
 * threads copy a locked snapshot; reconnect scans never run on the guest
 * execution path. GUIDs use the shared launcher's SDL2 vocabulary. */
_Static_assert(SDL_CONTROLLER_BUTTON_MAX<=32,"SDL standard buttons must fit the shared button mask");
_Static_assert(SDL_CONTROLLER_AXIS_MAX<=RI_MAX_AXES,"SDL standard axes must fit the shared snapshot");
static SRWLOCK s_lock=SRWLOCK_INIT;
static HANDLE s_thread,s_wake,s_ready;
static volatile LONG s_quit;
static uint32_t s_start_status;
/* Published under s_lock by the owner thread. */
static ri_device s_devices[RI_MAX_DEVICES];
static int s_rumble[RI_MAX_DEVICES];
static size_t s_count;
/* Requested under s_lock by the input policy, applied by the owner thread. */
static ri_haptics *s_haptics;
static int s_routed;
static uint32_t s_route;
static uint16_t s_low,s_high;
static int s_dirty;

struct Slot {
    SDL_GameController *handle;
    uint32_t id;
    int rumble;
    uint16_t low,high;
    uint64_t expires;
    unsigned attempts,reported;
    int failed;
};
/* Haptic device identities are nonzero; zero means no route. */
static uint32_t haptic_device(uint32_t id){return id+1u;}
/* Windows RawInput can advertise motors before SDL has correlated the
 * controller to an output device. A rejected pulse may be shorter than
 * the core's normal held-effect refresh. Retry only after pumping SDL,
 * for at most three further updates on this same attached controller.
 * A stop, route change or replacement always supersedes a pending send. */
enum { RUMBLE_ATTEMPTS=4 };
static void haptic_emit(void *user,uint32_t device,uint16_t low,uint16_t high,uint32_t duration)
{
    struct Slot *slots=user;
    for(unsigned i=0;i<RI_MAX_DEVICES;++i) {
        struct Slot *slot=&slots[i];
        if(!slot->handle || haptic_device(slot->id)!=device)continue;
        if(slot->rumble) {
            /* Repeated refreshes of an unchanged rejected effect keep the
             * core's normal renewal cadence, without another retry burst. */
            int refresh=slot->failed && slot->low==low && slot->high==high;
            slot->low=low;slot->high=high;
            slot->expires=GetTickCount64()+duration;
            slot->attempts=refresh?1:RUMBLE_ATTEMPTS;
        } else if((low || high) && !slot->reported) {
            fprintf(stderr,"[INPUT RUMBLE] active=1 supported=0\n");
            slot->reported=1;
        }
        return;
    }
}
static void haptic_send(struct Slot *slot)
{
    if(!slot->attempts)return;
    uint64_t now=GetTickCount64();
    uint32_t duration=now<slot->expires?(uint32_t)(slot->expires-now):0;
    if(!duration)slot->low=slot->high=0;
    int accepted=SDL_GameControllerRumble(slot->handle,slot->low,slot->high,duration)==0;
    int recovered=accepted && slot->failed;
    slot->failed=!accepted;
    slot->attempts=accepted?0:slot->attempts-1;
    /* Report the first success, failure and recovery per connection.
     * Acceptance is an SDL result, not proof of physical vibration. */
    unsigned event=!accepted?1:recovered?2:4;
    if(!(slot->reported&event) && (!accepted || duration)) {
        fprintf(stderr,"[INPUT RUMBLE] active=%d sdl_accepted=%d recovered=%d\n",duration!=0,accepted,recovered);
        slot->reported|=event;
    }
}
static void sdl_rescan(struct Slot slots[RI_MAX_DEVICES])
{
    for(int index=0;index<SDL_NumJoysticks();++index) {
        if(!SDL_IsGameController(index))continue;
        const uint32_t instance=(uint32_t)SDL_JoystickGetDeviceInstanceID(index);
        int open=0,free_slot=-1;
        for(int i=0;i<RI_MAX_DEVICES;++i) {
            if(slots[i].handle && slots[i].id==instance)open=1;
            if(!slots[i].handle && free_slot<0)free_slot=i;
        }
        if(open)continue;
        if(free_slot<0)break;
        SDL_GameController *pad=SDL_GameControllerOpen(index);
        if(!pad)continue;
        slots[free_slot].handle=pad;slots[free_slot].id=instance;
        slots[free_slot].rumble=SDL_GameControllerHasRumble(pad);
    }
}
static void sdl_snapshot(const struct Slot *slot,ri_device *device)
{
    memset(device,0,sizeof(*device));
    SDL_Joystick *joystick=SDL_GameControllerGetJoystick(slot->handle);
    device->id=slot->id;
    const char *name=SDL_GameControllerName(slot->handle);
    snprintf(device->name,sizeof(device->name),"%s",name?name:"");
    SDL_JoystickGetGUIDString(SDL_JoystickGetGUID(joystick),device->guid,sizeof(device->guid));
    const char *serial=SDL_GameControllerGetSerial(slot->handle);
    if(serial && *serial)snprintf(device->physical_key,sizeof(device->physical_key),"%s:%s",device->guid,serial);
    for(int b=0;b<SDL_CONTROLLER_BUTTON_MAX;++b)
        if(SDL_GameControllerGetButton(slot->handle,(SDL_GameControllerButton)b))device->buttons|=1u<<b;
    for(int a=0;a<SDL_CONTROLLER_AXIS_MAX;++a)
        device->axes[a]=SDL_GameControllerGetAxis(slot->handle,(SDL_GameControllerAxis)a);
}
static DWORD WINAPI sdl_worker(void *unused)
{
    (void)unused;
    /* Rendering owns a native HWND, not an SDL window. Input routing is the
     * selected physical device, as in the existing XInput transport. */
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS,"1");
    /* SDL2's Windows RawInput/device-notification HWND needs a Win32 message
     * pump. SDL_PumpEvents alone cannot dispatch it without SDL video, which
     * this native renderer does not initialize. Let SDL own that pump too. */
    SDL_SetHint(SDL_HINT_JOYSTICK_THREAD,"1");
    /* SDL2 defaults to simple Bluetooth reports on PS4/PS5 pads. They
     * omit rumble, so request enhanced reports before opening and caching
     * capabilities. SDL can update the lights and the mode persists until
     * power-off. Keep explicit SDL preferences, including PS5's documented
     * fallback to the PS4 hint. Other drivers keep their own defaults. */
    SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_HIDAPI_PS4_RUMBLE,"1",SDL_HINT_DEFAULT);
    if(SDL_GetHintBoolean(SDL_HINT_JOYSTICK_HIDAPI_PS4_RUMBLE,SDL_FALSE))
        SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_HIDAPI_PS5_RUMBLE,"1",SDL_HINT_DEFAULT);
    if(SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER)!=0) {
        s_start_status=ERROR_NOT_SUPPORTED;
        fprintf(stderr,"[PILOT INPUT STOP] SDL controller initialization failed: %s\n",SDL_GetError());
        SetEvent(s_ready);return 0;
    }
    struct Slot slots[RI_MAX_DEVICES];memset(slots,0,sizeof(slots));
    uint64_t scan_at=0;int ready=0;
    while(!InterlockedCompareExchange(&s_quit,0,0)) {
#ifndef __linux__
        SDL_PumpEvents();
#endif
        SDL_GameControllerUpdate();
        const uint64_t now=GetTickCount64();
        /* Retire detached handles: stop and forget their haptic route first. */
        for(unsigned i=0;i<RI_MAX_DEVICES;++i)
            if(slots[i].handle && !SDL_GameControllerGetAttached(slots[i].handle)) {
                ri_haptics_release_device(s_haptics,haptic_device(slots[i].id),haptic_emit,slots);
                haptic_send(&slots[i]);
                SDL_GameControllerClose(slots[i].handle);memset(&slots[i],0,sizeof(slots[i]));
                scan_at=0;
            }
        if(now>=scan_at){scan_at=now+250;sdl_rescan(slots);}
        ri_device devices[RI_MAX_DEVICES];int rumble[RI_MAX_DEVICES];size_t count=0;
        for(unsigned i=0;i<RI_MAX_DEVICES;++i)if(slots[i].handle) {
            sdl_snapshot(&slots[i],&devices[count]);rumble[count++]=slots[i].rumble;
        }
        AcquireSRWLockExclusive(&s_lock);
        memcpy(s_devices,devices,count*sizeof(*devices));memcpy(s_rumble,rumble,count*sizeof(*rumble));s_count=count;
        if(s_dirty) {
            ri_haptics_set(s_haptics,0,0,s_low,s_high,RI_HAPTIC_HELD,0,0);
            ri_haptics_route(s_haptics,0,s_routed?haptic_device(s_route):0u);
            s_dirty=0;
        }
        ReleaseSRWLockExclusive(&s_lock);
        /* Only the owner uses the core between start and join. Never
         * block a guest snapshot on the controller's output driver. */
        ri_haptics_tick(s_haptics,0,now,haptic_emit,slots);
        for(unsigned i=0;i<RI_MAX_DEVICES;++i)haptic_send(&slots[i]);
        if(!ready){ready=1;SetEvent(s_ready);}
        WaitForSingleObject(s_wake,4);
    }
    for(unsigned i=0;i<RI_MAX_DEVICES;++i)
        if(slots[i].handle) {
            ri_haptics_release_device(s_haptics,haptic_device(slots[i].id),haptic_emit,slots);
            haptic_send(&slots[i]);
        }
    AcquireSRWLockExclusive(&s_lock);
    s_count=0;
    ReleaseSRWLockExclusive(&s_lock);
    for(unsigned i=0;i<RI_MAX_DEVICES;++i)if(slots[i].handle)SDL_GameControllerClose(slots[i].handle);
    SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER);
    return 0;
}
void pilot_input_sdl_shutdown(void)
{
    if(!s_thread)return;
    InterlockedExchange(&s_quit,1);SetEvent(s_wake);WaitForSingleObject(s_thread,INFINITE);
    CloseHandle(s_thread);CloseHandle(s_wake);CloseHandle(s_ready);
    s_thread=s_wake=s_ready=NULL;
    AcquireSRWLockExclusive(&s_lock);
    ri_haptics_destroy(s_haptics);s_haptics=NULL;s_count=0;s_routed=0;s_low=s_high=0;s_dirty=0;
    ReleaseSRWLockExclusive(&s_lock);
}
uint32_t pilot_input_sdl_start(void)
{
    if(s_thread)return ERROR_ALREADY_INITIALIZED;
    /* Finite renewed effects: a held Xbox motor request is refreshed well
     * before SDL expires it, and stops within a second if this owner stops. */
    const ri_haptic_profile profile={1000,250};
    s_haptics=ri_haptics_create(1,profile);
    if(!s_haptics)return ERROR_NOT_ENOUGH_MEMORY;
    InterlockedExchange(&s_quit,0);s_start_status=0;
    s_wake=CreateEventA(NULL,FALSE,FALSE,NULL);s_ready=CreateEventA(NULL,FALSE,FALSE,NULL);
    if(!s_wake||!s_ready) {
        if(s_wake)CloseHandle(s_wake);
        if(s_ready)CloseHandle(s_ready);
        s_wake=s_ready=NULL;ri_haptics_destroy(s_haptics);s_haptics=NULL;return ERROR_NOT_ENOUGH_MEMORY;
    }
    s_thread=CreateThread(NULL,0,sdl_worker,NULL,0,NULL);
    if(!s_thread) {
        CloseHandle(s_wake);CloseHandle(s_ready);s_wake=s_ready=NULL;
        ri_haptics_destroy(s_haptics);s_haptics=NULL;return ERROR_NOT_ENOUGH_MEMORY;
    }
    WaitForSingleObject(s_ready,INFINITE);
    if(s_start_status){uint32_t status=s_start_status;pilot_input_sdl_shutdown();return status;}
    atexit(pilot_input_sdl_shutdown);
    fprintf(stderr,"[INPUT SDL] controller backend started; hot-plug enabled\n");
    return 0;
}
size_t pilot_input_sdl_devices(ri_device *out,size_t capacity)
{
    if(!out)return 0;
    AcquireSRWLockShared(&s_lock);
    size_t count=s_count<capacity?s_count:capacity;
    memcpy(out,s_devices,count*sizeof(*out));
    ReleaseSRWLockShared(&s_lock);
    return count;
}
int pilot_input_sdl_has_rumble(uint32_t id)
{
    int result=0;
    AcquireSRWLockShared(&s_lock);
    for(size_t i=0;i<s_count;++i)if(s_devices[i].id==id){result=s_rumble[i];break;}
    ReleaseSRWLockShared(&s_lock);
    return result;
}
void pilot_input_sdl_rumble(int routed,uint32_t id,uint16_t low,uint16_t high)
{
    if(!s_thread)return;
    AcquireSRWLockExclusive(&s_lock);
    const int changed=s_routed!=!!routed || (routed && s_route!=id) || s_low!=low || s_high!=high;
    s_routed=!!routed;s_route=id;s_low=low;s_high=high;
    if(changed)s_dirty=1;
    ReleaseSRWLockExclusive(&s_lock);
    if(changed)SetEvent(s_wake);
}
#else
/* No SDL headers, imports or runtime dependency in the portable build floor. */
uint32_t pilot_input_sdl_start(void){return 50;}
size_t pilot_input_sdl_devices(ri_device *out,size_t capacity){(void)out;(void)capacity;return 0;}
int pilot_input_sdl_has_rumble(uint32_t id){(void)id;return 0;}
void pilot_input_sdl_rumble(int routed,uint32_t id,uint16_t low,uint16_t high){(void)routed;(void)id;(void)low;(void)high;}
void pilot_input_sdl_shutdown(void){}
#endif
