#ifndef PILOT_NATIVE_DEBUG_H
#define PILOT_NATIVE_DEBUG_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Elective localhost automation, shared by native titles. No listener exists
 * without an explicit port. Renderer calls remain on the graphics owner.
 * Development and QA builds link native_debug.cpp; player builds link
 * native_debug_player.c, which has no listener, review control or ring. */
int pilot_debug_start(const char *port);
/* Start whatever the build's environment requests: the development endpoint
 * (XLLE_PILOT_DEBUG_PORT) or, in player builds, an unattended run's still. */
int pilot_debug_start_configured(void);
int pilot_debug_active(void);
/* Owner-thread shutdown through the normal present/recording close path. */
int pilot_debug_quit_requested(void);
/* Review-only presentation pause is separate from coherent guest inspection.
 * The presentation owner keeps pumping events; audio supplies its real engine
 * barrier. No execution snapshot or serialization is implied. */
typedef int32_t (*PilotDebugReviewAudio)(int paused);
void pilot_debug_review_audio(PilotDebugReviewAudio);
int pilot_debug_review_present(int (*pump)(void));
/* Optional live, read-only observations. The runtime validates guest pages;
 * these are not atomic execution snapshots and never expose host addresses. */
typedef int (*PilotDebugReadMemory)(uint32_t address,void *data,uint32_t bytes);
void pilot_debug_memory_reader(PilotDebugReadMemory reader);
int pilot_debug_input(uint8_t pad[18]);
int pilot_debug_input_port(unsigned port,uint8_t pad[18]);
int pilot_debug_connected(unsigned port);
/* Consume a bounded requested client size on the window/graphics owner.
 * The TCP thread never touches a native window or the graphics context. */
int pilot_debug_take_client_size(uint32_t size[2]);
void pilot_debug_frame(void);
/* A snapshot is published only by the guest execution owner at an original
 * function entry. The provider must reject profiles with concurrent writers. */
typedef struct PilotDebugGuest {
    uint32_t pc, registers[8], register_mask, xmm[8][4], fs_base, tls_base, thread_slot;
    const char *xbe_sha256;
    unsigned coherent, has_tls;
} PilotDebugGuest;
typedef int (*PilotDebugRead)(uint32_t address,uint32_t bytes,unsigned char *output);
void pilot_debug_bind_guest(PilotDebugRead read);
int pilot_debug_guest_requested(uint32_t pc);
void pilot_debug_guest_checkpoint(const PilotDebugGuest *guest);
uint64_t pilot_debug_capture_requested(void);
void pilot_debug_capture_complete(uint64_t request,const unsigned char *rgba,
                                  unsigned width,unsigned height,int status);
#ifdef __cplusplus
}
#endif
#endif
