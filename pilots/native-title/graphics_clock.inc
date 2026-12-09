/* Independent whole-API vblank wait. One display epoch, separate waiter timers:
 * an early return/re-wait cannot consume another thread's notification. The
 * nominal 60 Hz matches the current machine LLE clock; it is not host refresh. */
static uint64_t graphics_clock_origin;
static unsigned graphics_clock_hz,graphics_clock_waiters;
/* Display-event lifetime is independent of renderer ownership. Original XDK
 * BlockUntilVerticalBlank submits no GPU work; PCRTC IRQ progress also survives
 * a stalled FIFO in the runnable LLE fixture. Never acquire graphics_lock while
 * holding this lock. Creation/close take graphics_lock, then this short lock. */
static SRWLOCK graphics_display_lock=SRWLOCK_INIT;
static unsigned graphics_display_waiters;
static int graphics_display_open,graphics_display_profile;
static uint32_t graphics_callback;
static int graphics_clock_closing,graphics_clock_presented;
static struct GraphicsPresent {uint64_t serial,target;uint32_t swap;} graphics_presents[2];
static unsigned graphics_present_count;
static uint64_t graphics_swap_expected;
static uint32_t graphics_swap_submitted,graphics_swap_completed;
static uint64_t graphics_swap_deadline;
static CONDITION_VARIABLE graphics_present_changed=CONDITION_VARIABLE_INIT;
#if defined(PILOT_SCHEDULING_LLE) && !defined(PILOT_DISPLAY_LLE)
static int graphics_original_clock_bound;
static uint64_t graphics_original_pulse_frame;
static uint32_t graphics_original_pulse_flags;
static uint64_t graphics_original_callback_frame;
static void graphics_original_callback_sync(void);
static void graphics_original_callback_close(void);
static void graphics_original_callback_barrier(void);
#endif
static uint64_t graphics_clock_now(void)
{
#if defined(PILOT_SCHEDULING_LLE) && !defined(PILOT_DISPLAY_LLE)
    uint64_t ticks=0,next=0;
    const char *error=pilot_usb_pit_clock(&ticks,&next);
    if(error)stop(error,0);
    if(ticks/1125000>UINT64_MAX/10000000)stop("original display clock overflow",0);
    return ticks/1125000*10000000+(ticks%1125000)*10000000/1125000;
#else
    return dispatch_monotonic();
#endif
}
static uint64_t graphics_frame_at(uint64_t now)
{
    uint64_t elapsed=now-graphics_clock_origin;
    return elapsed/10000000*graphics_clock_hz+(elapsed%10000000)*graphics_clock_hz/10000000;
}
static uint32_t graphics_swap_flags(unsigned retired,uint64_t frame)
{
    /* Original miniport: an expected paced swap keeps reporting missed edges
     * after the last queued flip retires. Immediate flips do not contribute
     * to the next vblank's "swap done" count. See native_vblank_reference.py. */
    if(retired)return 1;
    if(graphics_swap_expected==frame){++graphics_swap_expected;return 2;}
    return 0;
}
static void graphics_present_interval(uint32_t value)
{
    if(value!=1 && value!=0x80000000u)stop("unqualified presentation interval",value);
    if(graphics_parameters[12]!=value)graphics_swap_deadline=0;
    graphics_parameters[12]=value;
}
/* target==0 is an immediate swap. Its real GPU event, rather than the display
 * epoch, permits retirement. Paced swaps are retired only by the vblank path. */
