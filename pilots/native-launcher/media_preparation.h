/* Same launcher-owned Python service process; shared UI owns the one job. */
#ifndef XBOXLLR_MEDIA_PREPARATION_H
#define XBOXLLR_MEDIA_PREPARATION_H
#include <map>
#if !defined(_WIN32)
#include <unistd.h>
#endif
#if !defined(RECOMP_LAUNCHER_HAS_SELECTION_PREPARATION)
#error "The pinned shared UI must support selection-time preparation"
#endif
namespace xboxllr_media_prepare {
inline std::string folder;
inline unsigned long owner=0;

inline void write(const char *name,const std::string &body) {
    auto root=std::filesystem::u8path(folder);
    auto target=root/name, temporary=root/(std::string(name)+".tmp");
    {std::ofstream file(temporary,std::ios::binary|std::ios::trunc);
     file<<body;file.close();if(!file)throw std::runtime_error("Cannot send game preparation request");}
    std::filesystem::rename(temporary,target);
}
inline bool read_line(std::istream &file,std::string &value) {
    if(!std::getline(file,value))return false;
    if(!value.empty() && value.back()=='\r')value.pop_back();
    return true;
}
inline std::map<std::string,std::string> read(const char *name,const char *header) {
    auto path=std::filesystem::u8path(folder)/name;
    if(!std::filesystem::is_regular_file(path) || std::filesystem::file_size(path)>32768)
        throw std::runtime_error("Invalid game preparation response");
#if defined(_WIN32)
    HANDLE handle=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                              NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    if(handle==INVALID_HANDLE_VALUE)throw std::runtime_error("Cannot read preparation response");
    LARGE_INTEGER length={};DWORD copied=0;std::string bytes;
    bool valid=GetFileSizeEx(handle,&length) && length.QuadPart>=0 && length.QuadPart<=32768;
    if(valid) {bytes.resize(static_cast<size_t>(length.QuadPart));
        valid=ReadFile(handle,bytes.data(),static_cast<DWORD>(bytes.size()),&copied,NULL) && copied==bytes.size();}
    CloseHandle(handle);if(!valid)throw std::runtime_error("Incomplete preparation response");
    std::istringstream file(bytes);
#else
    std::ifstream file(path,std::ios::binary);
#endif
    std::string line;
    if(!read_line(file,line) || line!=header)throw std::runtime_error("Invalid preparation response header");
    std::map<std::string,std::string> values;bool end=false;
    while(read_line(file,line)) {
        if(line=="end"){end=true;break;}
        auto words=fields(line);
        if(words.size()!=2 || !values.emplace(words[0],words[1]).second)
            throw std::runtime_error("Invalid preparation response field");
    }
    if(!end || read_line(file,line))throw std::runtime_error("Incomplete preparation response");
    return values;
}
inline int prepare(const char *source,char *output,size_t output_cap,
                   char *error,size_t error_cap,RecompLauncherCPrepareReportFn report,void *context) {
    bool cancelled=false,submitted=false;
#if defined(_WIN32)
    HANDLE parent=OpenProcess(SYNCHRONIZE,FALSE,owner);
    struct Close {HANDLE value;~Close(){if(value)CloseHandle(value);}} close{parent};
#endif
    auto alive=[&]() {
#if defined(_WIN32)
        return parent && WaitForSingleObject(parent,0)==WAIT_TIMEOUT;
#else
        return static_cast<unsigned long>(getppid())==owner;
#endif
    };
    auto idle=[&]() {auto root=std::filesystem::u8path(folder);
        return !std::filesystem::exists(root/"request") && !std::filesystem::exists(root/"request.processing");};
    auto cleanup_ack=[&]() {while(alive() && !idle())SDL_Delay(50);};
    try {
        if(folder.empty() || !owner)throw std::runtime_error("Game preparation service is unavailable");
        auto root=std::filesystem::u8path(folder);
        for(const char *name:{"progress","result","cancel"}) {
            auto path=root/name;
            if(std::filesystem::exists(path)) {
                if(!std::filesystem::is_regular_file(path))
                    throw std::runtime_error("Unexpected preparation handoff content");
                std::filesystem::remove(path);
            }
        }
        static unsigned long long sequence=0;
        const std::string identity=std::to_string(++sequence);
        write("request","xboxllr-media-prepare 1\nid "+identity+"\nsource "+hex(source)+"\nend\n");
        submitted=true;
        float progress=-1;std::string status="Checking game files";
        for(;;) {
            if(!alive())throw std::runtime_error("Game preparation service closed");
            if(std::filesystem::exists(root/"progress")) {
                auto update=read("progress","xboxllr-media-progress 1");
                if(update.at("id")!=identity)throw std::runtime_error("Preparation progress identity changed");
                progress=std::stof(update.at("progress"));status=unhex(update.at("status"));
            }
            if(report && !report(context,progress,status.c_str()) && !cancelled) {
                cancelled=true;write("cancel",identity+"\n");
            }
            if(std::filesystem::exists(root/"result")) {
                auto result=read("result","xboxllr-media-result 1");
                if(result.at("id")!=identity)throw std::runtime_error("Preparation result identity changed");
                if(cancelled || result.at("status")=="cancelled")
                    throw std::runtime_error("Game file preparation was cancelled.");
                if(result.at("status")!="ready")throw std::runtime_error(unhex(result.at("error")));
                auto selected=unhex(result.at("source"));
                if(selected.empty() || selected.size()>=output_cap)
                    throw std::runtime_error("Prepared game source path is invalid");
                cleanup_ack();
                std::snprintf(output,output_cap,"%s",selected.c_str());
                return 1;
            }
            if(idle() && !std::filesystem::exists(root/"result"))throw std::runtime_error("Game preparation service could not return its result");
            SDL_Delay(50);
        }
    } catch(const std::exception &failure) {
        if(submitted && alive()) {
            try {if(!idle() && !cancelled)write("cancel","cancel\n");cleanup_ack();}
            catch(const std::exception &) {}
        }
        std::snprintf(error,error_cap,"%s",failure.what());return 0;
    }
}
}
#endif
