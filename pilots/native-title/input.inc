/* Whole XAPI input service. Original driver bodies remain build-selectable.
 * Layout/side effects qualified against the owner's XDK4831 routines and the
 * existing OHCI Controller S report model. Host transports are XInput and the
 * optional shared-launcher SDL controller selection; guest ABI is unchanged.
 * No USB requests, authentication responses, or completion callbacks invented.
 */
#include "pilot_input_bindings.h"
#include "input_host.h"
#include "input_report.h"

/* Legacy generated headers describe the original packed XAPI ABI but predate
 * explicit layout metadata. New profiles must supply their own proved fields;
 * an absent API never inherits this legacy layout. */
#ifndef PILOT_INPUT_ABI_VERSION
#define PILOT_INPUT_ABI_VERSION 1u
#define PILOT_INPUT_STATE_BYTES 22u
#define PILOT_INPUT_CAPABILITIES_BYTES 25u
#define PILOT_INPUT_FEEDBACK_MOTOR_OFFSET 66u
#define PILOT_INPUT_DEFAULT_POLLING_0 1u
#define PILOT_INPUT_DEFAULT_POLLING_1 8u
#define PILOT_INPUT_DEFAULT_POLLING_2 0u
#define PILOT_INPUT_DEFAULT_POLLING_3 0u
#define PILOT_INPUT_HAS_CAPABILITIES 1
#define PILOT_INPUT_HAS_FEEDBACK 1
#define PILOT_INPUT_HAS_ENUMERATION_STATUS 0
#define PILOT_INPUT_HAS_DEVICE_DESCRIPTION 0
#endif
#if PILOT_INPUT_ABI_VERSION != 1 || PILOT_INPUT_STATE_BYTES != 22
#error Unsupported native gamepad state ABI
#endif
#ifndef PILOT_INPUT_ABSENT_CLASS_ABI_VERSION
#define PILOT_INPUT_ABSENT_CLASS_COUNT 0u
#elif PILOT_INPUT_ABSENT_CLASS_ABI_VERSION != 1 || !defined(PILOT_INPUT_ABSENT_CLASS_COUNT) || PILOT_INPUT_ABSENT_CLASS_COUNT > 16
#error Unsupported native absent-device class ABI
#endif

struct PilotInputPort {
    uint8_t gamepad[18];
    uint32_t packet,generation;
    uint64_t next_poll;
    int connected;
};
struct PilotInputHandle {
    uint32_t id,port,generation,packet;
    uint8_t gamepad[18],polling[4],feedback_reported;
};
static struct PilotInputPort input_ports[4];
static struct PilotInputHandle input_handles[4];
static SRWLOCK input_lock=SRWLOCK_INIT;
static uint32_t input_next_handle=0xc5000001u;
static unsigned input_capacity=4;
static int input_initialized;
/* XInitDevices starts USB enumeration; it does not publish all host ports
 * synchronously. Match Cxbx-Reloaded's bounded 500 ms HLE initialization phase
 * without sleeping or creating a polling thread. Exact console timing remains
 * separate from the query/connection contract. */
static uint64_t input_enumeration_deadline;

