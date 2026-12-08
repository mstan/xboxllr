// Independent native-title adapter over xboxllr's shared TCP transport.
// PSX workflow reference: press/set_input/clear_input and presented screenshots.
#include "native_debug.h"
#include "cost_ring.h"
#include "obs/debug_server.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <sstream>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
std::atomic<bool> active{false};
std::atomic<uint64_t> frames{0},wanted{0};
std::atomic<uint64_t> requested_size{0};
std::mutex state_mutex;
std::condition_variable captured;
std::array<std::array<uint8_t,18>,4> input{};
std::array<Clock::time_point,4> input_until{};
std::array<uint64_t,4> input_sequence{},input_delivered{};
std::atomic<unsigned> connected_mask{1};
std::atomic<PilotDebugReadMemory> memory_reader{nullptr};
uint64_t sequence=0,delivered=0,capture_sequence=0,completed=0,capture_frame=0;
unsigned image_width=0,image_height=0;
int image_status=0;
std::vector<unsigned char> image;
std::atomic<bool> pause_requested{false};
std::atomic<bool> quit_requested{false};
std::atomic<bool> review_requested{false},review_paused{false};
std::atomic<PilotDebugReviewAudio> review_audio{nullptr};
std::mutex review_mutex;
std::condition_variable review_changed;
std::atomic<uint32_t> pause_pc{0};
std::condition_variable guest_changed;
PilotDebugGuest guest_state{};
PilotDebugRead guest_read=nullptr;
bool guest_paused=false,guest_rejected=false;
uint64_t guest_epoch=0;
std::unique_ptr<xlle::DebugServer> server; // Destroy before its mailbox owners.
std::string failure(const char *message) {return std::string("{\"ok\":false,\"error\":\"")+message+"\"}\n";}
bool number(const std::string& text,unsigned& value) {
    const auto result=std::from_chars(text.data(),text.data()+text.size(),value);
    return !text.empty() && result.ec==std::errc{} && result.ptr==text.data()+text.size();
}
bool number64(const std::string& text,uint64_t& value) {
    const auto result=std::from_chars(text.data(),text.data()+text.size(),value);
    return !text.empty() && result.ec==std::errc{} && result.ptr==text.data()+text.size();
}
std::string guest_snapshot(const std::string& args) {
    if(!args.empty())return failure("guest_snapshot takes no arguments");
    std::lock_guard<std::mutex> lock(state_mutex);
    if(!guest_paused || !pause_requested.load())return failure("guest is not paused at a coherent checkpoint");
    static const char *names[]={"eax","ecx","edx","ebx","esp","ebp","esi","edi"};
    std::ostringstream out;
    out<<"{\"ok\":true,\"snapshot\":"<<guest_epoch<<",\"point\":\"function-entry\",\"xbe_sha256\":\""<<guest_state.xbe_sha256
       <<"\",\"pc\":"<<guest_state.pc<<",\"entry_sp\":"<<guest_state.registers[4]<<",\"thread_slot\":"<<guest_state.thread_slot<<",\"registers\":{";
    bool comma=false;
    for(unsigned i=0;i<8;i++)if(guest_state.register_mask&(1u<<i)) {
        if(comma)out<<',';comma=true;out<<'"'<<names[i]<<"\":"<<guest_state.registers[i];
    }
    if(comma)out<<',';out<<"\"eip\":"<<guest_state.pc<<"},\"xmm\":[";
    for(unsigned i=0;i<8;i++) {
        if(i)out<<',';out<<'"';
        const auto *bytes=reinterpret_cast<const unsigned char *>(guest_state.xmm[i]);
        static const char digits[]="0123456789abcdef";
        for(unsigned j=0;j<16;j++)out<<digits[bytes[j]>>4]<<digits[bytes[j]&15];
        out<<'"';
    }
    out<<"],\"fs_base\":"<<guest_state.fs_base;
    if(guest_state.has_tls)out<<",\"tls\":{\"base\":"<<guest_state.tls_base<<'}';
    out<<"}\n";return out.str();
}
std::string pause_guest(const std::string& args) {
    if(review_requested.load())return failure("resume presentation review before guest inspection");
    uint32_t pc=0;
    if(!args.empty() && !number(args,pc))return failure("pause takes an optional decimal guest entry address");
    std::unique_lock<std::mutex> lock(state_mutex);
    if(!guest_read)return failure("guest inspection provider unavailable");
    if(guest_paused) {
        if(pc && guest_state.pc!=pc)return failure("resume before selecting another checkpoint");
        return "{\"ok\":true,\"paused\":true}\n";
    }
    guest_rejected=false;pause_pc.store(pc);pause_requested.store(true);
    if(!guest_changed.wait_for(lock,std::chrono::seconds(3),[]{return guest_paused || guest_rejected;})) {
        pause_requested.store(false);return failure("no matching guest checkpoint within 3 seconds");
    }
    if(guest_rejected)return failure("runtime cannot certify a coherent guest snapshot in this profile");
    return "{\"ok\":true,\"paused\":true}\n";
}
std::string resume_guest(const std::string& args) {
    if(!args.empty())return failure("resume takes no arguments");
    std::unique_lock<std::mutex> lock(state_mutex);
    pause_requested.store(false);guest_changed.notify_all();
    if(!guest_changed.wait_for(lock,std::chrono::seconds(3),[]{return !guest_paused;}))
        return failure("guest resume acknowledgement timed out");
    return "{\"ok\":true}\n";
}
std::string read_guest(const std::string& args) {
    std::istringstream input(args);std::string epoch_text,address_text,size_text,extra;
    input>>epoch_text>>address_text>>size_text;
    uint64_t epoch=0;unsigned address=0,bytes=0;
    if(input>>extra || !number64(epoch_text,epoch) || !number(address_text,address) ||
       !number(size_text,bytes) || !bytes || bytes>4096 || uint64_t(address)+bytes>0x100000000ull)
        return failure("read_guest needs snapshot, decimal address and bytes in 1..4096");
    std::lock_guard<std::mutex> lock(state_mutex);
    if(!guest_paused || !pause_requested.load() || epoch!=guest_epoch)return failure("guest snapshot expired or unavailable");
    std::vector<unsigned char> data(bytes);
    if(!guest_read || !guest_read(address,bytes,data.data()))return failure("guest range is unmapped, unsafe or unsupported");
    static const char digits[]="0123456789abcdef";std::string hex_data;hex_data.reserve(bytes*2);
    for(auto byte:data){hex_data+=digits[byte>>4];hex_data+=digits[byte&15];}
    return "{\"ok\":true,\"snapshot\":"+std::to_string(guest_epoch)+",\"address\":"+std::to_string(address)+",\"data\":\""+hex_data+"\"}\n";
}
int hex(char c) {return c>='0' && c<='9'?c-'0':c>='a' && c<='f'?c-'a'+10:c>='A' && c<='F'?c-'A'+10:-1;}
std::string status(const std::string& args) {
    if(!args.empty())return failure("status takes no arguments");
    std::lock_guard<std::mutex> lock(state_mutex);
    return "{\"ok\":true,\"protocol\":\"xboxllr.native-debug.v1\",\"frames\":"+std::to_string(frames.load())+
        ",\"input_sequence\":"+std::to_string(sequence)+",\"delivered_sequence\":"+std::to_string(delivered)+
        ",\"connected_mask\":"+std::to_string(connected_mask.load())+
        ",\"guest_provider\":"+(guest_read?"true":"false")+",\"guest_paused\":"+(guest_paused?"true":"false")+
        ",\"review_available\":"+(review_audio.load()?"true":"false")+
        ",\"review_paused\":"+(review_paused.load()?"true":"false")+
        ",\"input_active\":"+(std::any_of(input_until.begin(),input_until.end(),[](auto t){return Clock::now()<t;})?"true":"false")+"}\n";
}
std::string set_port_input(const std::string& args,unsigned port) {
    std::istringstream stream(args);std::string pad,lease,extra;stream>>pad>>lease;
    unsigned milliseconds=0;
    if(stream>>extra || pad.size()!=36 || !number(lease,milliseconds) || !milliseconds || milliseconds>5000)
        return failure("set_input needs 36 hex digits and lease_ms in 1..5000");
    std::array<uint8_t,18> next{};
    for(unsigned i=0;i<18;++i) {
        int high=hex(pad[i*2]),low=hex(pad[i*2+1]);
        if(high<0 || low<0)return failure("invalid gamepad hex");
        next[i]=static_cast<uint8_t>((high<<4)|low);
    }
    if(next[1])return failure("reserved digital button bits");
    std::lock_guard<std::mutex> lock(state_mutex);input[port]=next;
    input_until[port]=Clock::now()+std::chrono::milliseconds(milliseconds);input_sequence[port]=++sequence;
    connected_mask.fetch_or(1u<<port);
    return "{\"ok\":true,\"sequence\":"+std::to_string(sequence)+"}\n";
}
std::string set_input(const std::string& args) {return set_port_input(args,0);}
std::string set_input_port(const std::string& args) {
    auto space=args.find(' ');unsigned port=0;
    if(space==std::string::npos || !number(args.substr(0,space),port) || port>3)return failure("set_input_port needs port 0..3, gamepad hex and lease_ms");
    return set_port_input(args.substr(space+1),port);
}
std::string connect_input(const std::string& args) {
    unsigned mask=0;if(!number(args,mask) || mask>15 || !(mask&1))return failure("connect_input needs port mask 1..15 including Player 1");
    std::lock_guard<std::mutex> lock(state_mutex);
    for(unsigned port=0;port<4;port++)if(!(mask&(1u<<port))) {input[port].fill(0);input_until[port]={};}
    connected_mask.store(mask);return "{\"ok\":true}\n";
}
std::string clear_input(const std::string& args) {
    if(!args.empty())return failure("clear_input takes no arguments");
    std::lock_guard<std::mutex> lock(state_mutex);for(auto &pad:input)pad.fill(0);input_until={};
    return "{\"ok\":true}\n";
}
std::string resize(const std::string& args) {
    std::istringstream stream(args);std::string x,y,extra;stream>>x>>y;
    unsigned width=0,height=0;
    if(stream>>extra || !number(x,width) || !number(y,height) || width<64 || height<64 ||
       width>8192 || height>8192 || uint64_t(width)*height>16*1024*1024)
        return failure("resize needs client width/height in 64..8192, at most 16M pixels");
    requested_size.store((uint64_t(width)<<32)|height);
    return "{\"ok\":true,\"queued\":true}\n";
}
std::string base64(const std::vector<unsigned char>& bytes) {
    static const char alphabet[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string result;result.reserve(((bytes.size()+2)/3)*4);
    for(size_t i=0;i<bytes.size();i+=3) {
        unsigned value=unsigned(bytes[i])<<16;
        if(i+1<bytes.size())value|=unsigned(bytes[i+1])<<8;
        if(i+2<bytes.size())value|=bytes[i+2];
        result+=alphabet[value>>18];result+=alphabet[(value>>12)&63];
        result+=i+1<bytes.size()?alphabet[(value>>6)&63]:'=';
        result+=i+2<bytes.size()?alphabet[value&63]:'=';
    }
    return result;
}
std::string screenshot(const std::string& args) {
    if(!args.empty())return failure("screenshot takes no arguments");
    std::unique_lock<std::mutex> lock(state_mutex);
    const auto request=++capture_sequence;wanted.store(request);
    if(!captured.wait_for(lock,std::chrono::seconds(3),[&]{return completed==request;})) {
        wanted.store(0);return failure("no presented frame within 3 seconds");
    }
    if(image_status)return failure("presented GPU readback failed or unsupported");
    auto pixels=std::move(image);unsigned width=image_width,height=image_height;auto frame=capture_frame;
    lock.unlock();
    return "{\"ok\":true,\"surface\":\"presented\",\"format\":\"rgba8\",\"width\":"+std::to_string(width)+
        ",\"height\":"+std::to_string(height)+",\"frame\":"+std::to_string(frame)+",\"data\":\""+base64(pixels)+"\"}\n";
}
std::string read_memory(const std::string& args) {
    std::istringstream stream(args);std::string a,n,extra;stream>>a>>n;
    unsigned address=0,bytes=0;
    if(stream>>extra || !number(a,address) || !number(n,bytes) || !bytes || bytes>4096 ||
       address>=0x04000000u || bytes>0x04000000u-address)
        return failure("read_memory needs a decimal guest address and 1..4096 bytes within 64 MiB");
    auto reader=memory_reader.load();std::vector<unsigned char> data(bytes);
    if(!reader || !reader(address,data.data(),bytes))return failure("guest range is not readable");
    return "{\"ok\":true,\"address\":"+std::to_string(address)+",\"bytes\":"+std::to_string(bytes)+
        ",\"data\":\""+base64(data)+"\"}\n";
}
}
extern "C" void pilot_debug_memory_reader(PilotDebugReadMemory reader) {memory_reader.store(reader);}
extern "C" int pilot_debug_start(const char *port_text) {
    if(!port_text || !*port_text)return 0;
    unsigned port=0;if(!number(port_text,port) || !port || port>65535 || active.load())return 1;
    server=std::make_unique<xlle::DebugServer>();
    server->register_command("status",status);server->register_command("set_input",set_input);
    server->register_command("set_input_port",set_input_port);server->register_command("connect_input",connect_input);
    server->register_command("clear_input",clear_input);server->register_command("screenshot",screenshot);
    server->register_command("resize",resize);
    server->register_command("review_pause",[](const std::string& args) {
        if(!args.empty())return failure("review_pause takes no arguments");
        if(pause_requested.load())return failure("resume guest inspection before presentation review");
        if(!review_audio.load())return failure("native review audio barrier unavailable");
        review_requested.store(true);return std::string("{\"ok\":true,\"queued\":true}\n");
    });
    server->register_command("review_resume",[](const std::string& args) {
        if(!args.empty())return failure("review_resume takes no arguments");
        review_requested.store(false);review_changed.notify_all();
        return std::string("{\"ok\":true,\"queued\":true}\n");
    });
    server->register_command("quit",[](const std::string& args) {
        if(!args.empty())return failure("quit takes no arguments");
        quit_requested.store(true);pause_requested.store(false);guest_changed.notify_all();review_changed.notify_all();
        return std::string("{\"ok\":true,\"queued\":true}\n");
    });
    server->register_command("pause",pause_guest);server->register_command("resume",resume_guest);
    server->register_command("guest_snapshot",guest_snapshot);server->register_command("read_guest",read_guest);
    server->register_command("read_memory",read_memory);
    server->register_command("cost_ring",pilot_cost_query);
    if(!server->start(static_cast<uint16_t>(port))) {
        std::fprintf(stderr,"[NATIVE TCP] %s\n",server->last_error().c_str());server.reset();return 1;
    }
    active.store(true);std::fprintf(stderr,"[NATIVE TCP] listening on 127.0.0.1:%u; leased input and on-demand presented GPU screenshots\n",port);
    return 0;
}
extern "C" int pilot_debug_start_configured(void) {return pilot_debug_start(std::getenv("XLLE_PILOT_DEBUG_PORT"));}
extern "C" int pilot_debug_active(void) {return active.load();}
extern "C" int pilot_debug_quit_requested(void) {return quit_requested.load();}
extern "C" void pilot_debug_review_audio(PilotDebugReviewAudio barrier) {review_audio.store(barrier);}
extern "C" int pilot_debug_review_present(int (*pump)(void)) {
    if(!review_requested.load())return 0;
    auto audio=review_audio.load();
    if(!audio || audio(1)<0)return -1;
    review_paused.store(true);
    while(review_requested.load() && !quit_requested.load()) {
        if(pump && pump()) {quit_requested.store(true);break;}
        std::unique_lock<std::mutex> lock(review_mutex);
        review_changed.wait_for(lock,std::chrono::milliseconds(5),[]{return !review_requested.load() || quit_requested.load();});
    }
    if(!quit_requested.load() && audio(0)<0)return -1;
    review_paused.store(false);
    return quit_requested.load()?1:0;
}
extern "C" void pilot_debug_bind_guest(PilotDebugRead read) {
    std::lock_guard<std::mutex> lock(state_mutex);guest_read=read;
}
extern "C" int pilot_debug_guest_requested(uint32_t pc) {
    return pause_requested.load() && active.load() && (!pause_pc.load() || pause_pc.load()==pc);
}
extern "C" void pilot_debug_guest_checkpoint(const PilotDebugGuest *guest) {
    if(!guest || !pilot_debug_guest_requested(guest->pc))return;
    std::unique_lock<std::mutex> lock(state_mutex);
    if(!pause_requested.load() || guest_paused)return;
    if(!guest->coherent || !guest->xbe_sha256 || std::strlen(guest->xbe_sha256)!=64 ||
       !std::all_of(guest->xbe_sha256,guest->xbe_sha256+64,[](char c){return (c>='0' && c<='9') || (c>='a' && c<='f');})) {
        guest_rejected=true;pause_requested.store(false);guest_changed.notify_all();return;
    }
    guest_state=*guest;++guest_epoch;guest_paused=true;guest_changed.notify_all();
    guest_changed.wait(lock,[]{return !pause_requested.load();});
    guest_paused=false;guest_changed.notify_all();
}
extern "C" int pilot_debug_connected(unsigned port) {return active.load() && port<4 && (connected_mask.load()&(1u<<port));}
extern "C" int pilot_debug_take_client_size(uint32_t size[2]) {
    if(!size || !active.load())return 0;
    const auto requested=requested_size.exchange(0);
    if(!requested)return 0;
    size[0]=uint32_t(requested>>32);size[1]=uint32_t(requested);return 1;
}
extern "C" int pilot_debug_input(uint8_t pad[18]) {return pilot_debug_input_port(0,pad);}
extern "C" int pilot_debug_input_port(unsigned port,uint8_t pad[18]) {
    if(!pilot_debug_connected(port) || !pad)return 0;
    std::lock_guard<std::mutex> lock(state_mutex);
    if(Clock::now()>=input_until[port])return 0;
    std::memcpy(pad,input[port].data(),input[port].size());
    if(input_delivered[port]!=input_sequence[port]) {
        input_delivered[port]=input_sequence[port];delivered=std::max(delivered,input_sequence[port]);
        std::fprintf(stderr,"[NATIVE TCP INPUT] delivered=%llu port=%u pad=",static_cast<unsigned long long>(input_delivered[port]),port);
        for(auto byte:input[port])std::fprintf(stderr,"%02x",byte);std::fputc('\n',stderr);
    }
    return 1;
}
extern "C" void pilot_debug_frame(void) {if(active.load())++frames;}
extern "C" uint64_t pilot_debug_capture_requested(void) {return wanted.load();}
extern "C" void pilot_debug_capture_complete(uint64_t request,const unsigned char *rgba,unsigned width,unsigned height,int result) {
    std::lock_guard<std::mutex> lock(state_mutex);
    if(!request || wanted.load()!=request)return;
    const uint64_t bytes=uint64_t(width)*height*4;
    if(!result && (!rgba || !width || !height || bytes>64*1024*1024))result=1;
    image.clear();if(!result)image.assign(rgba,rgba+static_cast<size_t>(bytes));
    image_width=width;image_height=height;image_status=result;capture_frame=frames.load()+1;
    completed=request;wanted.store(0);captured.notify_one();
}
