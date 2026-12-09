/* Whole-picture provider plus a separate bounded job-prefix observation.
 * Shadow validation is an explicit review build. Player builds compile the
 * optional observation out; their provider remains the same native service. */
#include "movie_service.h"
#ifdef PILOT_MOVIE_BINDING
#include "pilot_movie_bindings.h"
#include "movie_native.inc"
#if defined(PILOT_COST_RING) && PILOT_COST_RING
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#ifndef __linux__
#include <io.h>
#endif
static struct {
    FILE *file;
    unsigned configured, records, sequence, selected, omitted, frames;
} movie_observation;
static SRWLOCK movie_observation_lock=SRWLOCK_INIT;
static FILE *movie_observation_create(const char *path)
{
    /* The Windows CRT used by the portable MinGW build does not implement
     * fopen's C11 x flag. Preserve exclusive creation at the descriptor API. */
#ifdef __linux__
    int descriptor=open(path,O_WRONLY|O_CREAT|O_EXCL,S_IRUSR|S_IWUSR);
    if(descriptor<0)return NULL;
    FILE *file=fdopen(descriptor,"wb");if(!file)close(descriptor);return file;
#else
    int descriptor=_open(path,_O_WRONLY|_O_CREAT|_O_EXCL|_O_BINARY,_S_IREAD|_S_IWRITE);
    if(descriptor<0)return NULL;
    FILE *file=_fdopen(descriptor,"wb");if(!file)_close(descriptor);return file;
#endif
}
static void movie_observation_finish(void)
{
    if(movie_observation.file) {
        fprintf(movie_observation.file,"{\"footer\":true,\"records\":%u,\"omitted\":%u,\"sequences\":%u}\n",
            movie_observation.records,movie_observation.omitted,movie_observation.sequence);
        fclose(movie_observation.file);movie_observation.file=NULL;
    }
}
static int movie_observation_enabled(void)
{
    AcquireSRWLockExclusive(&movie_observation_lock);
    if(!movie_observation.configured) {
        movie_observation.configured=1;
        const char *path=getenv("XLLE_PILOT_MOVIE_OBSERVE");
        if(path && *path) {
            movie_observation.file=movie_observation_create(path);
            if(!movie_observation.file) {
                fprintf(stderr,"[MOVIE OBSERVATION] exclusive create failed: %s\n",strerror(errno));
                stop("movie observation exclusive create failed",0);
            }
            fprintf(movie_observation.file,"{\"schema\":\"xboxllr.movie-job-observation.v2\",\"execution\":\"selected provider; original caller and queue bodies\",\"provider_id\":%u,\"record_bound\":512}\n",PILOT_MOVIE_PROVIDER);
            atexit(movie_observation_finish);
        }
    }
    int enabled=movie_observation.file!=NULL;
    ReleaseSRWLockExclusive(&movie_observation_lock);return enabled;
}
static int movie_observation_read(uint32_t address,void *data,unsigned bytes)
{
    /* Contiguous allocations own storage at their actual high physical alias;
     * low RAM is independent. The shared reader checks committed private RAM. */
    return inspect_guest_read(address,bytes,(unsigned char*)data);
}
static void movie_observation_words(FILE *file,uint32_t address,unsigned count)
{
    uint32_t words[52];
    if(count>52 || !address || !movie_observation_read(address,words,count*4)) {fputs("null",file);return;}
    fputc('[',file);for(unsigned i=0;i<count;++i)fprintf(file,"%s%u",i?",":"",words[i]);fputc(']',file);
}
static void movie_observation_record(unsigned role,unsigned returning,uint32_t sp,const uint32_t args[3],uint32_t result)
{
    AcquireSRWLockExclusive(&movie_observation_lock);
    FILE *file=movie_observation.file;
    if(!file || movie_observation.records>=512) {++movie_observation.omitted;ReleaseSRWLockExclusive(&movie_observation_lock);return;}
    if(role==PILOT_MOVIE_START && !returning) {++movie_observation.sequence;movie_observation.selected=0;movie_observation.frames=0;}
    int job=role==PILOT_MOVIE_HEADER || role==PILOT_MOVIE_PICTURE;
    if(job && movie_observation.selected>=24) {++movie_observation.omitted;ReleaseSRWLockExclusive(&movie_observation_lock);return;}
    if(job && returning)++movie_observation.selected;
    if(!job && role!=PILOT_MOVIE_START && role!=PILOT_MOVIE_STOP && movie_observation.selected>=24) {
        ++movie_observation.omitted;ReleaseSRWLockExclusive(&movie_observation_lock);return;
    }
    if(role==PILOT_MOVIE_GET_FRAME || role==PILOT_MOVIE_RELEASE_FRAME) {
        if(movie_observation.frames>=32) {++movie_observation.omitted;ReleaseSRWLockExclusive(&movie_observation_lock);return;}
        if(returning)++movie_observation.frames;
    }
    ++movie_observation.records;
    fprintf(file,"{\"record\":%u,\"sequence\":%u,\"role\":%u,\"returning\":%u,\"thread\":%u,\"entry_sp\":%u,\"eax\":%u,\"args\":[%u,%u,%u]",
        movie_observation.records,movie_observation.sequence,role,returning,current_thread_slot,sp,result,args[0],args[1],args[2]);
    if(job) {
        uint32_t state=args[0],stream=args[1],vtable=0,chunk[2]={0};
        movie_observation_read(stream,&vtable,4);
        fprintf(file,",\"state\":%u,\"stream\":%u,\"vtable\":%u,\"metadata\":",state,stream,vtable);
        movie_observation_words(file,state+0x1a8,13);
        fputs(",\"counters\":",file);movie_observation_words(file,state+0x1e4,3);
        fputs(",\"plane_bindings\":",file);movie_observation_words(file,state+0x1f0,20);
        fputs(",\"slice_state\":",file);movie_observation_words(file,state+0x12a0,6);
        fputs(",\"stream_words\":",file);movie_observation_words(file,stream,36);
        fputs(",\"vtable_words\":",file);movie_observation_words(file,vtable,12);
        uint32_t input[9]={0};
        if(movie_observation_read(stream,input,sizeof(input)) && input[3] &&
           input[6]<input[8] && input[7]>=0x80000000u && input[7]<0x84000000u) {
            unsigned char prefix[32];unsigned count=input[3]<32?input[3]:32;
            if(movie_observation_read(input[7]+input[6],prefix,count)) {
                fputs(",\"available_input_prefix\":\"",file);
                for(unsigned i=0;i<count;++i)fprintf(file,"%02x",prefix[i]);fputc('"',file);
            }
        }
        if(role==PILOT_MOVIE_PICTURE) {
            fputs(",\"job\":",file);movie_observation_words(file,args[2],12);
        }
        if(movie_observation_read(state+0x12a8,chunk,8) && chunk[0] && chunk[1]) {
            unsigned char prefix[32];unsigned count=chunk[1]<32?chunk[1]:32;
            if(movie_observation_read(chunk[0],prefix,count)) {
                fputs(",\"chunk_prefix\":\"",file);
                for(unsigned i=0;i<count;++i)fprintf(file,"%02x",prefix[i]);fputc('"',file);
            }
        }
    } else if(role==PILOT_MOVIE_GET_FRAME && returning && args[1]) {
        fputs(",\"public_frame\":",file);movie_observation_words(file,args[1],16);
    }
    fputs("}\n",file);fflush(file);
    ReleaseSRWLockExclusive(&movie_observation_lock);
}
#endif
void pilot_movie_call(unsigned role,void (*original)(void))
{
    if(role>=PILOT_MOVIE_COUNT || !original)stop("invalid original movie boundary",role);
    uint32_t args[3]={0},sp=g_esp;
    unsigned count=role==PILOT_MOVIE_HEADER || role==PILOT_MOVIE_GET_FRAME || role==PILOT_MOVIE_DECODE_PICTURE?2:
        role==PILOT_MOVIE_PICTURE?3:1;
    if(!movie_ram(sp+4,count*4,0))stop("movie arguments are unavailable",role);
    memcpy(args,(const void*)XBOX_PTR(sp+4),count*4);
#if defined(PILOT_COST_RING) && PILOT_COST_RING
    int observe=movie_observation_enabled();
    if(observe)movie_observation_record(role,0,sp,args,g_eax);
#endif
    movie_native_before(role,args);
    if(role==PILOT_MOVIE_DECODE_PICTURE) {
        struct MovieContext *context=PILOT_MOVIE_PROVIDER && movie_ram(args[0],0x12b8,0) && movie_stream_valid(args[1])?
            movie_context(args[0],args[1]):NULL;
        movie_native_picture(context,args[0],args[1],original);movie_context_release(context);
    } else original();
#if defined(PILOT_COST_RING) && PILOT_COST_RING
    if(observe)movie_observation_record(role,1,sp,args,g_eax);
#endif
}
#else
void pilot_movie_code_changed(uint32_t address,size_t bytes){(void)address;(void)bytes;}
void pilot_movie_report(const char *phase){(void)phase;}
#endif
