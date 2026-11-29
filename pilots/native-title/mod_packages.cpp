#include "mod_packages.h"
#include "recomp_mod.h"
#include <array>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <limits>
#include <cstring>

struct PilotModPatch {
    std::string space;
    uint32_t address;
    std::vector<uint8_t> expected,replacement;
};
struct PilotModPlan {
    rmod_context *core=nullptr;
    std::string game,original,error;
    std::vector<PilotModPatch> patches;
    const PilotModMemoryHost *host=nullptr;
    uint64_t section_start=0,section_end=0;
    ~PilotModPlan(){rmod_destroy(core);}
};
static bool unhex(const std::string& text,std::vector<uint8_t>& bytes) {
    if(text.empty() || text.size()%2 || text.size()>131072)return false;
    for(size_t i=0;i<text.size();i+=2){
        auto digit=[](char c)->int{return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;};
        int a=digit(text[i]),b=digit(text[i+1]);if(a<0||b<0)return false;
        bytes.push_back(static_cast<uint8_t>(a*16+b));
    }
    return true;
}
extern "C" PilotModPlan *pilot_mod_plan_open(const char *path,const char *game,const char *sha) {
    auto *p=new(std::nothrow) PilotModPlan;if(!p)return nullptr;
    try {
        if(!path||!game||!sha){p->error="Missing package-plan identity";return p;}
        p->game=game;p->original=sha;
        std::ifstream in(path,std::ios::binary);
        if(!in){p->error="Cannot read package plan";return p;}
        in.seekg(0,std::ios::end);auto size=in.tellg();
        if(size<=0 || size>8*1024*1024){p->error="Invalid package-plan size";return p;}
        std::string text(static_cast<size_t>(size),'\0');in.seekg(0);in.read(text.data(),size);
        if(!in || text.find('\0')!=std::string::npos){p->error="Invalid package-plan bytes";return p;}
        std::istringstream lines(text);std::string line;
        if(!std::getline(lines,line)||line!="xlle-package-plan 1"){p->error="Unsupported package plan";return p;}
        if(!std::getline(lines,line)||line!="target "+p->original){p->error="Package target does not match original image";return p;}
        std::vector<uint8_t> selection;
        if(!std::getline(lines,line)||line.rfind("selection ",0)!=0||!unhex(line.substr(10),selection)||selection.size()!=32)
            {p->error="Missing catalog selection identity";return p;}
        bool ended=false;
        while(std::getline(lines,line)) {
            if(line=="end"){ended=true;break;}
            std::istringstream fields(line);std::string tag,address,before,after,extra;PilotModPatch patch;
            if(!(fields>>tag>>patch.space>>address>>before>>after)||fields>>extra || tag!="patch" ||
               (patch.space!="ram"&&patch.space!="image") || p->patches.size()>=4096)
                {p->error="Invalid package patch";return p;}
            size_t used=0;auto at=std::stoull(address,&used,16);
            if(used!=address.size()||at>UINT32_MAX||!unhex(before,patch.expected)||!unhex(after,patch.replacement)||
               patch.expected.size()!=patch.replacement.size()||at+patch.expected.size()>UINT64_C(0x100000000))
                {p->error="Invalid package patch extent";return p;}
            patch.address=static_cast<uint32_t>(at);p->patches.push_back(std::move(patch));
        }
        if(!ended||std::getline(lines,line)){p->error="Incomplete package plan";return p;}
        std::array<uint8_t,32> hash{};rmod_sha256_bytes(text.data(),text.size(),hash.data());
        char identity[65];for(size_t i=0;i<32;++i)std::snprintf(identity+i*2,3,"%02x",hash[i]);
        p->core=rmod_create();
        if(!p->core || !rmod_bind_plan(p->core,game,sha,identity))p->error=p->core?rmod_error(p->core):"Cannot create shared mod core";
    } catch(const std::exception& e){p->error=e.what();} catch(...){p->error="Cannot load package plan";}
    return p;
}
extern "C" const char *pilot_mod_plan_error(const PilotModPlan *p){return p?p->error.c_str():"Cannot allocate package plan";}
static const char *patch_space(PilotModPlan *p,uint64_t at,size_t size) {
    for(const auto& patch:p->patches)if(patch.address==at&&patch.expected.size()==size)return patch.space.c_str();
    return nullptr;
}
extern "C" int pilot_mod_plan_apply(PilotModPlan *p,const PilotModMemoryHost *host) {
    if(!p||!p->error.empty()||!host||!host->validate||!host->read||!host->write||!host->begin||!host->finish)return 0;
    p->host=host;
    try {
        std::vector<rmod_patch> patches;
        for(const auto& patch:p->patches) {
            if(p->section_end && (patch.space!="image" || patch.address<p->section_start ||
               static_cast<uint64_t>(patch.address)+patch.expected.size()>p->section_end))continue;
            if(!host->validate(host->user,patch.space.c_str(),patch.address,patch.expected.size()))
                {p->error="Package patch is unavailable in this build or target range";return 0;}
            /* Image and RAM are aliases of one address space: normalize their
             * claims so the core catches conflicts between the two names. */
            patches.push_back({"ram",patch.address,patch.expected.data(),patch.replacement.data(),patch.expected.size()});
        }
        rmod_engine engine{};engine.user=p;engine.game_id=p->game.c_str();engine.original_image_sha256=p->original.c_str();
        engine.begin=[](void *u){auto *p=static_cast<PilotModPlan*>(u);return p->host->begin(p->host->user);};
        engine.read=[](void *u,const char*,uint64_t at,uint8_t *out,size_t size)->int{auto *p=static_cast<PilotModPlan*>(u);auto *space=patch_space(p,at,size);return space&&p->host->read(p->host->user,space,static_cast<uint32_t>(at),out,size);};
        engine.write=[](void *u,const char*,uint64_t at,const uint8_t *value,size_t size)->int{auto *p=static_cast<PilotModPlan*>(u);auto *space=patch_space(p,at,size);return space&&p->host->write(p->host->user,space,static_cast<uint32_t>(at),value,size);};
        engine.finish=[](void *u,int ok){auto *p=static_cast<PilotModPlan*>(u);p->host->finish(p->host->user,ok);};
        std::array<uint8_t,32> identity{};int result=rmod_apply(p->core,patches.data(),patches.size(),nullptr,0,&engine,identity.data());
        if(result!=1)p->error=rmod_error(p->core);
        else {std::fprintf(stderr,"[MOD PACKAGES] applied=%zu identity=",patches.size());for(auto byte:identity)std::fprintf(stderr,"%02x",byte);std::fputc('\n',stderr);}
        return result;
    }catch(const std::exception& e){p->error=e.what();return 0;}catch(...){p->error="Package activation failed";return 0;}
}
extern "C" int pilot_mod_plan_reapply_image(PilotModPlan *p,const PilotModMemoryHost *host,uint32_t address,size_t bytes) {
    if(!p)return 1;
    p->section_start=address;p->section_end=static_cast<uint64_t>(address)+bytes;
    int result=pilot_mod_plan_apply(p,host);p->section_start=p->section_end=0;return result;
}
extern "C" void pilot_mod_plan_destroy(PilotModPlan *p){delete p;}
