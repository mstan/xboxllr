#include "native_paths.h"
#include <atomic>
#include <cstdint>
#include <cstring>
static std::atomic<uint64_t> hits[PILOT_PATH_COUNT];
static std::atomic<uint64_t> fallback[PILOT_PATH_COUNT][PILOT_PATH_REASON_COUNT];
static const char *names[]={"CPU_PROBE","DSP_DMA","DSP_GRAPH_OWNER","NATIVE_POLL_WAIT","GPU_MOVIE_UPLOAD","INPUT_REPLAY_OWNER"};
static const char *reasons[]={"unsupported-shape","isolated-dsp","session-dsp","unsupported-backend","resource-unavailable","scheduler-context"};
extern "C" void pilot_native_path_hit(unsigned path)
{ if(path<PILOT_PATH_COUNT)hits[path].fetch_add(1,std::memory_order_relaxed); }
extern "C" void pilot_native_path_fallback(unsigned path,unsigned reason)
{
    if(path>=PILOT_PATH_COUNT || reason>=PILOT_PATH_REASON_COUNT)return;
    if(!fallback[path][reason].fetch_add(1,std::memory_order_relaxed))
        fprintf(stderr,"[NATIVE PATH FALLBACK] %s: %s; original operation retained\n",names[path],reasons[reason]);
}
extern "C" void pilot_native_paths_report(FILE *file,const char *phase,int cpu_absent,
    unsigned poll_units,unsigned unknown_polls,int replay_selected)
{
#ifndef PILOT_MOVIE_GPU_SUPPORTED
    static std::atomic<bool> reported_backend;
    if(!reported_backend.exchange(true))pilot_native_path_fallback(PILOT_PATH_MOVIE,PILOT_PATH_BACKEND);
#endif
    fprintf(file,"[NATIVE PATH] {\"phase\":\"%s\",\"paths\":{",phase);
    for(unsigned p=0;p<PILOT_PATH_COUNT;++p) {
        uint64_t native=hits[p].load(std::memory_order_relaxed),total=0;
        for(unsigned r=0;r<PILOT_PATH_REASON_COUNT;++r)total+=fallback[p][r].load(std::memory_order_relaxed);
        const char *na=p==PILOT_PATH_CPU && cpu_absent && !native?"no-query-in-discovered-functions":
            p==PILOT_PATH_REPLAY && !replay_selected?"no-input-replay-selected":"";
        const char *status=*na?"not-applicable":native?"engaged":total?"guarded-fallback":
            !strcmp(phase,"startup")?"ready":"not-observed";
        fprintf(file,"%s\"%s\":{\"selected\":\"native\",\"status\":\"%s\",\"reason\":\"%s\",\"native\":%llu,\"fallbacks\":%llu,\"fallback_reasons\":{",
            p?",":"",names[p],status,na,(unsigned long long)native,(unsigned long long)total);
        for(unsigned r=0;r<PILOT_PATH_REASON_COUNT;++r)
            fprintf(file,"%s\"%s\":%llu",r?",":"",reasons[r],(unsigned long long)fallback[p][r].load(std::memory_order_relaxed));
        fprintf(file,"}");
        if(p==PILOT_PATH_POLL)fprintf(file,",\"qualified_units\":%u,\"unknown_shapes\":%u,\"declared_original_shapes\":%u",poll_units,unknown_polls,unknown_polls);
        fprintf(file,"}");
    }
    fprintf(file,"}}\n");fflush(file);
}
