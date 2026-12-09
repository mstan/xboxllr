/* Guest interpreter fallback for code generation missed (included by runtime.c).
 *
 * Generated code calls recomp_bridge_call() where it used to stop: an
 * unresolved indirect call/jump, or a direct call to an undiscovered or
 * untranslated function.  The bridge runs the original guest function in the
 * portable interpreter (src/cpu/recomp_interp_bridge.c) and returns to the
 * generated caller.  Every newly bridged address is reported once on stderr
 * and appended to the heal manifest; the coverage line is printed on every
 * stop.  Native code runs first; the interpreter is the always-available
 * fallback. The named QA_STOP_ON_MISS build stops on missing original code;
 * a player environment cannot disable the counted interpreter.
 */
#include "recomp_interp_bridge.h"

#ifndef PILOT_SEH_HELPER_COUNT
/* A preparation from before the SEH helper table cannot bridge safely: the
 * interpreter would call native SEH helpers that exchange EBP only through
 * generated callers' g_seh_ebp bookkeeping. Such inputs must be regenerated. */
#define PILOT_INTERP_NO_SEH_TABLE 1
#define PILOT_SEH_HELPER_COUNT 0u
static const unsigned pilot_seh_helpers[] = { 0u };
#endif

/* A player cannot turn off the counted floor through its environment. The
 * named QA build stops on missing original code while code mods retain their
 * interpreter path in every build. */
#ifndef PILOT_QA_STOP_ON_MISS
#define PILOT_QA_STOP_ON_MISS 0
#endif
static int interp_strict = PILOT_QA_STOP_ON_MISS;
static volatile LONG64 interp_qa_misses;
static FILE *interp_manifest;
static SRWLOCK interp_manifest_lock = SRWLOCK_INIT;

static recomp_bridge_func_t interp_lookup(uint32_t va)
{
    recomp_func_t fn = recomp_lookup_manual(va);
    if (!fn) fn = recomp_lookup(va);
    if (!fn) fn = recomp_lookup_kernel(va);
    return fn;
}

static int interp_seh_helper(uint32_t va)
{
    if(package_code_contains(va))return 1;
    unsigned lo = 0, hi = PILOT_SEH_HELPER_COUNT;
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        if (pilot_seh_helpers[mid] == va) return 1;
        if (pilot_seh_helpers[mid] < va) lo = mid + 1; else hi = mid;
    }
    return 0;
}

static uint64_t interp_rdtsc(void) { return xbox_ReadTimeStampCounter(); }

static void interp_fatal(const char *reason, uint32_t va, const XlleX86Result *result)
{
    fprintf(stderr, "[INTERP FAULT] %s: fault=%d detail=%d at %08x after %llu interpreted instructions\n",
            reason, result->fault, result->fault_detail, result->fault_eip,
            (unsigned long long)result->retired);
    stop(reason, va);
}

static void interp_first_entry(uint32_t va, unsigned kind, uint32_t return_address)
{
    static const char *kinds[] = { "?", "indirect call", "indirect tail jump", "undiscovered function", "untranslated function",
                                   "forced (qualification)", "patched code" };
    fprintf(stderr, "[INTERP] first interpreted entry %08x (%s) returning to %08x\n",
            va, kinds[kind < 7 ? kind : 0], return_address);
    if (interp_manifest) {
        AcquireSRWLockExclusive(&interp_manifest_lock);
        fprintf(interp_manifest, "{\"va\":\"0x%08X\",\"kind\":%u,\"first_return\":\"0x%08X\",\"xbe\":\"%s\",\"core\":\"%s\"}\n",
                va, kind, return_address, PILOT_XBE_SHA256, xlle_x86_interp_identity());
        fflush(interp_manifest);
        ReleaseSRWLockExclusive(&interp_manifest_lock);
    }
}

static void interp_progress(uint32_t va, uint32_t entries, uint64_t instructions, uint64_t host_ns)
{
    fprintf(stderr, "[INTERP] %08x interpreted %u times: %llu guest instructions, %.3f ms host time (%.2f us per call)\n",
            va, entries, (unsigned long long)instructions, (double)host_ns / 1e6, (double)host_ns / 1e3 / entries);
}

int recomp_bridge_call(uint32_t va, unsigned kind)
{
    pilot_cost_section_unsupported(va);
    if (interp_strict && kind != RECOMP_BRIDGE_PATCHED)
    {
        InterlockedIncrement64(&interp_qa_misses);
        return 0;
    }
    const unsigned section=pilot_cost_section_pause();
    int result=recomp_interp_bridge_call(va,kind);
    pilot_cost_section_resume(section);
    return result;
}

static void interp_report(void)
{
    char line[256];
    recomp_interp_bridge_coverage_line(line, sizeof line);
    fprintf(stderr, "[INTERP] %s%s\n", line, interp_strict ? " (QA: stop-on-miss)" : "");
    fprintf(stderr,"[MOD CODE] interpreted_entries=%llu\n",(unsigned long long)package_code_entries);
}

