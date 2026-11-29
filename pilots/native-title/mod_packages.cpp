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
#include <algorithm>
#include <mutex>
#include <new>

struct PilotModPatch {
    std::string space;
    uint32_t address;
    std::vector<uint8_t> expected,replacement;
};
struct PilotModFilePatch {
    std::string path;
    uint64_t offset;
    std::vector<uint8_t> expected,replacement;
};
struct PilotModPlan {
    rmod_context *core=nullptr;
    std::string game,original,error;
    std::vector<PilotModPatch> patches;
    std::vector<PilotModFilePatch> files;
    std::mutex mutex;
    const PilotModMemoryHost *host=nullptr;
    uint64_t section_start=0,section_end=0;
    ~PilotModPlan(){rmod_destroy(core);}
};
static bool normalize_file_path(std::string& path) {
    if(path.empty() || path.size()>1023 || path.front()=='/' || path.front()=='\\')return false;
    size_t start=0;
    for(size_t i=0;i<=path.size();++i) {
        if(i<path.size()) {
            unsigned char c=static_cast<unsigned char>(path[i]);
            if(c<32 || c>=127 || c==':' || c=='*' || c=='?')return false;
            if(c=='\\')path[i]='/';
            else if(c>='A'&&c<='Z')path[i]=static_cast<char>(c+('a'-'A'));
        }
        if(i==path.size() || path[i]=='/') {
            auto component=path.substr(start,i-start);
            if(component.empty() || component=="." || component==".." ||
               component.back()=='.' || component.back()==' ')return false;
            start=i+1;
        }
    }
    return true;
}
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
            if(!(fields>>tag>>patch.space>>address>>before>>after)||fields>>extra)
                {p->error="Invalid package patch";return p;}
            if(tag=="file") {
                PilotModFilePatch file;std::vector<uint8_t> path;
                size_t used=0;file.offset=std::stoull(address,&used,16);
                if(used!=address.size() || !unhex(patch.space,path))
                    {p->error="Invalid file patch path or offset";return p;}
                file.path.assign(path.begin(),path.end());
                if(!normalize_file_path(file.path) || !unhex(before,file.expected) || !unhex(after,file.replacement) ||
                   file.expected.size()!=file.replacement.size() || file.offset>uint64_t(INT64_MAX)-file.expected.size() ||
                   p->patches.size()+p->files.size()>=4096)
                    {p->error="Invalid file patch extent or path";return p;}
                p->files.push_back(std::move(file));continue;
            }
            if(tag!="patch" || (patch.space!="ram"&&patch.space!="image") || p->patches.size()+p->files.size()>=4096)
                {p->error="Invalid package patch";return p;}
            size_t used=0;auto at=std::stoull(address,&used,16);
            if(used!=address.size()||at>UINT32_MAX||!unhex(before,patch.expected)||!unhex(after,patch.replacement)||
               patch.expected.size()!=patch.replacement.size()||at+patch.expected.size()>UINT64_C(0x100000000))
                {p->error="Invalid package patch extent";return p;}
            patch.address=static_cast<uint32_t>(at);p->patches.push_back(std::move(patch));
        }
        if(!ended||std::getline(lines,line)){p->error="Incomplete package plan";return p;}
        std::sort(p->files.begin(),p->files.end(),[](const auto& a,const auto& b){return a.path<b.path || (a.path==b.path&&a.offset<b.offset);});
        for(size_t i=1;i<p->files.size();++i) {
            const auto& a=p->files[i-1];const auto& b=p->files[i];
            if(a.path==b.path && a.offset+a.expected.size()>b.offset)
                {p->error="Conflicting file patch ranges";return p;}
        }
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
static int apply_memory(PilotModPlan *p,const PilotModMemoryHost *host) {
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
extern "C" int pilot_mod_plan_apply(PilotModPlan *p,const PilotModMemoryHost *host) {
    if(!p)return 0;
    std::lock_guard<std::mutex> lock(p->mutex);
    return apply_memory(p,host);
}
extern "C" int pilot_mod_plan_reapply_image(PilotModPlan *p,const PilotModMemoryHost *host,uint32_t address,size_t bytes) {
    if(!p)return 1;
    std::lock_guard<std::mutex> lock(p->mutex);
    p->section_start=address;p->section_end=static_cast<uint64_t>(address)+bytes;
    int result=apply_memory(p,host);p->section_start=p->section_end=0;return result;
}
extern "C" int pilot_mod_plan_has_file_patches(const PilotModPlan *p){return p&&!p->files.empty();}
extern "C" int pilot_mod_plan_has_operations(const PilotModPlan *p){return p&&(!p->patches.empty()||!p->files.empty());}
extern "C" int pilot_mod_plan_file_changed_ranges(PilotModPlan *p,const char *path,uint64_t offset,size_t size,
                                                   void *user,void (*changed)(void*,size_t,size_t)) {
    if(!p || !changed)return 0;
    std::lock_guard<std::mutex> lock(p->mutex);
    try {
        std::string normalized=path?path:"";
        if(!normalize_file_path(normalized)||size>uint64_t(INT64_MAX)||offset>uint64_t(INT64_MAX)-size)
            {p->error="Invalid file patch visibility range";return 0;}
        for(const auto& patch:p->files) {
            const auto end=patch.offset+patch.expected.size();
            if(patch.path!=normalized || patch.offset>=offset+size || offset>=end)continue;
            size_t i=size_t(std::max(patch.offset,offset)-patch.offset);
            const size_t count=size_t(std::min(end,offset+size)-patch.offset);
            while(i<count) {
                while(i<count && patch.expected[i]==patch.replacement[i])++i;
                const size_t start=i;
                while(i<count && patch.expected[i]!=patch.replacement[i])++i;
                if(i>start)changed(user,size_t(patch.offset+start-offset),i-start);
            }
        }
        return 1;
    }catch(const std::exception& e){p->error=e.what();return 0;}catch(...){p->error="File patch visibility failed";return 0;}
}
extern "C" int pilot_mod_plan_patch_file(PilotModPlan *p,const char *path,uint64_t offset,void *buffer,size_t size,
                                          const PilotModFileHost *host,int *changed) {
    if(changed)*changed=0;
    if(!p)return 1;
    std::lock_guard<std::mutex> lock(p->mutex);
    if(!p->error.empty())return 0;
    try {
        std::string normalized=path?path:"";
        if(!normalize_file_path(normalized) || (!buffer&&size) || size>uint64_t(INT64_MAX) || offset>uint64_t(INT64_MAX)-size)
            {p->error="Invalid file read for package patches";return 0;}
        struct Buffer {uint8_t *bytes;size_t size;} output{static_cast<uint8_t*>(buffer),size};
        std::vector<rmod_patch> patches;bool different=false;
        for(const auto& patch:p->files) {
            const auto end=patch.offset+patch.expected.size();
            if(patch.path!=normalized || patch.offset>=offset+size || offset>=end)continue;
            const auto start=std::max(patch.offset,offset),finish=std::min(end,offset+size);
            if(patch.offset>=offset && end<=offset+size) {
                if(std::memcmp(output.bytes+size_t(patch.offset-offset),patch.expected.data(),patch.expected.size()))
                    {p->error="File patch expected bytes differ: "+normalized;return 0;}
            } else {
                std::vector<uint8_t> original(patch.expected.size());
                if(!host || !host->read_original || !host->read_original(host->user,patch.offset,original.data(),original.size()))
                    {p->error="Cannot validate complete file patch guard: "+normalized;return 0;}
                if(original!=patch.expected){p->error="File patch expected bytes differ: "+normalized;return 0;}
            }
            const size_t skip=size_t(start-patch.offset),count=size_t(finish-start),at=size_t(start-offset);
            patches.push_back({"file",at,patch.expected.data()+skip,patch.replacement.data()+skip,count});
            different=different||std::memcmp(output.bytes+at,patch.replacement.data()+skip,count)!=0;
        }
        if(patches.empty())return 1;
        rmod_engine engine{};engine.user=&output;engine.game_id=p->game.c_str();engine.original_image_sha256=p->original.c_str();
        engine.begin=[](void*){return 1;};engine.finish=[](void*,int){};
        engine.read=[](void *u,const char*,uint64_t at,uint8_t *out,size_t bytes)->int{
            auto *b=static_cast<Buffer*>(u);if(at>b->size||bytes>b->size-size_t(at))return 0;
            std::memcpy(out,b->bytes+size_t(at),bytes);return 1;};
        engine.write=[](void *u,const char*,uint64_t at,const uint8_t *value,size_t bytes)->int{
            auto *b=static_cast<Buffer*>(u);if(at>b->size||bytes>b->size-size_t(at))return 0;
            std::memcpy(b->bytes+size_t(at),value,bytes);return 1;};
        std::array<uint8_t,32> identity{};
        int result=rmod_apply(p->core,patches.data(),patches.size(),nullptr,0,&engine,identity.data());
        if(result!=1)p->error=rmod_error(p->core);
        else if(changed)*changed=different?1:0;
        return result;
    }catch(const std::exception& e){p->error=e.what();return 0;}catch(...){p->error="File patch failed";return 0;}
}
extern "C" void pilot_mod_plan_destroy(PilotModPlan *p){delete p;}
