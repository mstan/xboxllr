#include "mod_packages.h"
#include <cstdio>
#include <cstring>
#include <array>
#include <string>
#define CHECK(v) do{if(!(v)){std::fprintf(stderr,"line %d: %s\n",__LINE__,#v);return 1;}}while(0)
struct Host {std::array<unsigned char,32> ram{};unsigned writes=0,commits=0,rollbacks=0;int fail=0;};
static int validate(void*,const char*,uint32_t at,size_t size){return at<32&&size<=32-at;}
static int read(void *u,const char*,uint32_t at,void *out,size_t size){std::memcpy(out,static_cast<Host*>(u)->ram.data()+at,size);return 1;}
static int write(void *u,const char*,uint32_t at,const void *data,size_t size){auto *h=static_cast<Host*>(u);std::memcpy(h->ram.data()+at,data,size);return ++h->writes!=static_cast<unsigned>(h->fail);}
static int begin(void *u){static_cast<Host*>(u)->writes=0;return 1;}
static void finish(void *u,int ok){auto *h=static_cast<Host*>(u);if(ok)++h->commits;else ++h->rollbacks;}
int main(int argc,char **argv){
    CHECK(argc==3);Host state;PilotModMemoryHost host{&state,validate,read,write,begin,finish};
    auto open=[&](const char *name){return pilot_mod_plan_open((std::string(argv[1])+"/"+name+".plan").c_str(),"fixture",argv[2]);};
    auto *plan=open("valid");CHECK(!pilot_mod_plan_error(plan)[0]);CHECK(pilot_mod_plan_apply(plan,&host)==1);
    CHECK(state.ram[1]==9&&state.ram[20]==8&&state.commits==1);
    state.ram.fill(0);CHECK(pilot_mod_plan_reapply_image(plan,&host,16,16)==1);CHECK(state.ram[1]==0&&state.ram[20]==8);pilot_mod_plan_destroy(plan);
    state.ram.fill(0);state.fail=2;plan=open("valid");CHECK(pilot_mod_plan_apply(plan,&host)==0);CHECK((state.ram==std::array<unsigned char,32>{}));CHECK(state.rollbacks==1);pilot_mod_plan_destroy(plan);state.fail=0;
    for(const char *name:{"bad-guard","alias-overlap","wrong-target","trailing","malformed"}){
        state.ram.fill(0);state.writes=0;plan=open(name);
        CHECK(pilot_mod_plan_error(plan)[0]||pilot_mod_plan_apply(plan,&host)==0);
        CHECK((state.writes==0&&state.ram==std::array<unsigned char,32>{}));pilot_mod_plan_destroy(plan);
    }
    std::puts("package target, guards, alias conflicts, rollback and deferred image replay passed");return 0;
}