static unsigned graphics_present_retire(uint64_t frame)
{
    unsigned retired=0,paced=0;
#ifdef PILOT_DISPLAY_LLE
    (void)frame;
    while(graphics_present_count && graphics_presents[0].swap<=display_lle_completed()) {
        graphics_swap_completed=graphics_presents[0].swap;++retired;
        memmove(graphics_presents,graphics_presents+1,--graphics_present_count*sizeof(*graphics_presents));
    }
#else
    while(graphics_present_count && graphics_presents[0].target<=frame) {
        struct GraphicsPresent *present=&graphics_presents[0];
        if(pilot_gfx_checkpoint_busy(present->serial))break;
        graphics_swap_completed=present->swap;++retired;
        if(present->target)++paced;
        memmove(graphics_presents,graphics_presents+1,--graphics_present_count*sizeof(*graphics_presents));
    }
#endif
    if(retired)WakeAllConditionVariable(&graphics_present_changed);
    return paced;
}
static void graphics_present_drain(void)
{
#if defined(PILOT_SCHEDULING_LLE) && !defined(PILOT_DISPLAY_LLE)
    struct ComponentWait wait={0};
    int original=pilot_io_device_thread_component_active();
#endif
    ++graphics_clock_waiters;
    for(;;) {
        graphics_present_retire(0);
        if(!graphics_present_count)break;
#if defined(PILOT_SCHEDULING_LLE) && !defined(PILOT_DISPLAY_LLE)
        if(original) {
            ReleaseSRWLockExclusive(&graphics_lock);
            const char *error=wait.event?NULL:component_wait_open(&wait);uint32_t status=0;
            if(!error)error=component_wait_slice(&wait,10000,&status);
            AcquireSRWLockExclusive(&graphics_lock);if(error)stop(error,0);
            continue;
        }
#endif
        if(!SleepConditionVariableSRW(&graphics_present_changed,&graphics_lock,1,0) && GetLastError()!=ERROR_TIMEOUT)
            stop("presentation drain wait failed",GetLastError());
    }
    --graphics_clock_waiters;
#if defined(PILOT_SCHEDULING_LLE) && !defined(PILOT_DISPLAY_LLE)
    if(wait.event) {
        ReleaseSRWLockExclusive(&graphics_lock);
        const char *error=component_wait_close(&wait);
        AcquireSRWLockExclusive(&graphics_lock);if(error)stop(error,0);
    }
#endif
}
static void graphics_vblank_deliver(uint64_t frame)
{
    uint64_t entered=graphics_service_profile_enabled()?dispatch_monotonic():0;
    AcquireSRWLockExclusive(&graphics_lock);
    uint64_t acquired=entered?dispatch_monotonic():0;
    unsigned retired=0;
    /* Late DPC delivery must not assign newly observed GPU completion to an
     * already elapsed historical vblank while the worker catches up. */
    uint64_t observed_frame=graphics_frame_at(graphics_clock_now());
    if(frame>=observed_frame) {
        retired=graphics_present_retire(frame);
    }
    uint32_t flags=graphics_swap_flags(retired,frame);
    uint32_t callback=graphics_callback;
    uint32_t data=graphics_headers+((graphics_surface_mask()&8)?128:96);
    if(callback) {
        MEM32(data)=(uint32_t)frame;MEM32(data+4)=graphics_swap_completed;MEM32(data+8)=flags;
    }
    uint64_t released=entered?dispatch_monotonic():0;
    ReleaseSRWLockExclusive(&graphics_lock);
    if(entered && released-entered>500000)
        fprintf(stderr,"[VBLANK DPC SLOW] thread=%lu begin=%llu acquired=%llu end=%llu\n",
            GetCurrentThreadId(),(unsigned long long)entered,(unsigned long long)acquired,(unsigned long long)released);
    if(!callback)return;
    uint32_t top=MEM32(g_fs_base+4);
    g_esp=top-8;MEM32(g_esp)=0;MEM32(g_esp+4)=data;
    recomp_func_t routine=recomp_lookup(callback);
    if(!routine)stop("vblank callback is not generated",callback);
    scheduler_callback_enter();routine();scheduler_retire();
    if(g_esp!=top-4)stop("vblank cdecl callback stack imbalance",callback);
    g_esp+=4;
    if(pilot_event_trace_enabled())fprintf(stderr,"[VBLANK CALLBACK] frame=%llu routine=%08x swap=%u flags=%u\n",(unsigned long long)frame,callback,MEM32(data+4),MEM32(data+8));
}
/* Caller holds graphics_lock. Registration is the original pointer-store
 * contract; a callback already running may finish after replacement/removal. */
