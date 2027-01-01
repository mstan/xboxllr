#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Build-selected audio transport. All failures propagate; no silent clock/output fallback. */
int32_t pilot_audio_open(void);
void pilot_audio_close(void);
int32_t pilot_audio_buffer_create(uint32_t bytes,unsigned channels,unsigned rate,unsigned bits,void **out);
void pilot_audio_buffer_destroy(void *buffer);
int32_t pilot_audio_buffer_copy(void *buffer,uint32_t offset,void *data,uint32_t bytes,int readback);
int32_t pilot_audio_buffer_play(void *buffer,int looping);
struct PilotAudioNotification {uint32_t offset;void *event;};
#ifdef PILOT_AUDIO_DSP
#ifndef PILOT_AUDIO_REFERENCE
/* Host layout is fixed for the lifetime of the opened device. */
int32_t pilot_audio_open_output(int allow_surround,int *surround_active);
#endif
/* Source remains mono PCM. The spatial submix runs after source resampling at
 * 48 kHz: front L/R, rear L/R, room and a separate direct mono send. */
#define PILOT_AUDIO_SPATIAL_CHANNELS 6
struct PilotAudioSpatialState {
    float taps[2][31],delay;
    float direct_pole,room_pole,frequency_ratio;
    float matrix[32*PILOT_AUDIO_SPATIAL_CHANNELS];
};
int32_t pilot_audio_buffer_spatial_create(uint32_t bytes,unsigned rate,unsigned bits,void **out);
int32_t pilot_audio_buffer_spatial(void *buffer,const struct PilotAudioSpatialState *state);
int32_t pilot_audio_mixbin_headroom(unsigned bin,uint32_t amount);
/* Borrows input references during the call; successful configuration owns
 * independent references until replaced or the voice is destroyed. */
int32_t pilot_audio_buffer_notifications(void *buffer,unsigned count,const struct PilotAudioNotification *positions);
int32_t pilot_audio_buffer_loop_region(void *buffer,uint32_t start,uint32_t bytes);
int32_t pilot_audio_buffer_mixbins(void *buffer,unsigned count,const uint32_t *bins,const int32_t *volumes);
/* Diagnostic tap of actual mixer input (32 channels) or GP output
 * (6 channels). Caller owns storage until end; production never enables it. */
int32_t pilot_audio_capture_begin(float *samples,uint32_t frames,int after_effects);
/* Diagnostic XAUDIO2 capture only: 1=all frames, 0=timeout, negative=failure. */
int32_t pilot_audio_capture_wait(uint32_t milliseconds);
uint32_t pilot_audio_capture_end(void);
#endif
int32_t pilot_audio_buffer_stop(void *buffer);
/* Ordinary Xbox Pause: 0 resumes, 1 pauses; source position/loop/queued data
 * survive. An inactive buffer returns the mode unchanged. Mode2 requires the
 * separate synchronized-playback owner and is not admitted by this interface. */
int32_t pilot_audio_buffer_pause(void *buffer,uint32_t mode);
int32_t pilot_audio_buffer_status(void *buffer,uint32_t *status);
int32_t pilot_audio_buffer_position(void *buffer,uint32_t *play,uint32_t *write);
int32_t pilot_audio_buffer_seek(void *buffer,uint32_t position);
int32_t pilot_audio_buffer_volume(void *buffer,int32_t volume);
int32_t pilot_audio_buffer_frequency(void *buffer,uint32_t frequency);
#ifdef PILOT_AUDIO_DSP
struct PilotDsp;
int32_t pilot_audio_effects_install(struct PilotDsp *graph);
struct PilotDspPatch;
int32_t pilot_audio_effects_patch(struct PilotDsp *graph,unsigned effect,unsigned count,const struct PilotDspPatch *patches);
#endif
#ifdef __cplusplus
}
#endif
