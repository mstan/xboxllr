#ifndef PILOT_NATIVE_PATHS_H
#define PILOT_NATIVE_PATHS_H
#include <stdio.h>
#ifdef __cplusplus
extern "C" {
#endif
enum PilotNativePath { PILOT_PATH_CPU, PILOT_PATH_DMA, PILOT_PATH_GRAPH,
    PILOT_PATH_POLL, PILOT_PATH_MOVIE, PILOT_PATH_REPLAY, PILOT_PATH_COUNT };
enum PilotPathFallback { PILOT_PATH_SHAPE, PILOT_PATH_ISOLATED, PILOT_PATH_SESSION,
    PILOT_PATH_BACKEND, PILOT_PATH_RESOURCE, PILOT_PATH_SCHEDULER, PILOT_PATH_REASON_COUNT };
#ifdef PILOT_NATIVE_PATH_REPORT
void pilot_native_path_hit(unsigned path);
void pilot_native_path_fallback(unsigned path, unsigned reason);
void pilot_native_paths_report(FILE *file, const char *phase, int cpu_absent,
    unsigned poll_units, unsigned unknown_polls, int replay_selected);
#else
static inline void pilot_native_path_hit(unsigned path) {(void)path;}
static inline void pilot_native_path_fallback(unsigned path,unsigned reason) {(void)path;(void)reason;}
#endif
#ifdef __cplusplus
}
#endif
#endif
