#pragma once
#include <stdint.h>
/* Player 1 controller selection, bindings and held-state policy through the
 * pinned recomp-input-core. This adapter owns only the Xbox gamepad report
 * (packed 18-byte payload) built from the core's per-action results; SDL
 * handles stay in input_sdl.c and guest XAPI/USB layouts in their adapters. */
enum PilotInputPolicySource {
    PILOT_INPUT_POLICY_KEYBOARD=1, /* host keyboard only */
    PILOT_INPUT_POLICY_GAMEPAD=2,  /* the controller model named by guid */
    PILOT_INPUT_POLICY_AUTO=3      /* keyboard plus the first available controller */
};
/* guid is the launcher's 32-digit SDL2 GUID for GAMEPAD and must be NULL
 * otherwise. Returns ERROR_INVALID_PARAMETER for a malformed selection and the
 * SDL backend's status when a controller source cannot start. */
uint32_t pilot_input_policy_open(enum PilotInputPolicySource source,const char *guid);
/* Populate a zeroed snapshot from the active player configuration. */
void pilot_input_policy_keys(uint8_t keys[256]);
/* keys: 256 host key states indexed by the active binding slots, or NULL when
 * no host key is down. Port 1 only; the caller owns port routing. */
uint32_t pilot_input_policy_state(const uint8_t keys[256],uint8_t report[18]);
uint32_t pilot_input_policy_caps(uint8_t report[18],uint8_t rumble[4]);
uint32_t pilot_input_policy_rumble(uint16_t left,uint16_t right);
void pilot_input_policy_close(void);