static void graphics_set_vblank_callback(uint32_t callback)
{
    if(graphics_clock_closing)stop("callback registration during device close",callback);
#if defined(PILOT_SCHEDULING_LLE) && !defined(PILOT_DISPLAY_LLE)
    if(callback && !graphics_original_clock_bound)
        stop("original display callback DPC owner requires integration",callback);
#endif
    if(callback && !recomp_lookup(callback))stop("vblank callback is not generated",callback);
    uint32_t previous=graphics_callback;graphics_callback=callback;
#if defined(PILOT_SCHEDULING_LLE) && !defined(PILOT_DISPLAY_LLE)
    if(!previous && callback)graphics_original_callback_frame=graphics_frame_at(graphics_clock_now());
#endif
    MEM32(PILOT_D3D_DEVICE_OBJECT+PILOT_D3D_VBLANK_CALLBACK_OFFSET)=callback;
    if(!graphics_clock_presented && (!previous || !callback))
#if defined(PILOT_SCHEDULING_LLE) && !defined(PILOT_DISPLAY_LLE)
        (void)previous;
#else
        dispatch_pulse_set(graphics_clock_origin,graphics_clock_hz,callback?graphics_vblank_deliver:NULL);
#endif
}
static void graphics_clock_close(void)
{
    graphics_interpolation_close();
    AcquireSRWLockExclusive(&graphics_display_lock);
    if(graphics_display_waiters)stop("device release with active vertical-blank waits",graphics_display_waiters);
    graphics_display_open=0;
    ReleaseSRWLockExclusive(&graphics_display_lock);
    graphics_callback=0;
#if defined(PILOT_SCHEDULING_LLE) && !defined(PILOT_DISPLAY_LLE)
    graphics_original_callback_close();
#endif
    graphics_clock_closing=1;
    if(dispatch_changed) {
        dispatch_pulse_set(0,0,NULL);
        ReleaseSRWLockExclusive(&graphics_lock);
        dispatch_pulse_quiesce();
        AcquireSRWLockExclusive(&graphics_lock);
    }
    MEM32(PILOT_D3D_DEVICE_OBJECT+PILOT_D3D_VBLANK_CALLBACK_OFFSET)=0;
}
static uint64_t graphics_next_vblank(uint64_t origin,uint64_t now,unsigned hz)
{
    if(!hz || hz>1000 || now<origin)stop("invalid display clock",hz);
    uint64_t elapsed=now-origin;
    uint64_t frame=elapsed/10000000*hz+(elapsed%10000000)*hz/10000000+1;
    return origin+frame/hz*10000000+((frame%hz)*10000000+hz-1)/hz;
}
static void graphics_wait_until(uint64_t deadline)
{
#if defined(PILOT_SCHEDULING_LLE) && !defined(PILOT_DISPLAY_LLE)
    struct ComponentWait wait={0};
    for(;;) {
        uint64_t now=graphics_clock_now();if(now>=deadline)break;
        const char *error=wait.event?NULL:component_wait_open(&wait);
        uint32_t status=0,duration=(uint32_t)((deadline-now)>10000?10000:deadline-now);
        if(!error)error=component_wait_slice(&wait,duration,&status);
        if(error)stop(error,0);
    }
    if(wait.event) {
        const char *error=component_wait_close(&wait);if(error)stop(error,0);
    }
#else
    uint64_t started=graphics_service_profile_enabled()?dispatch_monotonic():0;
    HANDLE timer=CreateWaitableTimerExW(NULL,NULL,0x2,TIMER_ALL_ACCESS);
    if(!timer && GetLastError()==ERROR_INVALID_PARAMETER)timer=CreateWaitableTimerW(NULL,FALSE,NULL);
    if(!timer)stop("display timer creation failed",GetLastError());
    for(;;) {
        uint64_t now=dispatch_monotonic();
        if(now>=deadline)break;
        LARGE_INTEGER due;due.QuadPart=-(LONGLONG)(deadline-now);
        if(!SetWaitableTimer(timer,&due,0,NULL,NULL,FALSE) || WaitForSingleObject(timer,INFINITE)!=WAIT_OBJECT_0)
            stop("display timer wait failed",GetLastError());
    }
    if(!CloseHandle(timer))stop("display timer close failed",GetLastError());
    if(started) {
        uint64_t ended=dispatch_monotonic();
        if(ended-started>500000)fprintf(stderr,"[DISPLAY TIMER SLOW] thread=%lu requested_ms=%.3f elapsed_ms=%.3f\n",
            GetCurrentThreadId(),((int64_t)deadline-(int64_t)started)/10000.0,(ended-started)/10000.0);
    }
#endif
}
/* Whole display-event API: its lifetime and deadline do not need renderer
 * ownership or completion. Real GPU callbacks/presents retain their ordering
 * elsewhere; this call reports only an elapsed display edge. */
