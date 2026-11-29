#ifndef PILOT_MOD_PACKAGES_H
#define PILOT_MOD_PACKAGES_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct PilotModPlan PilotModPlan;
struct PilotModMemoryHost {
    void *user;
    int (*validate)(void*,const char*,uint32_t,size_t);
    int (*read)(void*,const char*,uint32_t,void*,size_t);
    int (*write)(void*,const char*,uint32_t,const void*,size_t);
    int (*begin)(void*);
    void (*finish)(void*,int);
};
struct PilotModFileHost {
    void *user;
    /* Reads original file bytes for a guard spanning the caller's read. */
    int (*read_original)(void*,uint64_t,void*,size_t);
};
/* A resolved package plan contains data only. The engine retains the original
 * input identity; all byte mutations go through the shared guarded core. */
PilotModPlan *pilot_mod_plan_open(const char *path,const char *game,const char *original_sha256);
const char *pilot_mod_plan_error(const PilotModPlan*);
int pilot_mod_plan_apply(PilotModPlan*,const struct PilotModMemoryHost*);
int pilot_mod_plan_reapply_image(PilotModPlan*,const struct PilotModMemoryHost*,uint32_t,size_t);
int pilot_mod_plan_has_file_patches(const PilotModPlan*);
int pilot_mod_plan_has_operations(const PilotModPlan*);
/* Applies selected file patches to a completed read buffer, never to the file.
 * Relative paths are case-insensitive. Full expected-byte guards are checked
 * before any returned bytes change, including reads that split a patch. */
int pilot_mod_plan_patch_file(PilotModPlan*,const char*,uint64_t,void*,size_t,
                             const struct PilotModFileHost*,int *changed);
/* Call after the changed bytes reach guest RAM. Reports only differing byte
 * runs, relative to this read buffer, so unrelated compiled code stays native. */
int pilot_mod_plan_file_changed_ranges(PilotModPlan*,const char*,uint64_t,size_t,
                                      void*,void (*changed)(void*,size_t,size_t));
void pilot_mod_plan_destroy(PilotModPlan*);
#ifdef __cplusplus
}
#endif
#endif
