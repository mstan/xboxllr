#pragma once
#include <stddef.h>
#include <stdint.h>
#include <recomp_input.h>
/* Optional SDL2 controller backend for the pinned recomp-input-core. One owner
 * thread pumps SDL and owns every open standard-controller handle; callers get
 * copies of the latest standard snapshots (SDL standard button/axis indices).
 * Controller selection, bindings and input policy belong to the shared core
 * (input_policy.c). No SDL types cross this boundary; builds without SDL report
 * ERROR_NOT_SUPPORTED from start and no devices. */
uint32_t pilot_input_sdl_start(void);
/* Copies at most capacity snapshots; returns the number written. */
size_t pilot_input_sdl_devices(ri_device *out,size_t capacity);
/* Nonzero when the live backend instance can rumble. */
int pilot_input_sdl_has_rumble(uint32_t id);
/* Player 1's held motor request and its routed live instance (routed=0: none).
 * The owner thread applies it through the shared core's haptics context. */
void pilot_input_sdl_rumble(int routed,uint32_t id,uint16_t low,uint16_t high);
void pilot_input_sdl_shutdown(void);