static void graphics_wait_vblank(void)
{
    AcquireSRWLockExclusive(&graphics_display_lock);
    if(!graphics_display_open)stop("vertical-blank wait without active display",0);
    int profile=graphics_display_profile;
    uint64_t started=graphics_clock_now();
    uint64_t deadline=graphics_next_vblank(graphics_clock_origin,started,graphics_clock_hz);
    ++graphics_display_waiters;
    ReleaseSRWLockExclusive(&graphics_display_lock);
    struct PilotCostSpan cost_pacing=pilot_cost_wait_begin();
    graphics_wait_until(deadline);
    pilot_cost_wait_end(COST_PACING,cost_pacing);
    uint64_t awakened=profile?graphics_clock_now():0;
    AcquireSRWLockExclusive(&graphics_display_lock);
    --graphics_display_waiters;
    ReleaseSRWLockExclusive(&graphics_display_lock);
    if(profile) {
        uint64_t returned=graphics_clock_now();
        if(returned-started>500000)
            fprintf(stderr,"[VBLANK WAIT] thread=%lu priority=%d start=%llu deadline=%llu awake=%llu returned=%llu\n",
                GetCurrentThreadId(),GetThreadPriority(GetCurrentThread()),(unsigned long long)started,
                (unsigned long long)deadline,(unsigned long long)awakened,(unsigned long long)returned);
    }
    g_eax=0; /* Original nonalertable KeWaitForSingleObject returns STATUS_SUCCESS. */
}
/* Optional direct GPU capture avoids desktop occlusion. Diagnostic readback
 * is never enabled implicitly and is unsuitable for performance measurements. */
static void graphics_capture_present(void)
{
    const char *capture=getenv("XLLE_PILOT_PRESENT_CAPTURE");
    if(!capture || !*capture)return;
    static uint64_t next,interval;static unsigned sequence;
    if(!interval) {
        const char *setting=getenv("XLLE_PILOT_PRESENT_CAPTURE_INTERVAL_MS");
        unsigned milliseconds=setting?(unsigned)strtoul(setting,NULL,10):1000;
        if(milliseconds<100 || milliseconds>60000)stop("present capture interval outside range",milliseconds);
        interval=(uint64_t)milliseconds*10000;
    }
    /* Slow reference execution can take several wall hours to reach the last
     * replay/reentry phase. Keep the finite still observation alive for the
     * same six-hour host batch; this limit never drives presentation. */
    uint64_t now=dispatch_monotonic();if(sequence>=600 || now<next)return;
    unsigned width=graphics_parameters[0],height=graphics_parameters[1];
    unsigned char *pixels=malloc(width*height*4);char path[1024];
    if(!pixels || snprintf(path,sizeof(path),"%s/present-%u.ppm",capture,++sequence)>=(int)sizeof(path))stop("present capture allocation/path",0);
    if(pilot_gfx_readback(pixels,width*height*4)<0)stop("present capture readback",0);
    FILE *file=fopen(path,"wb");if(!file || fprintf(file,"P6\n%u %u\n255\n",width,height)<0)stop("present capture open",0);
    for(unsigned i=0;i<width*height;++i)if(fwrite(pixels+i*4,3,1,file)!=1)stop("present capture write",0);
    free(pixels);if(fclose(file))stop("present capture close",0);
    next=dispatch_monotonic()+interval;
    fprintf(stderr,"[PRESENT CAPTURE] sequence=%u time=%llu file=%s\n",sequence,(unsigned long long)now,path);
}
/* Interval-one swaps follow the display clock; immediate swaps bypass it.
 * At most two actual GPU checkpoints may remain outstanding. Waiting releases the graphics lock,
 * allowing the display/DPC worker to report real progress independently. */