static void input_buffer(uint32_t va,unsigned size)
{
    if (!va || (uint64_t)va+size>0x100000000ull) stop("invalid input buffer",va);
}
static int input_absent_class(uint32_t type)
{
#if PILOT_INPUT_ABSENT_CLASS_COUNT > 0
    for(unsigned i=0;i<PILOT_INPUT_ABSENT_CLASS_COUNT;++i)
        if(type==pilot_input_absent_classes[i].address)return 1;
#else
    (void)type;
#endif
    return 0;
}
static unsigned input_class(uint32_t type)
{
    if (type==PILOT_INPUT_g_DeviceType_Gamepad) return 0;
    if (type==PILOT_INPUT_g_DeviceType_MU) return 1;
    if (type==PILOT_INPUT_g_DeviceType_IRDongle) return 2;
    if(input_absent_class(type)) {
        if(MEM32(type) || MEM32(type+4) || MEM32(type+8))
            stop("absent input class state changed outside its owner",type);
        return 3;
    }
    stop("unqualified input device class",type);
}
static struct PilotInputHandle *input_handle(uint32_t id)
{
    for (unsigned i=0;i<4;++i) if (input_handles[i].id==id && id) return &input_handles[i];
    stop("invalid or closed input handle",id);
}
static int input_connected(const struct PilotInputHandle *h)
{
    return input_ports[h->port].connected && h->generation==input_ports[h->port].generation;
}
static void input_disconnect(unsigned port)
{
    struct PilotInputPort *p=&input_ports[port];
    if (p->connected) {
        uint32_t type=PILOT_INPUT_g_DeviceType_Gamepad,bit=1u<<port;
        p->connected=0;
        MEM32(type)&=~bit; MEM32(type+4)|=bit;
    }
}
static void input_sample(unsigned port,uint64_t now,int force)
{
    if(input_enumeration_deadline) {
        if(now<input_enumeration_deadline)return;
        input_enumeration_deadline=0;
    }
    struct PilotInputPort *p=&input_ports[port];
    if (!force && now<p->next_poll) return;
    uint8_t state[18]; uint32_t status=pilot_input_host_state(port,state);
    if (status && status!=ERROR_DEVICE_NOT_CONNECTED) stop("host controller poll failed",status);
    unsigned interval=PILOT_INPUT_DEFAULT_POLLING_1 ? PILOT_INPUT_DEFAULT_POLLING_1 : 1;
    if (status) {
        input_disconnect(port); interval=250; /* bounded hotplug latency, no busy empty-slot polling */
    } else {
        int new_connection=!p->connected;
        if (new_connection) {
            uint32_t type=PILOT_INPUT_g_DeviceType_Gamepad,bit=1u<<port;
            if (++p->generation==0) stop("input connection generation exhausted",port);
            p->connected=1; p->packet=0;
            MEM32(type)|=bit; MEM32(type+4)|=bit;
        }
        /* Report conversion follows the source-proved SDK policy. The packet
         * advances for every completed report, even an unchanged one; host
         * packet numbering is not the Xbox counter. */
        pilot_input_report_filter(state);
        ++p->packet;
        memcpy(p->gamepad,state,18);
        for (unsigned i=0;i<4;++i) {
            struct PilotInputHandle *h=&input_handles[i];
            if (!h->id || h->port!=port || !input_connected(h)) continue;
            memcpy(h->gamepad,state,18); h->packet=p->packet;
            interval=h->polling[1] ? h->polling[1] : 1;
        }
    }
    p->next_poll=now+(uint64_t)interval*10000;
}
static void input_refresh(void)
{
    uint64_t now=dispatch_monotonic();
    for (unsigned i=0;i<4;++i) input_sample(i,now,0);
}
/* Bounded private observations of the actual XAPI consumer. Receiving a host
 * report does not prove a title called GetState or accepted its capabilities.
 * Disabled observations perform no I/O; input_lock serializes this observer. */
