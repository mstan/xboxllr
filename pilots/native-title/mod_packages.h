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
/* A resolved package plan contains data only. The engine retains the original
 * input identity; all byte mutations go through the shared guarded core. */
PilotModPlan *pilot_mod_plan_open(const char *path,const char *game,const char *original_sha256);
const char *pilot_mod_plan_error(const PilotModPlan*);
int pilot_mod_plan_apply(PilotModPlan*,const struct PilotModMemoryHost*);
int pilot_mod_plan_reapply_image(PilotModPlan*,const struct PilotModMemoryHost*,uint32_t,size_t);
void pilot_mod_plan_destroy(PilotModPlan*);
#ifdef __cplusplus
}
#endif
#endif