static uint32_t graphics_present(void)
{
    if(graphics_clock_closing || dispatch_in_dpc)stop("swap in closing device or DPC",0);
    graphics_present_interval(MEM32(PILOT_D3D_PRESENT_INTERVAL));
#if defined(PILOT_SCHEDULING_LLE) && !defined(PILOT_DISPLAY_LLE)
    struct ComponentWait wait={0};
#endif
    ++graphics_clock_waiters;
    for(;;) {
        graphics_present_retire(0);
        if(graphics_present_count==2) {
            struct PilotCostSpan cost_wait=pilot_cost_wait_begin();
#if defined(PILOT_SCHEDULING_LLE) && !defined(PILOT_DISPLAY_LLE)
            ReleaseSRWLockExclusive(&graphics_lock);
            const char *error=wait.event?NULL:component_wait_open(&wait);uint32_t status=0;
            if(!error)error=component_wait_slice(&wait,10000,&status);
            AcquireSRWLockExclusive(&graphics_lock);if(error)stop(error,0);
#else
            if(!SleepConditionVariableSRW(&graphics_present_changed,&graphics_lock,1,0) && GetLastError()!=ERROR_TIMEOUT)
                stop("presentation queue wait failed",GetLastError());
#endif
            pilot_cost_wait_end(COST_PRESENT_RETIRE,cost_wait);
            continue;
        }
        if(graphics_parameters[12]==0x80000000u || graphics_clock_now()>=graphics_swap_deadline)break;
        uint64_t deadline=graphics_swap_deadline;
        struct PilotCostSpan cost_pacing=pilot_cost_wait_begin();
#if defined(PILOT_SCHEDULING_LLE) && !defined(PILOT_DISPLAY_LLE)
        uint64_t remaining=deadline-graphics_clock_now();
        ReleaseSRWLockExclusive(&graphics_lock);
        const char *error=wait.event?NULL:component_wait_open(&wait);uint32_t status=0;
        if(!error)error=component_wait_slice(&wait,(uint32_t)(remaining>10000?10000:remaining),&status);
        AcquireSRWLockExclusive(&graphics_lock);if(error)stop(error,0);
#else
        ReleaseSRWLockExclusive(&graphics_lock);graphics_wait_until(deadline);AcquireSRWLockExclusive(&graphics_lock);
#endif
        pilot_cost_wait_end(COST_PACING,cost_pacing);
    }
    --graphics_clock_waiters;
#if defined(PILOT_SCHEDULING_LLE) && !defined(PILOT_DISPLAY_LLE)
    if(wait.event) {
        ReleaseSRWLockExclusive(&graphics_lock);
        const char *error=component_wait_close(&wait);
        AcquireSRWLockExclusive(&graphics_lock);if(error)stop(error,0);
    }
#endif
    graphics_capture_present();
    uint64_t submitted=graphics_clock_now(),target=graphics_parameters[12]==0x80000000u?0:graphics_frame_at(submitted)+1;
#ifdef PILOT_DISPLAY_LLE
    display_lle_present(graphics_swap_submitted+1,graphics_parameters[12]);
#endif
#ifdef PILOT_TITLE_MODS
    if(title_mod && title_mod->present)title_mod->present();
#endif
    if(graphics_presentation().copy_buffers==2) {
        /* Original COPY swaps the two scanout headers' Data/Lock fields;
         * the raster image remains fixed. Physical completion follows storage. */
        for(unsigned field=4;field<=8;field+=4) {
            uint32_t saved=MEM32(graphics_headers+32+field);
            MEM32(graphics_headers+32+field)=MEM32(graphics_headers+96+field);
            MEM32(graphics_headers+96+field)=saved;
        }
        uint32_t saved=graphics_data[1];graphics_data[1]=graphics_data[3];graphics_data[3]=saved;
    }
    int32_t hr=pilot_gfx_present();
    graphics_interpolation_start();
    /* DXGI_STATUS_OCCLUDED is a nonfailure: the desktop window is invisible,
     * but rendering was submitted. Guest scanout and retirement still follow
     * their actual display clock/GPU checkpoint; desktop visibility is not a
     * completion signal. Device errors retain the fatal HRESULT guard. */
    if(hr<0)stop("native presentation was not accepted",(uint32_t)hr);
#ifdef PILOT_D3D_GAMMA_SETTER_VERSION
    MEM32(PILOT_D3D_DEVICE_OBJECT+PILOT_D3D_GAMMA_PENDING)=0;
    MEM32(PILOT_D3D_DEVICE_OBJECT+PILOT_D3D_GAMMA_PENDING+4)=0;
#endif
    uint64_t serial=pilot_gfx_checkpoint();
    uint32_t swap=++graphics_swap_submitted;
    if(pilot_gfx_interpolation_rate() && !(swap&127u)) {
        struct PilotInterpolationStats stats;pilot_gfx_interpolation_stats(&stats);
        fprintf(stderr,"[INTERPOLATION PROFILE] guest_swaps=%u sources=%llu host_presents=%llu history=%u output=%ux%u\n",
            swap,(unsigned long long)stats.sources,(unsigned long long)stats.presents,stats.history,stats.width,stats.height);
    }
    graphics_movie_capture_present(submitted,swap,serial);
    pilot_cost_present_metadata(graphics_clock_hz,graphics_parameters[12]);
    uint64_t cost_faults=0;
#ifdef PILOT_MEMORY_WRITE_WATCH
    cost_faults=pilot_write_watch_faults();
#endif
    /* Cut at the accepted source swap while its graphics owner is held.
     * Host interpolation presents never reach this producer. */
    pilot_cost_swap(swap,cost_faults);
    graphics_presents[graphics_present_count++]=(struct GraphicsPresent){serial,target,swap};
    graphics_swap_expected=target?target+1:graphics_frame_at(submitted);
    MEM32(PILOT_D3D_DEVICE_OBJECT+PILOT_D3D_SWAP_COUNTER)=swap;
    graphics_swap_deadline=target?graphics_next_vblank(graphics_clock_origin,submitted,graphics_clock_hz):0;
    if(!graphics_clock_presented) {
        graphics_clock_presented=1;
#ifndef PILOT_DISPLAY_LLE
#ifndef PILOT_SCHEDULING_LLE
        if(!graphics_callback)dispatch_pulse_set(graphics_clock_origin,graphics_clock_hz,graphics_vblank_deliver);
#endif
#endif
    }
    uint64_t logging=graphics_service_profile_enabled()?dispatch_monotonic():0;
    if(pilot_event_trace_enabled())fprintf(stderr,"[PRESENT SUBMIT] swap=%u target=%llu serial=%llu time=%llu\n",swap,
        (unsigned long long)target,(unsigned long long)serial,(unsigned long long)submitted);
    if(logging) {
        uint64_t ended=dispatch_monotonic();
        if(ended-logging>500000)fprintf(stderr,"[PRESENT LOG SLOW] elapsed_ms=%.3f\n",(ended-logging)/10000.0);
    }
    return swap;
}

