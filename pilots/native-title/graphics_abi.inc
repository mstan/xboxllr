/* The generated adapter owns an immutable host array for the duration of
 * this call. Keep the real Xbox stack intact for original CPU services and
 * nested callbacks. A callback can also use a plain stack ABI on that thread. */
void pilot_d3d_dispatch(unsigned entry);
struct GraphicsHostCall {
    const uint32_t *arguments;
    uint32_t stack,return_pc;
    unsigned cleanup;
};
#ifndef PILOT_SCHEDULING_LLE
static RECOMP_TLS const struct GraphicsHostCall *graphics_abi_current;
static RECOMP_TLS unsigned graphics_abi_depth;
#endif
static const struct GraphicsHostCall *graphics_abi_host(void)
{
#ifndef PILOT_SCHEDULING_LLE
    if(graphics_abi_current && graphics_abi_current->stack==g_esp)return graphics_abi_current;
#endif
    return NULL;
}
static uint32_t graphics_abi_return_pc(void)
{
    const struct GraphicsHostCall *call=graphics_abi_host();
    return call?call->return_pc:MEM32(g_esp);
}
static void graphics_abi_thread_retire(void)
{
#ifndef PILOT_SCHEDULING_LLE
    if(graphics_abi_depth || graphics_abi_current)stop("thread exits inside graphics ABI callback",graphics_abi_depth);
#endif
}
void pilot_d3d_dispatch_frame(unsigned entry,const uint32_t *arguments,
                              unsigned count,unsigned original_stack_bytes)
{
#ifdef PILOT_SCHEDULING_LLE
    stop("register graphics ABI requires a native scheduling profile",entry);
#else
    if(entry>=PILOT_D3D_COUNT || count>32 ||
       count*4!=pilot_d3d_calls[entry].stack_bytes || (count && !arguments) ||
       (original_stack_bytes&3) || original_stack_bytes>256 || graphics_abi_depth>=16 ||
       g_esp>UINT32_MAX-original_stack_bytes-4)
        stop("invalid graphics ABI frame",entry);
    const uint32_t saved_ebx=g_ebx,saved_esi=g_esi,saved_edi=g_edi,saved_ebp=g_ebp;
    const struct GraphicsHostCall call={arguments,g_esp,MEM32(g_esp),original_stack_bytes};
    const struct GraphicsHostCall *outer=graphics_abi_current;
    graphics_abi_current=&call;
    ++graphics_abi_depth;
    pilot_d3d_dispatch(entry);
    if(g_esp!=call.stack+4+call.cleanup)stop("graphics ABI caller cleanup mismatch",entry);
    --graphics_abi_depth;
    graphics_abi_current=outer;
    g_ebx=saved_ebx;g_esi=saved_esi;g_edi=saved_edi;g_ebp=saved_ebp;
#endif
}
#ifdef PILOT_D3D_NATIVE_CPU_SERVICE_VERSION
#if PILOT_D3D_NATIVE_CPU_SERVICE_VERSION != 1
#error Unsupported original CPU graphics service bridge
#endif
static void graphics_original_cpu_service(void (*query)(void),unsigned stack_bytes)
{
    const uint32_t caller=g_esp;
    query();
    if(g_esp!=caller+4+stack_bytes)stop("original CPU service cleanup mismatch",g_esp);
}
#endif