static void input_observe(unsigned entry,const uint32_t args[4],uint32_t result,uint32_t error)
{
    static int configured,enabled;
    static unsigned emitted,calls[PILOT_INPUT_COUNT];
    static uint8_t previous_pad[18];
    if(!configured) {
        const char *value=getenv("XLLE_PILOT_INPUT_OBSERVE");
        enabled=value && !strcmp(value,"1");configured=1;
    }
    if(!enabled || emitted>=128)return;
    const uint8_t *data=NULL;unsigned bytes=0;int changed=0;
    if(!result && entry==PILOT_INPUT_XInputGetState) {
        data=memory+args[1];bytes=PILOT_INPUT_STATE_BYTES;
        changed=memcmp(previous_pad,data+4,18)!=0;
        memcpy(previous_pad,data+4,18);
    }
#if PILOT_INPUT_HAS_CAPABILITIES
    if(!result && entry==PILOT_INPUT_XInputGetCapabilities) {
        data=memory+args[1];bytes=PILOT_INPUT_CAPABILITIES_BYTES;
    }
#endif
    if(calls[entry]++>=8 && !changed)return;
    ++emitted;
    fprintf(stderr,"[INPUT OBSERVE] call=%u caller=%08x arg0=%08x arg1=%08x result=%08x error=%u data=",
        entry,MEM32(g_esp),args[0],args[1],result,error);
    for(unsigned i=0;i<bytes;++i)fprintf(stderr,"%02x",data[i]);
    fputc('\n',stderr);
}
static uint32_t input_open(const uint32_t args[4],uint32_t *error)
{
    uint32_t type=args[0],port=args[1],slot=args[2],poll=args[3];
    if(input_absent_class(type))stop("absent input class open is unqualified",type);
    *error=0;
    if (type!=PILOT_INPUT_g_DeviceType_Gamepad && type!=PILOT_INPUT_g_DeviceType_IRDongle) {
        *error=ERROR_INVALID_PARAMETER; return 0;
    }
    if (type!=PILOT_INPUT_g_DeviceType_Gamepad || port>=4 || slot) {
        *error=ERROR_DEVICE_NOT_CONNECTED; return 0;
    }
    input_sample(port,dispatch_monotonic(),1);
    if (!input_ports[port].connected) { *error=ERROR_DEVICE_NOT_CONNECTED; return 0; }
    unsigned used=0; struct PilotInputHandle *free_slot=NULL;
    for (unsigned i=0;i<4;++i) {
        struct PilotInputHandle *h=&input_handles[i];
        if (!h->id) { if (!free_slot) free_slot=h; continue; }
        ++used;
        if (h->port==port && input_connected(h)) { *error=ERROR_SHARING_VIOLATION; return 0; }
    }
    if (!free_slot || used>=input_capacity) { *error=ERROR_OUTOFMEMORY; return 0; }
    uint8_t polling[4]={PILOT_INPUT_DEFAULT_POLLING_0,PILOT_INPUT_DEFAULT_POLLING_1,
                        PILOT_INPUT_DEFAULT_POLLING_2,PILOT_INPUT_DEFAULT_POLLING_3};
    if (poll) { input_buffer(poll,4); memcpy(polling,memory+poll,4); }
    if (!(polling[0]&1) || (polling[0]&~3) || polling[3])
        stop("unqualified manual/reserved input polling mode",poll);
    uint8_t capabilities[18],rumble[4];
    uint32_t status=pilot_input_host_caps(port,capabilities,rumble);
    if (status==ERROR_NOT_SUPPORTED) stop("host peripheral is not a qualified gamepad",port);
    if (status) {
        if (status==ERROR_DEVICE_NOT_CONNECTED) input_disconnect(port);
        *error=status; return 0;
    }
    if (input_next_handle==0xc6000000u) stop("input handle identity exhausted",0);
    free_slot->id=input_next_handle++; free_slot->port=port;
    free_slot->generation=input_ports[port].generation;
    free_slot->packet=input_ports[port].packet;
    memcpy(free_slot->gamepad,input_ports[port].gamepad,18);
    memcpy(free_slot->polling,polling,4);
    fprintf(stderr,"[INPUT OPEN] port=%u handle=%08x interval=%u\n",port,free_slot->id,polling[1]);
    fprintf(stderr,"[INPUT RUMBLE] port=%u supported=%d\n",port,
            !!(rumble[0]|rumble[1]|rumble[2]|rumble[3]));
    return free_slot->id;
}

