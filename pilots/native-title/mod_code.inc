/* Generated direct calls and tail calls enter this same function boundary. */
volatile uint32_t g_pilot_mod_code_active;
static int package_code_interpreter_available;
static uint64_t package_code_entries;
#ifdef PILOT_MOD_CODE_TABLE
#include "pilot_mod_code.h"
static unsigned char package_code_dirty[PILOT_MOD_FUNCTION_COUNT];
static unsigned package_code_indices[PILOT_MOD_FUNCTION_COUNT],package_code_count;
static SRWLOCK package_code_lock=SRWLOCK_INIT;
static RECOMP_TLS unsigned char package_code_pending[PILOT_MOD_FUNCTION_COUNT];
static RECOMP_TLS int package_code_transaction;
static int package_code_supported(void){return package_code_interpreter_available;}
static int package_code_overlaps(uint32_t address,size_t bytes)
{
    uint64_t end=(uint64_t)address+bytes;
    if(g_xbox_code_hi && (end<=g_xbox_code_lo || address>=g_xbox_code_hi))return 0;
    for(unsigned i=0;i<PILOT_MOD_FUNCTION_COUNT;++i)if(pilot_mod_functions[i].start<end &&
        (uint64_t)pilot_mod_functions[i].end>address)return 1;
    return 0;
}
static void package_code_changed(uint32_t address,size_t bytes)
{
    uint64_t end=(uint64_t)address+bytes;
    if(end<=g_xbox_code_lo || address>=g_xbox_code_hi)return;
    AcquireSRWLockExclusive(&package_code_lock);
    for(unsigned i=0;i<PILOT_MOD_FUNCTION_COUNT;++i)if(pilot_mod_functions[i].start<end &&
        (uint64_t)pilot_mod_functions[i].end>address) {
        if(!package_code_dirty[i])package_code_indices[package_code_count++]=i;
        package_code_dirty[i]=1;
    }
    if(package_code_count)InterlockedExchange((volatile LONG*)&g_pilot_mod_code_active,1);
    ReleaseSRWLockExclusive(&package_code_lock);
#ifdef PILOT_MOVIE_BINDING
    pilot_movie_code_changed(address,bytes);
#endif
}
static void package_code_memory_changed(uint32_t address,size_t bytes)
{
    if(!package_code_transaction){package_code_changed(address,bytes);return;}
    uint64_t end=(uint64_t)address+bytes;
    if(end<=g_xbox_code_lo || address>=g_xbox_code_hi)return;
    for(unsigned i=0;i<PILOT_MOD_FUNCTION_COUNT;++i)if(pilot_mod_functions[i].start<end &&
        (uint64_t)pilot_mod_functions[i].end>address)package_code_pending[i]=1;
}
static int package_code_contains(uint32_t address)
{
    if(!g_pilot_mod_code_active)return 0;
    int result=0;AcquireSRWLockShared(&package_code_lock);
    for(unsigned n=0;n<package_code_count;++n) {
        unsigned i=package_code_indices[n];
        if(address>=pilot_mod_functions[i].start && address<pilot_mod_functions[i].end){result=1;break;}
    }
    ReleaseSRWLockShared(&package_code_lock);return result;
}
static void package_code_begin(void)
{
    if(package_code_transaction)stop("nested mod code transaction",0);
    memset(package_code_pending,0,sizeof(package_code_pending));package_code_transaction=1;
}
static void package_code_finish(int committed)
{
    if(!package_code_transaction)stop("missing mod code transaction",0);
    if(committed) {
        AcquireSRWLockExclusive(&package_code_lock);
        for(unsigned i=0;i<PILOT_MOD_FUNCTION_COUNT;++i)if(package_code_pending[i] && !package_code_dirty[i]) {
            package_code_indices[package_code_count++]=i;package_code_dirty[i]=1;
        }
        if(package_code_count)InterlockedExchange((volatile LONG*)&g_pilot_mod_code_active,1);
        ReleaseSRWLockExclusive(&package_code_lock);
#ifdef PILOT_MOVIE_BINDING
        for(unsigned i=0;i<PILOT_MOD_FUNCTION_COUNT;++i)if(package_code_pending[i])
            pilot_movie_code_changed(pilot_mod_functions[i].start,
                pilot_mod_functions[i].end-pilot_mod_functions[i].start);
#endif
    }
    package_code_transaction=0;
}
#else
static int package_code_supported(void){return 0;}
static int package_code_overlaps(uint32_t address,size_t bytes){(void)address;(void)bytes;return 0;}
static void package_code_changed(uint32_t address,size_t bytes){(void)address;(void)bytes;}
static void package_code_memory_changed(uint32_t address,size_t bytes){(void)address;(void)bytes;}
static int package_code_contains(uint32_t address){(void)address;return 0;}
static void package_code_begin(void){}
static void package_code_finish(int committed){(void)committed;}
#endif
int pilot_mod_function_entry(uint32_t address)
{
    if(!package_code_contains(address))return 0;
    if(!package_code_interpreter_available || !recomp_bridge_call(address,6u))
        stop("patched code requires the guest interpreter",address);
    InterlockedIncrement64((volatile LONG64*)&package_code_entries);return 1;
}
