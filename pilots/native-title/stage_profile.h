#ifndef PILOT_STAGE_PROFILE_H
#define PILOT_STAGE_PROFILE_H
#include <stdint.h>
#include <stdio.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Optional, aggregate attribution over source-swap bounds. No ring, listener
 * or per-frame file output is enabled in a player build. DSP runs on a worker:
 * its elapsed interval is not an exclusive partition of the title thread. */
void pilot_stage_source_swap(uint64_t source_swap);
uint64_t pilot_stage_dsp_begin(void);
void pilot_stage_dsp_end(uint64_t begin);
void pilot_stage_report(FILE *output);
#ifdef __cplusplus
}
#endif
#endif
