#include "mod_packages.h"
#include <array>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <atomic>
#include <algorithm>
#include <vector>
#define CHECK(v) do{if(!(v)){std::fprintf(stderr,"line %d: %s\n",__LINE__,#v);return 1;}}while(0)
using Bytes=std::array<unsigned char,16>;
static int original(void *u,uint64_t at,void *out,size_t size) {
    auto& bytes=*static_cast<Bytes*>(u);if(at>bytes.size()||size>bytes.size()-size_t(at))return 0;
    std::memcpy(out,bytes.data()+size_t(at),size);return 1;
}
static void changed_range(void *u,size_t offset,size_t bytes) {
    static_cast<std::vector<std::pair<size_t,size_t>>*>(u)->emplace_back(offset,bytes);
}
int main(int argc,char **argv) {
    CHECK(argc==3);Bytes source{};for(size_t i=0;i<source.size();++i)source[i]=static_cast<unsigned char>(i);
    auto open=[&](const char *name){return pilot_mod_plan_open((std::string(argv[1])+"/"+name+".plan").c_str(),"fixture",argv[2]);};
    auto expected=source;expected[4]=0xa4;expected[6]=0xa6;expected[12]=0xac;expected[13]=0xad;
    auto *plan=open("file-valid");CHECK(!pilot_mod_plan_error(plan)[0]);CHECK(pilot_mod_plan_has_file_patches(plan));
    PilotModFileHost host{&source,original};
    for(size_t count:{size_t(1),size_t(2),size_t(3),size_t(5),size_t(8),size_t(16)}) {
        Bytes result=source;
        for(size_t at=0;at<source.size();at+=count) {
            const size_t bytes=std::min(count,source.size()-at);int changed=-1;
            CHECK(pilot_mod_plan_patch_file(plan,"MEDIA\\Stages/Data.bin",at,result.data()+at,bytes,&host,&changed)==1);
        }
        CHECK(result==expected);
    }
    Bytes result=source;int changed=-1;
    CHECK(pilot_mod_plan_patch_file(plan,"other/file.bin",0,result.data(),result.size(),&host,&changed)==1);
    CHECK(result==source&&changed==0);
    std::vector<std::pair<size_t,size_t>> ranges;
    CHECK(pilot_mod_plan_file_changed_ranges(plan,"media/stages/data.bin",0,16,&ranges,changed_range)==1);
    CHECK((ranges==std::vector<std::pair<size_t,size_t>>{{4,1},{6,1},{12,2}}));
    ranges.clear();
    CHECK(pilot_mod_plan_file_changed_ranges(plan,"media/stages/data.bin",5,2,&ranges,changed_range)==1);
    CHECK((ranges==std::vector<std::pair<size_t,size_t>>{{1,1}}));
    std::atomic<bool> ok{true};
    auto read_many=[&] {for(unsigned n=0;n<64;++n){auto data=source;int touched=0;if(pilot_mod_plan_patch_file(plan,"media/stages/data.bin",0,data.data(),data.size(),&host,&touched)!=1||data!=expected||!touched)ok=false;}};
    std::thread one(read_many),two(read_many);one.join();two.join();CHECK(ok);pilot_mod_plan_destroy(plan);
    // The bad byte lies OUTSIDE the returned one-byte slice: the whole guard
    // must still fail before that slice is modified.
    plan=open("file-valid");source[7]^=1;unsigned char slice=source[4];changed=-1;
    CHECK(pilot_mod_plan_patch_file(plan,"media/stages/data.bin",4,&slice,1,&host,&changed)==0);
    CHECK(slice==source[4]&&changed==0);pilot_mod_plan_destroy(plan);source[7]^=1;
    // A later guard failure cannot leave an earlier patch partially applied.
    plan=open("file-valid");result=source;result[13]^=1;auto unchanged=result;
    CHECK(pilot_mod_plan_patch_file(plan,"media/stages/data.bin",0,result.data(),result.size(),&host,&changed)==0);
    CHECK(result==unchanged);pilot_mod_plan_destroy(plan);
    plan=open("file-disabled");CHECK(!pilot_mod_plan_error(plan)[0]);CHECK(!pilot_mod_plan_has_file_patches(plan));
    result=source;CHECK(pilot_mod_plan_patch_file(plan,"media/stages/data.bin",0,result.data(),result.size(),&host,&changed)==1);
    CHECK(result==source&&changed==0);pilot_mod_plan_destroy(plan);
    plan=open("file-large");unsigned char large[]={0x12,0x34};
    CHECK(pilot_mod_plan_patch_file(plan,"media/large.bin",UINT64_C(0x100000005),large,2,nullptr,&changed)==1);
    CHECK(large[0]==0x56&&large[1]==0x78&&changed==1);pilot_mod_plan_destroy(plan);
    for(const char *name:{"file-overlap","file-traversal","file-overflow","file-absolute"}) {
        plan=open(name);CHECK(pilot_mod_plan_error(plan)[0]);pilot_mod_plan_destroy(plan);
    }
    for(size_t i=0;i<source.size();++i)CHECK(source[i]==i);
    std::puts("file guards, split/cache-style reads, atomic rejection, disabling, path confinement, 64-bit offsets and concurrent reads passed");
    return 0;
}
