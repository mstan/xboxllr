/* Authored compatibility surface for the attributed MIT CPU helper template.
 * Appended after the template's types; this file contains no guest code. */
#ifndef PILOT_NATIVE_CPU_HELPERS_H
#define PILOT_NATIVE_CPU_HELPERS_H
#define PILOT_NATIVE_CPU_HELPERS_VERSION 3

extern RECOMP_TLS uint32_t g_icall_saved_esp, g_icall_dispatch_form;
void recomp_int3_reached(uint32_t address);
void recomp_cxx_throw(uint32_t object, uint32_t information);
void recomp_cpuid(uint32_t leaf, uint32_t subleaf, uint32_t result[4]);
uint32_t recomp_eflags_push(void);
void recomp_eflags_pop(uint32_t flags);
typedef void (*recomp_foreign_longjmp_fn)(jmp_buf *destination, int value,
                                        uintptr_t owner_stack);
void recomp_set_foreign_longjmp(recomp_foreign_longjmp_fn callback);

#define MEM64(address) (*(volatile uint64_t *)XBOX_PTR(address))

/* Run guest function va in the guest interpreter for this thread; the guest
 * return address is already pushed, as for a translated callee.  Returns 1
 * when it ran and returned, 0 when the runtime does not bridge (strict).
 * kind: 1 indirect call, 2 indirect tail jump, 3 undiscovered direct target,
 * 4 translation failed. */
int recomp_bridge_call(uint32_t va, unsigned kind);

/* Review-only original-section ownership. Same-section calls retain one
 * interval; native/foreign calls suspend it. Player code has no clock/TLS
 * access and the compiler removes these empty markers. */
#if defined(PILOT_COST_RING) && PILOT_COST_RING
unsigned pilot_cost_section_enter(void);
void pilot_cost_section_leave(unsigned parent);
unsigned pilot_cost_section_call_begin(uint32_t target);
void pilot_cost_section_call_end(unsigned token);
#define PILOT_SECTION_COST_SCOPE() const unsigned _pilot_section_parent=pilot_cost_section_enter()
#define PILOT_SECTION_COST_RETURN() pilot_cost_section_leave(_pilot_section_parent)
#define PILOT_SECTION_CALL(target,invoke) do { \
    const uint32_t _pilot_section_target=(target); \
    const unsigned _pilot_section_call=pilot_cost_section_call_begin(_pilot_section_target); \
    invoke; pilot_cost_section_call_end(_pilot_section_call); \
} while (0)
#define PILOT_SECTION_ABI_CALL(target,fn) PILOT_SECTION_CALL(target,RECOMP_ABI_CALL(_pilot_section_target,fn))
#define PILOT_SECTION_DIRECT_CALL(target,fn) PILOT_SECTION_CALL(target,(fn)())
#define PILOT_SECTION_ABI_CALL_POP(target,fn,pop) PILOT_SECTION_CALL(target,RECOMP_ABI_CALL_POP(_pilot_section_target,fn,pop))
#define PILOT_SECTION_ICALL(target) PILOT_SECTION_CALL(target,RECOMP_ICALL(_pilot_section_target))
#define PILOT_SECTION_ICALL_SAFE(target,sp) PILOT_SECTION_CALL(target,RECOMP_ICALL_SAFE(_pilot_section_target,sp))
#define PILOT_SECTION_ICALL_SAFE_AT(target,sp,site) PILOT_SECTION_CALL(target,RECOMP_ICALL_SAFE_AT(_pilot_section_target,sp,site))
#define PILOT_SECTION_ITAIL(target) PILOT_SECTION_CALL(target,RECOMP_ITAIL(_pilot_section_target))
#else
#define PILOT_SECTION_COST_SCOPE() ((void)0)
#define PILOT_SECTION_COST_RETURN() ((void)0)
#define PILOT_SECTION_ABI_CALL RECOMP_ABI_CALL
#define PILOT_SECTION_DIRECT_CALL(target,fn) (fn)()
#define PILOT_SECTION_ABI_CALL_POP RECOMP_ABI_CALL_POP
#define PILOT_SECTION_ICALL RECOMP_ICALL
#define PILOT_SECTION_ICALL_SAFE RECOMP_ICALL_SAFE
#define PILOT_SECTION_ICALL_SAFE_AT RECOMP_ICALL_SAFE_AT
#define PILOT_SECTION_ITAIL RECOMP_ITAIL
#endif

/* Unresolved indirect target.  Returns 1 when the interpreter ran it to its
 * return (the dispatch macro then skips its refusal path); otherwise the
 * refusal owner stops. */
static inline int pilot_recomp_indirect_failure(uint32_t target, unsigned kind)
{
    g_icall_saved_esp = g_esp;
    g_icall_dispatch_form = kind;
    if (recomp_bridge_call(target, kind))
        return 1;
    recomp_icall_fail_log(target);
    return 0;
}

/* Whole-function stub for an undiscovered direct target (kind 3) or a failed
 * translation (kind 4): run the original function in the interpreter, else
 * stop as before. */
#define RECOMP_UNIMPL_FUNCTION(text, va, kind) do { \
    if (!recomp_bridge_call((va), (kind))) recomp_unimpl((text), (va)); \
} while (0)

/* A known RET N must restore SP by exactly the return slot plus N, while the
 * three nonvolatile register cells retain their caller values. Normal builds
 * still emit a direct native call, with no additional register bookkeeping. */
#ifdef RECOMP_ABI_CHECK
void recomp_abi_pop_violation_log(uint32_t target, uint32_t ebx_before,
                                uint32_t esi_before, uint32_t edi_before,
                                uint32_t stack_before, uint32_t cleanup_bytes);
#define RECOMP_ABI_CALL_POP(target, function, cleanup) do { \
    const uint32_t _pilot_call_saved[4] = {g_ebx, g_esi, g_edi, g_esp}; \
    const uint32_t _pilot_call_cleanup = (uint32_t)(cleanup); \
    (function)(); \
    if (g_esp != _pilot_call_saved[3] + 4u + _pilot_call_cleanup || \
        g_ebx != _pilot_call_saved[0] || g_esi != _pilot_call_saved[1] || \
        g_edi != _pilot_call_saved[2]) \
        recomp_abi_pop_violation_log((target), _pilot_call_saved[0], \
            _pilot_call_saved[1], _pilot_call_saved[2], _pilot_call_saved[3], \
            _pilot_call_cleanup); \
} while (0)
#else
#define RECOMP_ABI_CALL_POP(target, function, cleanup) (function)()
#endif
#endif