static void pilot_input_dispatch_measured_impl(unsigned entry,recomp_func_t set_last_error)
{
    if (entry>=PILOT_INPUT_COUNT) stop("unknown input boundary",entry);
    uint32_t args[4]={0},result=0,error=0;
    unsigned stack_bytes=pilot_input_calls[entry].stack_bytes;
    for (unsigned i=0;i<stack_bytes/4;++i) args[i]=MEM32(g_esp+4+i*4);
    AcquireSRWLockExclusive(&input_lock);
    if (entry!=PILOT_INPUT_XInitDevices && !input_initialized) stop("input used before initialization",entry);
    switch (entry) {
    case PILOT_INPUT_XInitDevices: {
        if (input_initialized) stop("repeated XInitDevices is unqualified",entry);
        if (args[0]>3) stop("unqualified input preallocation table",args[0]);
        if (args[0]) input_buffer(args[1],args[0]*8);
        unsigned seen=0;
        for (unsigned i=0;i<args[0];++i) {
            uint32_t type=MEM32(args[1]+i*8),count=MEM32(args[1]+i*8+4);
            unsigned cls=input_class(type);
            if(cls>=3)stop("absent input class preallocation is unqualified",type);
            if (seen&(1u<<cls)) stop("duplicate input preallocation class",type);
            seen|=1u<<cls;
            if (count>(cls==1?8u:cls==0?4u:1u)) stop("unqualified input preallocation count",count);
            if (!cls) input_capacity=count;
        }
        /* Explicit configuration: host gamepads, no attached MU or IR hardware.
         * The original 3-DWORD current/changed/previous masks stay guest-visible. */
#if PILOT_INPUT_ABSENT_CLASS_COUNT > 0
        /* Validate all additional owners before publishing any input state. */
        for(unsigned i=0;i<PILOT_INPUT_ABSENT_CLASS_COUNT;++i)
            input_class(pilot_input_absent_classes[i].address);
#endif
        memset(memory+PILOT_INPUT_g_DeviceType_Gamepad,0,12);
        memset(memory+PILOT_INPUT_g_DeviceType_MU,0,12);
        memset(memory+PILOT_INPUT_g_DeviceType_IRDongle,0,12);
        uint64_t now=dispatch_monotonic();
        if(now>UINT64_MAX-5000000)stop("input enumeration clock overflow",entry);
        input_enumeration_deadline=now+5000000;
        input_initialized=1;
        fprintf(stderr,"[INPUT INIT] native-host enumeration=pending capacity=%u MU=0 IR=0\n",input_capacity);
        break;
    }
    case PILOT_INPUT_XGetDevices: {
        unsigned cls=input_class(args[0]);if(cls<3)input_refresh();
        result=MEM32(args[0]); MEM32(args[0]+4)=0; MEM32(args[0]+8)=result;
        if(pilot_verbose)fprintf(stderr,"[INPUT DEVICES] type=%08x mask=%x\n",args[0],result);
        break;
    }
    case PILOT_INPUT_XGetDeviceChanges: {
        unsigned cls=input_class(args[0]); input_buffer(args[1],4); input_buffer(args[2],4);
        if(cls>=3) {
            /* Exact original changed==0 fast path: output stores only. */
            MEM32(args[1])=0;MEM32(args[2])=0;result=0;break;
        }
        input_refresh();
        uint32_t current=MEM32(args[0]),changed=MEM32(args[0]+4),previous=MEM32(args[0]+8);
        uint32_t both=changed&previous&current;
        uint32_t insertions=(current&~previous)|both,removals=(previous&~current)|both;
        MEM32(args[1])=insertions; MEM32(args[2])=removals;
        MEM32(args[0]+4)=0; MEM32(args[0]+8)=current;
        result=(insertions|removals)!=0; break;
    }
    case PILOT_INPUT_XInputOpen: result=input_open(args,&error); break;
    case PILOT_INPUT_XInputClose: {
        struct PilotInputHandle *h=input_handle(args[0]);
        if (input_connected(h)) {
            uint32_t status=pilot_input_host_rumble(h->port,0,0);
            if (status==ERROR_DEVICE_NOT_CONNECTED) input_disconnect(h->port);
            else if (status) stop("controller close could not stop rumble",status);
        }
        memset(h,0,sizeof(*h)); break;
    }
    case PILOT_INPUT_XInputGetState: {
        input_buffer(args[1],PILOT_INPUT_STATE_BYTES);
        struct PilotInputHandle *h=input_handle(args[0]);
        input_sample(h->port,dispatch_monotonic(),0);
        MEM32(args[1])=h->packet; memcpy(memory+args[1]+4,h->gamepad,PILOT_INPUT_STATE_BYTES-4);
        result=input_connected(h)?ERROR_SUCCESS:ERROR_DEVICE_NOT_CONNECTED; break;
    }
#ifdef PILOT_INPUT_HAS_POLL
    case PILOT_INPUT_XInputPoll: {
        struct PilotInputHandle *h=input_handle(args[0]);
        /* Open currently admits automatic polling only. This explicit Poll
         * services the same due host report before returning its connection
         * result; it must not invent a report inside the polling interval. */
        input_sample(h->port,dispatch_monotonic(),0);
        result=input_connected(h)?ERROR_SUCCESS:ERROR_DEVICE_NOT_CONNECTED;break;
    }
#endif
#if PILOT_INPUT_HAS_CAPABILITIES
    case PILOT_INPUT_XInputGetCapabilities: {
        input_buffer(args[1],PILOT_INPUT_CAPABILITIES_BYTES);
        struct PilotInputHandle *h=input_handle(args[0]);
        input_sample(h->port,dispatch_monotonic(),0);
        if (!input_connected(h)) result=ERROR_DEVICE_NOT_CONNECTED;
        else {
            uint8_t caps[PILOT_INPUT_CAPABILITIES_BYTES]={2,0,0}; /* subtype, reserved WORD */
            memset(memory+args[1],0,PILOT_INPUT_CAPABILITIES_BYTES); MEM8(args[1])=2;
            result=pilot_input_host_caps(h->port,caps+3,caps+21);
            if (result==ERROR_NOT_SUPPORTED) stop("unqualified host controller capabilities",h->port);
            if (!result) memcpy(memory+args[1],caps,PILOT_INPUT_CAPABILITIES_BYTES);
            else if (result==ERROR_DEVICE_NOT_CONNECTED) input_disconnect(h->port);
        }
        MEM16(args[1]+1)=0; /* Original clears reserved even on disconnection. */
        break;
    }
#endif
#if PILOT_INPUT_HAS_FEEDBACK
    case PILOT_INPUT_XInputSetState: {
        input_buffer(args[1],PILOT_INPUT_FEEDBACK_MOTOR_OFFSET+4);
        struct PilotInputHandle *h=input_handle(args[0]);
        /* Event-backed async feedback needs real guest handle resolution first;
         * never confuse a guest event handle with a dispatcher-object address. */
        if (MEM32(args[1]+4)) stop("input feedback event handles are unqualified",MEM32(args[1]+4));
        input_sample(h->port,dispatch_monotonic(),0);
        MEM8(args[1]+PILOT_INPUT_FEEDBACK_MOTOR_OFFSET-2)=0;
        MEM8(args[1]+PILOT_INPUT_FEEDBACK_MOTOR_OFFSET-1)=6;
        uint16_t low=MEM16(args[1]+PILOT_INPUT_FEEDBACK_MOTOR_OFFSET);
        uint16_t high=MEM16(args[1]+PILOT_INPUT_FEEDBACK_MOTOR_OFFSET+2);
        result=input_connected(h)?pilot_input_host_rumble(h->port,low,high):ERROR_DEVICE_NOT_CONNECTED;
        /* Distinguish a guest command from SDL's later delivery result.
         * Log only the first nonzero command and first stop per handle. */
        unsigned event=(low || high)?1u:2u;
        if(!(h->feedback_reported&event)) {
            h->feedback_reported|=event;
            fprintf(stderr,"[INPUT RUMBLE] port=%u guest_active=%d status=%u\n",h->port,low || high,result);
        }
        if (result==ERROR_DEVICE_NOT_CONNECTED) input_disconnect(h->port);
        MEM32(args[1])=result; /* Completed only after the real host operation. */
        break;
    }
#endif
#if PILOT_INPUT_HAS_ENUMERATION_STATUS
    case PILOT_INPUT_XGetDeviceEnumerationStatus:
        /* Queries observe the same pending startup owner as Open/GetDevices. */
        input_refresh(); result=input_enumeration_deadline?1:0; break;
#endif
#if PILOT_INPUT_HAS_DEVICE_DESCRIPTION
    case PILOT_INPUT_XInputGetDeviceDescription:
        stop("native IR device description requires its original hardware response",args[0]);
        break;
#endif
    default: stop("unqualified input operation",entry);
    }
    input_observe(entry,args,result,error);
    ReleaseSRWLockExclusive(&input_lock);
    if (error) {
        uint32_t original_stack=g_esp;
        PUSH32(g_esp,error); PUSH32(g_esp,0); set_last_error();
        if (g_esp!=original_stack) stop("input LastError callback ABI mismatch",g_esp);
    }
    g_eax=result; g_esp+=4+stack_bytes;
}

void pilot_input_dispatch(unsigned entry,recomp_func_t set_last_error)
{
    uint64_t sample=pilot_cost_service_begin(COST_OTHER);
    pilot_input_dispatch_measured_impl(entry,set_last_error);
    pilot_cost_service_end(COST_OTHER,sample);
}