#if defined(PILOT_SCHEDULING_LLE) && !defined(PILOT_DISPLAY_LLE)
/* Runs only inside the original engine's existing clock/device pump. A native
 * component may be suspended with graphics_lock held during an original VM
 * service; skip that sample rather than recurse or take a thread gate here.
 * Historical display edges cannot receive newly observed GPU completion. */
static const char *graphics_original_clock_work(void)
{
    if(!TryAcquireSRWLockExclusive(&graphics_lock))return NULL;
    if(graphics_active && !graphics_clock_closing && (graphics_clock_presented || graphics_callback)) {
        graphics_present_retire(0); /* Immediate flips still require real GPU completion. */
        uint64_t observed=graphics_frame_at(graphics_clock_now());
        while(graphics_original_pulse_frame<observed) {
            uint64_t frame=++graphics_original_pulse_frame;
            unsigned retired=frame==observed?graphics_present_retire(frame):0;
            graphics_original_pulse_flags=graphics_swap_flags(retired,frame);
        }
    }
    ReleaseSRWLockExclusive(&graphics_lock);return NULL;
}
static const char *graphics_original_clock_bind(void)
{
    if(graphics_original_clock_bound)return "original native display clock already bound";
    if(!pilot_io_device_clock_bound())return "original native display requires bound clock";
    uint64_t ticks=0,next=0;const char *error=pilot_usb_pit_clock(&ticks,&next);
    if(error)return error;
    if(!next)return "original native display requires programmed PIT";
    error=pilot_io_device_work_bind(graphics_original_clock_work);if(error)return error;
    const uint8_t thunk[]={0xc2,0x10,0};
    memcpy(memory+PILOT_IO_GRAPHICS_DPC_ENTRY,thunk,sizeof(thunk));
    graphics_original_clock_bound=1;graphics_original_pulse_frame=0;return NULL;
}
#endif
