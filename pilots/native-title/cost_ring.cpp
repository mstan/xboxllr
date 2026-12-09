#include "cost_ring.h"
#include <array>
#include <mutex>
#include <sstream>
#include <charconv>
#include <vector>
#include <cstring>
#include <atomic>
#ifndef PILOT_SECTION_CLOCKS
#define PILOT_SECTION_CLOCKS 1
#endif
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#include <pthread.h>
#endif
static constexpr unsigned capacity=65536,query_capacity=4096;
#if PILOT_COST_RING
extern "C" {PILOT_COST_TLS PilotCostLocal pilot_cost_local;}
namespace {
struct Thread {
#ifdef _WIN32
    HANDLE handle=nullptr;
#else
    clockid_t clock{};
#endif
    uint64_t id=0,cpu=0,cycles=0;bool baseline=false;
};
struct Row {
    uint64_t sequence,swap,wall_ns,thread_cpu_ns[COST_ROLES],thread_cycles[COST_ROLES],thread_ids[COST_ROLES],write_faults,probe_cycles;
    int64_t section_ns;
    uint64_t section_probe_ns,section_observer_ns,section_changes,section_errors,section_unsupported,section_late_ns;
    uint64_t movie_identity,movie_revision,period_ns;
    unsigned flags,section_threads,section_open,section_overflow,movie_drawn,movie_picture,movie_format,movie_width,movie_height,present_interval;
    PilotCostTotals totals;
};
std::array<Row,capacity> ring{};
std::array<Thread,COST_ROLES> threads{};
std::mutex ring_mutex;
uint64_t sequence=0,previous_wall=0,previous_faults=0;
PilotCostTotals previous{};
struct SectionThread {
    uint64_t id=0,total=0,start=0,changes=0,observer=0,errors=0,cut_end=0,late_ns=0;
    std::atomic<uint64_t> pending{0};
    bool active=false,retired=false;
};
std::array<SectionThread,128> section_threads{};
static PILOT_COST_TLS SectionThread *section_local;
static PILOT_COST_TLS unsigned section_depth;
std::array<std::array<uint32_t,2>,4> section_ranges{};
unsigned section_range_count=0,section_count=0,section_overflow=0;
constexpr bool section_clock_enabled=PILOT_SECTION_CLOCKS!=0;
uint64_t section_unsupported=0,section_probe=0;
struct SectionSnapshot {uint64_t total=0,changes=0,observer=0,errors=0,unsupported=0,late_ns=0;unsigned open=0;};
SectionSnapshot previous_section{};
struct Movie {uint64_t identity=0,revision=0;unsigned drawn=0,format=0,width=0,height=0,hz=0,interval=0;} movie;
uint64_t previous_movie_identity=0,previous_movie_revision=0;

bool section_contains(uint32_t target) {
    for(unsigned i=0;i<section_range_count;++i)
        if(target>=section_ranges[i][0] && target<section_ranges[i][1])return true;
    return false;
}
SectionThread *section_thread() {
    if(section_local)return section_local;
    std::lock_guard<std::mutex> guard(ring_mutex);
    if(section_count==section_threads.size()){++section_overflow;return nullptr;}
    auto& t=section_threads[section_count++];
#ifdef _WIN32
    t.id=GetCurrentThreadId();
#else
    t.id=uint64_t(pthread_self());
#endif
    section_local=&t;return &t;
}
void section_set(bool active) {
    auto *t=section_local;
    if(!t && !active)return;
    if(!t)t=section_thread();
    if(!t || t->active==active)return;
    /* End before waiting for the observer lock. A swap can see that pending
     * endpoint, so observer contention is not charged to the old section. */
    const uint64_t stopped=pilot_cost_now();
    t->pending.store(stopped,std::memory_order_release);
    std::lock_guard<std::mutex> guard(ring_mutex);
    if(t->active && stopped>=t->start) {
        t->total+=stopped-t->start;
        /* Publication can race a swap if this thread is descheduled between
         * its clock read and atomic store. Preserve the correction, never an
         * unsigned wrap or a silently authoritative field assignment. */
        if(stopped<t->cut_end){t->late_ns+=t->cut_end-stopped;++t->errors;}
    }
    t->active=active;++t->changes;
    const uint64_t started=pilot_cost_now();
    t->observer+=started-stopped;t->start=started;
    t->pending.store(0,std::memory_order_release);
}
SectionSnapshot section_snapshot(uint64_t cut) {
    SectionSnapshot s;s.unsupported=section_unsupported;
    for(unsigned i=0;i<section_count;++i) {
        auto& t=section_threads[i];s.total+=t.total;s.changes+=t.changes;s.observer+=t.observer;s.errors+=t.errors;s.late_ns+=t.late_ns;
        if(t.active) {
            uint64_t end=t.pending.load(std::memory_order_acquire);
            if(!end || end>cut)end=cut;
            if(end>=t.start)s.total+=end-t.start;
            t.cut_end=end;
            ++s.open;
        }
    }
    return s;
}
uint64_t read_cpu(Thread& t,uint64_t& cycles) {
    cycles=0;
#ifdef _WIN32
    FILETIME a,b,k,u;ULONG64 c=0;
    if(!t.handle || !GetThreadTimes(t.handle,&a,&b,&k,&u) || !QueryThreadCycleTime(t.handle,&c))return 0;
    cycles=c;return ((uint64_t(k.dwHighDateTime)<<32|k.dwLowDateTime)+(uint64_t(u.dwHighDateTime)<<32|u.dwLowDateTime))*100;
#else
    timespec s{};if(!t.id || clock_gettime(t.clock,&s))return 0;
    cycles=uint64_t(s.tv_sec)*1000000000+s.tv_nsec;return cycles;
#endif
}
const char *roles[]={"title","xaudio2","dispatcher","interpolation","feeder"};
const char *waits[]={"pacing","poll","guest_sleep","present_retire","completion","flush","map_read","graphics_lock","audio_lock","callback","i3dl2"};
const char *works[]={"companion","external_packet"};
const char *counters[]={"guest_draws","host_draws","companion_draws","packets","group_exhaustion","vertex_upload_bytes","texture_upload_bytes","visibility_queries","readbacks","render_target_locks","critical_section_enters","kernel_calls","i3dl2_commits"};
const char *epochs[]={"present","clear","target","upload","readback","copy","visibility","capacity","admission","other"};
template<size_t N> void object(std::ostream& o,const char *key,const char *const (&names)[N],const uint64_t *values) {
    o<<",\""<<key<<"\":{";for(size_t i=0;i<N;++i){if(i)o<<',';o<<'"'<<names[i]<<"\":"<<values[i];}o<<'}';
}
}
extern "C" uint64_t pilot_cost_now(void) {
#ifdef _WIN32
    static const uint64_t frequency=[](){LARGE_INTEGER q;QueryPerformanceFrequency(&q);return uint64_t(q.QuadPart);}();
    LARGE_INTEGER q;QueryPerformanceCounter(&q);return uint64_t(q.QuadPart)/frequency*1000000000+uint64_t(q.QuadPart)%frequency*1000000000/frequency;
#else
    timespec s{};clock_gettime(CLOCK_MONOTONIC,&s);return uint64_t(s.tv_sec)*1000000000+s.tv_nsec;
#endif
}
extern "C" uint64_t pilot_cost_cycles(void) {
#ifdef _WIN32
    ULONG64 c=0;QueryThreadCycleTime(GetCurrentThread(),&c);return c;
#else
    timespec s{};clock_gettime(CLOCK_THREAD_CPUTIME_ID,&s);return uint64_t(s.tv_sec)*1000000000+s.tv_nsec;
#endif
}
extern "C" void pilot_cost_register(unsigned role) {
    if(role>=COST_ROLES)return;
    static PILOT_COST_TLS unsigned registered=0;
    if(registered&(1u<<role))return;
    if(role==COST_TITLE && !pilot_cost_local.probe_cycles) {
        /* Subtract the cycle read itself before weighting a sample by 64.
         * Otherwise a cheap service could inherit a full syscall per call.
         * Calibrate once, before the first complete source-swap interval. */
        uint64_t before=pilot_cost_cycles(),best=UINT64_MAX;
        for(unsigned i=0;i<32;++i){uint64_t now=pilot_cost_cycles(),delta=now-before;if(delta<best)best=delta;before=now;}
        pilot_cost_local.probe_cycles=best;
    }
    std::lock_guard<std::mutex> guard(ring_mutex);auto& t=threads[role];
#ifdef _WIN32
    const uint64_t id=GetCurrentThreadId();
    if(t.id!=id){if(t.handle)CloseHandle(t.handle);t=Thread{};
        t.handle=OpenThread(THREAD_QUERY_LIMITED_INFORMATION,FALSE,DWORD(id));t.id=id;}
#else
    t=Thread{};t.id=uint64_t(pthread_self());pthread_getcpuclockid(pthread_self(),&t.clock);
#endif
    registered|=1u<<role;
}
extern "C" void pilot_cost_section_configure(const uint32_t (*ranges)[2],unsigned count) {
    std::lock_guard<std::mutex> guard(ring_mutex);
    if(previous_wall || count>section_ranges.size()){++section_unsupported;return;}
    section_range_count=count;
    for(unsigned i=0;i<count;++i)section_ranges[i]={ranges[i][0],ranges[i][1]};
}
extern "C" void pilot_cost_start(void) {
    pilot_cost_register(COST_TITLE);
    std::lock_guard<std::mutex> guard(ring_mutex);
    if(section_clock_enabled) {
        section_probe=UINT64_MAX;
        /* Individual QPC reads can share a clock tick. Use the minimum batched
         * mean rather than reporting that quantization as a free clock read. */
        for(unsigned batch=0;batch<32;++batch) {
            const uint64_t before=pilot_cost_now();
            for(unsigned i=0;i<64;++i)(void)pilot_cost_now();
            const uint64_t per_read=(pilot_cost_now()-before)/65;
            if(per_read<section_probe)section_probe=per_read;
        }
    }
    for(auto& t:threads){uint64_t cycles=0;t.cpu=read_cpu(t,cycles);t.cycles=cycles;t.baseline=t.id!=0;}
    previous_wall=pilot_cost_now();
}
extern "C" unsigned pilot_cost_section_enter(void) {
    if(!section_clock_enabled)return 0;
    const unsigned parent=(section_depth++<<1)|(section_local && section_local->active);
    if(!section_range_count){std::lock_guard<std::mutex> guard(ring_mutex);++section_unsupported;return parent;}
    section_set(true);return parent;
}
extern "C" void pilot_cost_section_leave(unsigned parent) {
    if(!section_clock_enabled)return;
    const bool balanced=section_depth==(parent>>1)+1;
    section_depth=parent>>1;
    if(!section_local)return;
    if(!balanced || !section_local->active){std::lock_guard<std::mutex> guard(ring_mutex);++section_local->errors;}
    section_set((parent&1)!=0);
}
extern "C" unsigned pilot_cost_section_call_begin(uint32_t target) {
    if(!section_clock_enabled)return 0;
    if(!section_local || !section_local->active)return 0;
    if(section_contains(target))return 1;
    section_set(false);return 3;
}
extern "C" void pilot_cost_section_call_end(unsigned token) {
    if(!section_clock_enabled)return;
    const bool expected=token==1;
    if(section_local && section_local->active!=expected) {
        std::lock_guard<std::mutex> guard(ring_mutex);++section_local->errors;
    }
    section_set((token&1)!=0);
}
extern "C" unsigned pilot_cost_section_pause(void) {
    if(!section_clock_enabled)return 0;
    const unsigned token=section_local && section_local->active;section_set(false);return token;
}
extern "C" void pilot_cost_section_resume(unsigned token){if(section_clock_enabled)section_set(token!=0);}
extern "C" void pilot_cost_section_unsupported(uint32_t target) {
    if(!section_clock_enabled)return;
    if(section_contains(target)){std::lock_guard<std::mutex> guard(ring_mutex);++section_unsupported;}
}
extern "C" void pilot_cost_section_retire(void) {
    if(!section_clock_enabled)return;
    if(!section_local)return;
    if(section_local->active || section_depth){std::lock_guard<std::mutex> guard(ring_mutex);++section_local->errors;}
    section_set(false);
    section_depth=0;
    std::lock_guard<std::mutex> guard(ring_mutex);section_local->retired=true;
}
extern "C" unsigned pilot_cost_section_state(void){return section_clock_enabled?((section_depth<<1)|(section_local && section_local->active)):0;}
extern "C" void pilot_cost_section_nonlocal(unsigned destination) {
    if(!section_clock_enabled)return;
    if(destination || pilot_cost_section_state()) {
        std::lock_guard<std::mutex> guard(ring_mutex);++section_unsupported;
    }
    section_depth=destination>>1;section_set((destination&1)!=0);
}
extern "C" void pilot_cost_movie_draw(uint64_t identity,uint64_t revision,unsigned format,unsigned width,unsigned height) {
    std::lock_guard<std::mutex> guard(ring_mutex);
    movie.identity=identity;movie.revision=revision;movie.format=format;movie.width=width;movie.height=height;movie.drawn=1;
}
extern "C" void pilot_cost_present_metadata(unsigned hz,unsigned interval) {
    std::lock_guard<std::mutex> guard(ring_mutex);movie.hz=hz;movie.interval=interval;
}
extern "C" void pilot_cost_swap(uint64_t swap,uint64_t faults) {
    pilot_cost_register(COST_TITLE);
    std::lock_guard<std::mutex> guard(ring_mutex);
    const uint64_t wall=pilot_cost_now();
    Row row{};row.sequence=sequence+1;row.swap=swap;row.wall_ns=previous_wall?wall-previous_wall:0;
    row.probe_cycles=pilot_cost_local.probe_cycles;
    row.flags=(!previous_wall?1u:0u)|(pilot_cost_local.wait_depth?2u:0u);
    const auto section=section_snapshot(wall);
    row.section_ns=int64_t(section.total)-int64_t(previous_section.total);
    row.section_changes=section.changes-previous_section.changes;
    row.section_probe_ns=row.section_changes*2*section_probe;
    row.section_observer_ns=section.observer-previous_section.observer;
    row.section_errors=section.errors-previous_section.errors;
    row.section_unsupported=section.unsupported-previous_section.unsupported;
    row.section_late_ns=section.late_ns-previous_section.late_ns;
    row.section_threads=section_count;row.section_open=section.open;row.section_overflow=section_overflow;
    previous_section=section;
    row.movie_drawn=movie.drawn;row.movie_identity=movie.identity;row.movie_revision=movie.revision;
    row.movie_format=movie.format;row.movie_width=movie.width;row.movie_height=movie.height;
    row.movie_picture=movie.drawn && movie.revision &&
        (movie.identity!=previous_movie_identity || movie.revision!=previous_movie_revision);
    if(movie.drawn){previous_movie_identity=movie.identity;previous_movie_revision=movie.revision;}
    row.period_ns=movie.hz?1000000000/movie.hz:0;row.present_interval=movie.interval;
    movie.drawn=0;
    for(unsigned i=0;i<COST_ROLES;++i){auto& t=threads[i];uint64_t cycles=0,cpu=read_cpu(t,cycles);
        row.thread_ids[i]=t.id;
        if(t.baseline && cpu>=t.cpu && cycles>=t.cycles){row.thread_cpu_ns[i]=cpu-t.cpu;row.thread_cycles[i]=cycles-t.cycles;}
        t.baseline=cpu!=0;t.cpu=cpu;t.cycles=cycles;}
    /* All totals are arrays of uint64_t; copy/difference without racing TLS. */
    uint64_t now[sizeof(previous)/sizeof(uint64_t)],before[sizeof(previous)/sizeof(uint64_t)];
    static_assert(sizeof(now)==sizeof(previous));
    std::memcpy(now,&pilot_cost_local.total,sizeof(now));std::memcpy(before,&previous,sizeof(before));
    previous=pilot_cost_local.total;
    for(unsigned i=0;i<sizeof(now)/sizeof(uint64_t);++i)now[i]-=before[i];
    std::memcpy(&row.totals,now,sizeof(now));
    row.write_faults=faults-previous_faults;previous_faults=faults;previous_wall=wall;
    ring[sequence%capacity]=row;++sequence;
}
#endif
std::string pilot_cost_query(const std::string& args) {
    /* One read-only command: cost_ring [after_sequence [limit]]. Pagination
     * keeps serialization off the producer and reports overwritten history. */
    uint64_t after=0;unsigned limit=query_capacity;std::string a,b,extra;std::istringstream input(args);input>>a>>b;
    auto parse=[](const std::string& s,auto& n){auto r=std::from_chars(s.data(),s.data()+s.size(),n);return !s.empty() && r.ec==std::errc{} && r.ptr==s.data()+s.size();};
    if((!a.empty() && !parse(a,after)) || (!b.empty() && (!parse(b,limit)||!limit||limit>query_capacity)) || input>>extra)
        return "{\"ok\":false,\"error\":\"cost_ring [after_sequence [limit in 1..4096]]\"}\n";
#if PILOT_COST_RING
    std::vector<Row> copy(limit);uint64_t end,first,probe;unsigned count=0,regions=0,registered=0;
    std::array<uint64_t,128> section_ids{};
    {std::lock_guard<std::mutex> guard(ring_mutex);end=sequence;first=end>=capacity?end-capacity+1:1;
        probe=section_probe;regions=section_range_count;
        registered=section_count;for(unsigned i=0;i<registered;++i)section_ids[i]=section_threads[i].id;
        uint64_t begin=after>=end?end+1:(after+1<first?first:after+1);
        for(uint64_t s=begin;s<=end && count<limit;++s)copy[count++]=ring[(s-1)%capacity];}
    std::ostringstream o;o<<"{\"ok\":true,\"enabled\":true,\"capacity\":"<<capacity<<",\"first\":"<<first<<",\"latest\":"<<end
        <<",\"dropped\":"<<(after<first-1?first-1-after:0)<<",\"sample_weight\":64,\"flags\":\"1=no prior interval;2=unbalanced wait\",\"work_scope\":\"companion + external_packet are disjoint CPU estimates sampled at 1/64; broad guest/D3D/other attribution omitted for probe budget; lock waits exclude uncontended acquisitions\",\"unavailable\":[\"driver_thread_cpu\",\"gpu_timestamps\",\"readback_kinds\",\"session_lock_waits\",\"guest_d3d_other_work_split\"]"
        <<",\"section_regions\":"<<regions<<",\"section_clock_probe_floor_ns\":"<<probe
        <<",\"section_clock_enabled\":"<<(section_clock_enabled?"true":"false")
        <<",\"section_scope\":\"exclusive compiled PSGSFD00/I/B/P host elapsed ns on all observed OS threads; includes OS preemption; same-region calls keep one interval; foreign calls and known scheduler waits excluded; threads may overlap\""
        <<",\"section_probe_scope\":\"two minimum batched mean clock-read costs per transition; diagnostic estimate, not a guaranteed bound; reported separately, not subtracted from raw; observer_ns is measured transition bookkeeping excluded from raw; cheap marker/call overhead is not fully measured\""
        <<",\"movie_scope\":\"successful packed-YUV draw in this source-swap interval; picture is changed source texture identity/revision, not a final RGB hash or every Sofdec player state; revision zero is unknown; period is configured guest display period\""
        <<",\"section_thread_ids\":[";
    for(unsigned i=0;i<registered;++i){if(i)o<<',';o<<section_ids[i];}
    o<<"],\"rows\":[";
    for(unsigned i=0;i<count;++i){const auto& r=copy[i];if(i)o<<',';
        o<<"{\"sequence\":"<<r.sequence<<",\"swap\":"<<r.swap<<",\"wall_ns\":"<<r.wall_ns<<",\"flags\":"<<r.flags<<",\"probe_cycles\":"<<r.probe_cycles;
        o<<",\"section_ns\":"<<r.section_ns<<",\"section_probe_floor_ns\":"<<r.section_probe_ns
            <<",\"section_observer_ns\":"<<r.section_observer_ns<<",\"section_transitions\":"<<r.section_changes
            <<",\"section_errors\":"<<r.section_errors<<",\"section_unsupported\":"<<r.section_unsupported
            <<",\"section_late_correction_ns\":"<<r.section_late_ns<<",\"section_threads\":"<<r.section_threads
            <<",\"section_open\":"<<r.section_open<<",\"section_thread_overflow\":"<<r.section_overflow
            <<",\"movie_drawn\":"<<r.movie_drawn<<",\"movie_picture\":"<<r.movie_picture
            <<",\"movie_identity\":"<<r.movie_identity<<",\"movie_revision\":"<<r.movie_revision
            <<",\"movie_format\":"<<r.movie_format<<",\"movie_width\":"<<r.movie_width<<",\"movie_height\":"<<r.movie_height
            <<",\"period_ns\":"<<r.period_ns<<",\"present_interval\":"<<r.present_interval;
        object(o,"thread_cpu_ns",roles,r.thread_cpu_ns);object(o,"thread_cycles",roles,r.thread_cycles);object(o,"thread_ids",roles,r.thread_ids);
        object(o,"wait_ns",waits,r.totals.waits);object(o,"wait_cycles",waits,r.totals.wait_cycles);
        object(o,"sampled_cycles",works,r.totals.work+COST_COMPANION);object(o,"samples",works,r.totals.samples+COST_COMPANION);
        object(o,"counters",counters,r.totals.counters);object(o,"epoch_end",epochs,r.totals.epochs);
        o<<",\"write_watch_faults\":"<<r.write_faults<<",\"strip_capacity\":"<<r.totals.strip_capacity<<",\"strip_boundary\":"<<r.totals.strip_boundary<<'}';}
    o<<"]}\n";return o.str();
#else
    return "{\"ok\":true,\"enabled\":false,\"capacity\":65536,\"section_clock_enabled\":false,\"rows\":[]}\n";
#endif
}