static volatile LONG runtime_exit_reported;
#ifndef PILOT_BUILD_KIND
#define PILOT_BUILD_KIND "PLAYER"
#endif
#ifndef XBOXLLR_NATIVE_PROFILE
#define XBOXLLR_NATIVE_PROFILE "QUICK"
#endif
static void runtime_path_report(const char *phase)
{
    if(strcmp(phase,"startup") && InterlockedCompareExchange(&runtime_exit_reported,1,0))return;
    RecompInterpBridgeStats stats;recomp_interp_bridge_stats(&stats);
    /* A guarded modified body enters the trace before handing over to the
     * interpreter. Count that entry once, on the interpreter side. */
    const uint64_t native_entries=entries>=stats.patched_entries?entries-stats.patched_entries:0;
    const long double total=(long double)native_entries+(long double)stats.entries;
    const double native_percent=total?(double)((long double)native_entries*100.0L/total):0.0;
    const double interpreted_percent=total?(double)((long double)stats.entries*100.0L/total):0.0;
#ifdef PILOT_D3D_NATIVE
    const char *renderer="native-d3d11";
#else
    const char *renderer="not-selected";
#endif
    fprintf(stderr,"[PATH] {\"phase\":\"%s\",\"build_kind\":\"%s\","
        "\"profile\":\"%s\",\"kernel\":\"host-services\",\"renderer\":\"%s\",\"audio_dsp\":\"emulated\","
        "\"native_entries\":%llu,\"interpreted_entries\":%llu,\"interpreted_instructions\":%llu,"
        "\"entry_unit\":\"function-entries\",\"native_percent\":%.6f,\"interpreted_percent\":%.6f,"
        "\"fallbacks\":%llu,\"misses\":%llu,\"patched_code_entries\":%llu,"
        "\"terminal_stops\":%llu,\"original_kernel_graphics_handover\":false,"
        "\"qa_stop_on_miss\":%s}\n",phase,PILOT_BUILD_KIND,XBOXLLR_NATIVE_PROFILE,renderer,
        (unsigned long long)native_entries,(unsigned long long)stats.entries,(unsigned long long)stats.instructions,
        native_percent,interpreted_percent,
        (unsigned long long)(stats.entries-stats.patched_entries),
        (unsigned long long)(stats.misses+interp_qa_misses),
        (unsigned long long)stats.patched_entries,(unsigned long long)terminal_stops,
        interp_strict?"true":"false");
    fflush(stderr);
    if(strcmp(phase,"startup"))pilot_stage_report(stderr);
#ifdef PILOT_MOVIE_BINDING
    pilot_movie_report(phase);
#else
    fprintf(stderr,"[MPEG SERVICE] {\"phase\":\"%s\",\"provider\":\"native\",\"status\":\"no-qualified-program-binding\",\"native\":0}\n",phase);
#endif
#ifdef PILOT_NATIVE_PATH_DATA
    pilot_native_paths_report(stderr,phase,PILOT_CPU_QUERY_ABSENT,
        PILOT_NATIVE_POLL_UNITS,PILOT_UNKNOWN_POLL_SHAPES,
        getenv("XLLE_PILOT_DIAGNOSTIC_REPLAY")!=NULL);
#endif
}

/* Folded into the session record/replay identity: a bridge-mode recording
 * and a strict replay are different simulations. */
static const char *interp_profile(void)
{
    return interp_strict ? "xlle-interp:strict" : "xlle-interp:bridge:" XLLE_X86_INTERP_IDENTITY_STRING;
}

static void interp_bridge_init(void)
{
    const char *mode = getenv("XLLE_PILOT_INTERPRETER");
    const char *manifest = getenv("XLLE_PILOT_INTERPRETER_MANIFEST");
    RecompInterpBridgeConfig config;
    interp_strict = PILOT_QA_STOP_ON_MISS;
    if(mode && !strcmp(mode,"strict") && !interp_strict)
        fprintf(stderr,"[INTERP] strict requires the qa-stop-on-miss build; player keeps its counted fallback\n");
#ifdef PILOT_INTERP_NO_SEH_TABLE
    stop("regenerate title: counted fallback requires the generated SEH helper table",0);
#endif
    if (mode && *mode && strcmp(mode, "strict") && strcmp(mode, "bridge"))
        stop("XLLE_PILOT_INTERPRETER must be strict or bridge", 0);
    if (manifest && *manifest && !interp_strict) {
        interp_manifest = fopen(manifest, "a");
        if (!interp_manifest) stop("cannot open interpreter heal manifest", 0);
    }
    memset(&config, 0, sizeof config);
    config.lookup = interp_lookup;
    config.interpret_only = interp_seh_helper;
    config.cpuid = recomp_cpuid;
    config.rdtsc = interp_rdtsc;
    config.fatal = interp_fatal;
    config.first_entry = interp_first_entry;
    config.progress = interp_progress;
    /* The runtime's named QA policy handles misses; modified code can always
     * enter the linked interpreter without weakening memory mod support. */
    config.strict = 0;
    recomp_interp_bridge_configure(&config);
#ifdef PILOT_MOD_CODE_TABLE
    package_code_interpreter_available=1;
#endif
    fprintf(stderr, "[INTERP] guest interpreter %s (%s, %u SEH helpers)\n",
            interp_strict ? "strict" : "bridge", xlle_x86_interp_identity(), PILOT_SEH_HELPER_COUNT);
}
