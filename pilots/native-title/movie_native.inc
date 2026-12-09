/* One host MPEG-1 picture producer. The original Sofdec server owns demux,
 * audio, frame allocation/reordering, timestamps, conversion and presentation. */
#include "movie_decoder.h"
#ifndef PILOT_MOVIE_PROVIDER
#define PILOT_MOVIE_PROVIDER 1
#endif
enum MovieDecline {MOVIE_PROGRAM,MOVIE_MEMORY,MOVIE_STREAM,MOVIE_CAPACITY,
    MOVIE_INPUT,MOVIE_FORMAT,MOVIE_DECODE,MOVIE_POSITION,MOVIE_REASONS};
static const char *movie_reason_names[]={"modified-program","memory","stream-layout","capacity",
    "incomplete-input","format","decoder","source-position"};
static struct {
    uint64_t jobs,native,reference,control,decoded,compared,mismatches,byte_mismatches;
    uint64_t declines[MOVIE_REASONS],resets;
    unsigned max_rgb,max_y,max_cb,max_cr;
} movie_native_stats;
#define MOVIE_STAT_ADD(member) InterlockedIncrement64((volatile LONG64*)&movie_native_stats.member)
struct MovieContext {
    uint32_t state,stream,last_counter;
    uint64_t position,fed;
    PilotMovieDecoder *decoder;
    unsigned disabled,initialized,active,reset_pending;
};
static struct MovieContext movie_contexts[8];
static int movie_native_registered;
static volatile LONG movie_program_modified;
static SRWLOCK movie_context_lock=SRWLOCK_INIT;
void pilot_movie_code_changed(uint32_t address,size_t bytes)
{
    uint64_t end=(uint64_t)address+bytes;
    if(InterlockedCompareExchange(&movie_program_modified,0,0))return;
    for(unsigned i=0;i<sizeof(pilot_movie_program_regions)/sizeof(pilot_movie_program_regions[0]);++i)
        if(address<pilot_movie_program_regions[i][1] && end>pilot_movie_program_regions[i][0]) {
            if(InterlockedExchange(&movie_program_modified,1))return;MOVIE_STAT_ADD(declines[MOVIE_PROGRAM]);
            fprintf(stderr,"[MPEG DECLINE] modified decoder program; original mod-aware execution retained\n");return;
        }
}
static int movie_ram(uint32_t address,size_t bytes,int write)
{
    uint64_t end_address=(uint64_t)address+bytes;
    if(!address || !bytes || end_address>0x84000000ull ||
       (address<0x80000000u && end_address>0x80000000ull))return 0;
    uintptr_t cursor=(uintptr_t)XBOX_PTR(address),end=cursor+bytes;
    while(cursor<end) {
        MEMORY_BASIC_INFORMATION info;
        if(!VirtualQuery((void*)cursor,&info,sizeof(info)) || info.State!=MEM_COMMIT || info.Type!=MEM_PRIVATE ||
           info.Protect&(PAGE_GUARD|PAGE_NOACCESS))return 0;
        DWORD access=info.Protect&255;
        if(write && access!=PAGE_READWRITE && access!=PAGE_WRITECOPY &&
           access!=PAGE_EXECUTE_READWRITE && access!=PAGE_EXECUTE_WRITECOPY)return 0;
        if(!write && access!=PAGE_READONLY && access!=PAGE_READWRITE && access!=PAGE_WRITECOPY &&
           access!=PAGE_EXECUTE_READ && access!=PAGE_EXECUTE_READWRITE && access!=PAGE_EXECUTE_WRITECOPY)return 0;
        uintptr_t next=(uintptr_t)info.BaseAddress+info.RegionSize;if(next<=cursor)return 0;cursor=next;
    }
    return 1;
}
static void movie_context_clear(struct MovieContext *context)
{
    pilot_movie_decoder_destroy(context->decoder);memset(context,0,sizeof(*context));
}
static void movie_native_finish(void)
{for(unsigned i=0;i<8;++i)movie_context_clear(movie_contexts+i);}
static struct MovieContext *movie_context(uint32_t state,uint32_t stream)
{
    AcquireSRWLockExclusive(&movie_context_lock);
    struct MovieContext *empty=NULL;
    for(unsigned i=0;i<8;++i) {
        struct MovieContext *context=movie_contexts+i;
        if(context->state==state && context->stream==stream) {
            if(context->active){ReleaseSRWLockExclusive(&movie_context_lock);return NULL;}
            context->active=1;ReleaseSRWLockExclusive(&movie_context_lock);return context;
        }
        if(!context->state && !empty)empty=context;
    }
    if(!empty){ReleaseSRWLockExclusive(&movie_context_lock);return NULL;}
    empty->state=state;empty->stream=stream;empty->decoder=pilot_movie_decoder_create();
    if(!empty->decoder){movie_context_clear(empty);ReleaseSRWLockExclusive(&movie_context_lock);return NULL;}
    empty->active=1;
    if(!movie_native_registered){movie_native_registered=1;atexit(movie_native_finish);}
    ReleaseSRWLockExclusive(&movie_context_lock);return empty;
}
static void movie_context_release(struct MovieContext *context)
{
    if(!context)return;
    AcquireSRWLockExclusive(&movie_context_lock);
    context->active=0;if(context->reset_pending)movie_context_clear(context);
    ReleaseSRWLockExclusive(&movie_context_lock);
}
static void movie_native_decline(struct MovieContext *context,unsigned reason)
{
    if(reason>=MOVIE_REASONS)reason=MOVIE_FORMAT;
    if(!movie_native_stats.declines[reason])fprintf(stderr,"[MPEG DECLINE] %s; original picture producer retained\n",movie_reason_names[reason]);
    MOVIE_STAT_ADD(declines[reason]);if(context)context->disabled=1;
}
static int movie_stream_valid(uint32_t stream)
{
    if(!movie_ram(stream,64,0))return 0;
    uint32_t table=MEM32(stream);
    if(!movie_ram(table,36,0) || MEM32(table+0x18)!=pilot_movie_stream_entries[PILOT_MOVIE_STREAM_GET] ||
       MEM32(table+0x1c)!=pilot_movie_stream_entries[PILOT_MOVIE_STREAM_UNGET] ||
       MEM32(table+0x20)!=pilot_movie_stream_entries[PILOT_MOVIE_STREAM_PUT])return 0;
    uint32_t capacity=MEM32(stream+0x20),base=MEM32(stream+0x1c);
    return capacity && capacity<=2u*1024u*1024u && MEM32(stream+0xc)<=capacity &&
        MEM32(stream+0x18)<capacity && movie_ram(base,capacity,0);
}
/* Use the original queue APIs to borrow and return input. No original media
 * pointer outlives its borrow, and speculative host lookahead is never a guest
 * consume. Scratch lives below the current original stack frame. */
static int movie_stream_call(uint32_t target,uint32_t stream,unsigned method,uint32_t count,uint32_t chunk[2])
{
    recomp_func_t function=recomp_lookup(target);
    uint32_t sp=g_esp,save[]={g_eax,g_ecx,g_edx,g_ebx,g_esi,g_edi,g_ebp,g_seh_ebp};
    int df=g_df;
    if(!function || sp<128 || !movie_ram(sp-128,128,1))return 0;
    uint32_t output=sp-16;
    MEM32(output)=chunk[0];MEM32(output+4)=chunk[1];
    g_esp=sp-64;MEM32(g_esp)=MEM32(sp);MEM32(g_esp+4)=stream;MEM32(g_esp+8)=1;
    if(method==PILOT_MOVIE_STREAM_GET){MEM32(g_esp+12)=count;MEM32(g_esp+16)=output;}
    else {MEM32(g_esp+8)=method==PILOT_MOVIE_STREAM_PUT?0:1;MEM32(g_esp+12)=output;}
    function();chunk[0]=MEM32(output);chunk[1]=MEM32(output+4);
    int balanced=g_esp==sp-60;
    g_eax=save[0];g_ecx=save[1];g_edx=save[2];g_ebx=save[3];g_esi=save[4];g_edi=save[5];g_ebp=save[6];g_seh_ebp=save[7];g_esp=sp;g_df=df;
    return balanced;
}
static void movie_position_sync(struct MovieContext *context)
{
    uint32_t counter=MEM32(context->stream+0x2c);
    if(!context->initialized){context->position=counter;context->last_counter=counter;context->initialized=1;}
    else {context->position+=(uint32_t)(counter-context->last_counter);context->last_counter=counter;}
}
static int movie_feed(struct MovieContext *context)
{
    uint32_t stream=context->stream;
    if(!movie_stream_valid(stream))return 0;
    for(unsigned i=0;i<PILOT_MOVIE_STREAM_COUNT;++i)
        if(package_code_contains(pilot_movie_stream_entries[i]))return 0;
    movie_position_sync(context);
    uint32_t available=MEM32(stream+0xc),remaining=available,borrowed[4][2]={{0}},used=0;
    /* Get starts at the read cursor, which can be ahead of committed Put bytes. */
    uint64_t offset=context->position+(uint32_t)(MEM32(stream+0x30)-MEM32(stream+0x2c));
    int valid=1;
    while(remaining && used<4) {
        uint32_t *chunk=borrowed[used];
        int balanced=movie_stream_call(pilot_movie_stream_entries[PILOT_MOVIE_STREAM_GET],stream,PILOT_MOVIE_STREAM_GET,remaining,chunk);
        if(chunk[1])++used;
        if(!balanced || !chunk[1] || chunk[1]>remaining || !movie_ram(chunk[0],chunk[1],0)){valid=0;break;}
        uint64_t end=offset+chunk[1];
        if(end>context->fed) {
            size_t skip=context->fed>offset?(size_t)(context->fed-offset):0;
            if(!pilot_movie_decoder_append(context->decoder,(const uint8_t*)XBOX_PTR(chunk[0]+(uint32_t)skip),chunk[1]-skip)){valid=0;break;}
            context->fed=end;
        }
        offset=end;remaining-=chunk[1];
    }
    if(remaining)valid=0;
    while(used) {
        uint32_t *chunk=borrowed[--used];
        if(!movie_stream_call(pilot_movie_stream_entries[PILOT_MOVIE_STREAM_UNGET],stream,PILOT_MOVIE_STREAM_UNGET,0,chunk))
            stop("original movie input borrow did not return",stream);
    }
    return valid;
}
static int movie_consume(struct MovieContext *context,uint64_t end)
{
    if(end<context->position || end-context->position>MEM32(context->stream+0xc))return 0;
    /* Only borrow bytes whose ownership has returned to this caller. */
    if(MEM32(context->stream+0x30)!=MEM32(context->stream+0x2c))return 0;
    uint32_t remaining=(uint32_t)(end-context->position);
    while(remaining) {
        uint32_t chunk[2]={0};
        if(!movie_stream_call(pilot_movie_stream_entries[PILOT_MOVIE_STREAM_GET],context->stream,PILOT_MOVIE_STREAM_GET,remaining,chunk) ||
           !chunk[1] || chunk[1]>remaining)stop("original movie input consume borrow failed",context->stream);
        remaining-=chunk[1];
        if(!movie_stream_call(pilot_movie_stream_entries[PILOT_MOVIE_STREAM_PUT],context->stream,PILOT_MOVIE_STREAM_PUT,0,chunk))
            stop("original movie input consume did not return",context->stream);
    }
    movie_position_sync(context);return context->position==end;
}
static unsigned movie_clamp(int value){return value<0?0:value>255?255:(unsigned)value;}
static void movie_rgb(unsigned y,unsigned cb,unsigned cr,unsigned rgb[3])
{
    int c=(int)y-16,d=(int)cb-128,e=(int)cr-128;
    rgb[0]=movie_clamp((298*c+409*e+128)>>8);rgb[1]=movie_clamp((298*c-100*d-208*e+128)>>8);rgb[2]=movie_clamp((298*c+516*d+128)>>8);
}
static unsigned movie_difference(unsigned a,unsigned b){return a>b?a-b:b-a;}
static void movie_stat_max(unsigned *target,unsigned value)
{
    LONG before=InterlockedCompareExchange((volatile LONG*)target,0,0);
    while((unsigned)before<value) {
        LONG actual=InterlockedCompareExchange((volatile LONG*)target,(LONG)value,before);
        if(actual==before)return;before=actual;
    }
}
static unsigned movie_compare(const PilotMoviePicture *picture,const uint32_t planes[3],unsigned ys,unsigned cs)
{
    unsigned max_rgb=0,max_y=0,max_cb=0,max_cr=0;
    unsigned first[8]={0},found=0;
    const uint8_t *y=(const uint8_t*)XBOX_PTR(planes[0]),*cb=(const uint8_t*)XBOX_PTR(planes[1]),*cr=(const uint8_t*)XBOX_PTR(planes[2]);
    for(unsigned row=0;row<picture->height;++row)for(unsigned x=0;x<picture->width;++x) {
        unsigned a=picture->y[row*picture->y_stride+x],b=picture->cb[(row/2)*picture->chroma_stride+x/2],c=picture->cr[(row/2)*picture->chroma_stride+x/2];
        unsigned ra=y[row*ys+x],rb=cb[(row/2)*cs+x/2],rc=cr[(row/2)*cs+x/2],lhs[3],rhs[3];
        unsigned dy=movie_difference(a,ra),db=movie_difference(b,rb),dc=movie_difference(c,rc);
        if(dy>max_y)max_y=dy;if(db>max_cb)max_cb=db;if(dc>max_cr)max_cr=dc;
        movie_rgb(a,b,c,lhs);movie_rgb(ra,rb,rc,rhs);
        for(unsigned channel=0;channel<3;++channel){unsigned error=movie_difference(lhs[channel],rhs[channel]);if(error>max_rgb)max_rgb=error;
            if(error>8 && !found){found=1;unsigned values[]={x,row,a,b,c,ra,rb,rc};memcpy(first,values,sizeof(first));}}
    }
    if(found && movie_native_stats.mismatches<8)fprintf(stderr,"[MPEG SHADOW FIRST] xy=%u,%u native_ycc=%u,%u,%u original_ycc=%u,%u,%u temporal=%u\n",
        first[0],first[1],first[2],first[3],first[4],first[5],first[6],first[7],picture->temporal_reference);
    movie_stat_max(&movie_native_stats.max_rgb,max_rgb);movie_stat_max(&movie_native_stats.max_y,max_y);
    movie_stat_max(&movie_native_stats.max_cb,max_cb);movie_stat_max(&movie_native_stats.max_cr,max_cr);
    return max_rgb;
}
static void movie_copy_plane(uint32_t address,unsigned destination_stride,const uint8_t *source,unsigned source_stride,unsigned width,unsigned height)
{for(unsigned row=0;row<height;++row)memcpy((void*)XBOX_PTR(address+row*destination_stride),source+row*source_stride,width);}
static int movie_native_picture(struct MovieContext *context,uint32_t state,uint32_t stream,void (*original)(void))
{
    MOVIE_STAT_ADD(jobs);
    if(PILOT_MOVIE_PROVIDER==0){MOVIE_STAT_ADD(reference);original();return 1;}
    if(InterlockedCompareExchange(&movie_program_modified,0,0)){MOVIE_STAT_ADD(reference);original();return 1;}
    if(!movie_ram(state,0x12b8,0) || !movie_stream_valid(stream)) {
        movie_native_decline(NULL,MOVIE_MEMORY);MOVIE_STAT_ADD(reference);original();return 1;
    }
    if(!context){movie_native_decline(NULL,MOVIE_CAPACITY);MOVIE_STAT_ADD(reference);original();return 1;}
    if(context->disabled){MOVIE_STAT_ADD(reference);original();return 1;}
    unsigned width=MEM32(state+0x1a8),height=MEM32(state+0x1ac),type=MEM32(state+0x1c0);
    unsigned ys=MEM16(state+0x22e),cs=MEM16(state+0x22c),yw=(width+15)&~15u,yh=(height+15)&~15u;
    uint32_t planes[]={MEM32(state+0x228),MEM32(state+0x220),MEM32(state+0x224)};
    if(!width || !height || width>2048 || height>2048 || type<1 || type>3 || MEM32(state+0x12b4)!=1 ||
       (MEM32(state+0x2dc)!=0 && MEM32(state+0x2dc)!=3) ||
       ys<yw || cs<yw/2 || !movie_ram(planes[0],(size_t)ys*yh,1) ||
       !movie_ram(planes[1],(size_t)cs*(yh/2),1) || !movie_ram(planes[2],(size_t)cs*(yh/2),1)) {
        movie_native_decline(context,MOVIE_FORMAT);MOVIE_STAT_ADD(reference);original();return 1;
    }
    if(MEM32(state+0x12a0)) {MOVIE_STAT_ADD(control);original();return 1;}
    if(PILOT_MOVIE_PROVIDER==1 && MEM32(stream+0x30)!=MEM32(stream+0x2c)) {
        movie_native_decline(context,MOVIE_STREAM);MOVIE_STAT_ADD(reference);original();return 1;
    }
    PilotMovieReference references[2];
    if(PILOT_MOVIE_PROVIDER==1 && type!=1) {
        for(unsigned i=0;i<(type==3?2u:1u);++i) {
            uint32_t binding=state+0x1f0+i*16;
            uint32_t y=MEM32(binding+8),cb=MEM32(binding),cr=MEM32(binding+4);
            unsigned reference_ys=MEM16(binding+14),reference_cs=MEM16(binding+12);
            if(reference_ys<yw || reference_cs<yw/2 ||
               !movie_ram(y,(size_t)reference_ys*yh,0) ||
               !movie_ram(cb,(size_t)reference_cs*(yh/2),0) ||
               !movie_ram(cr,(size_t)reference_cs*(yh/2),0)) {
                movie_native_decline(context,MOVIE_MEMORY);MOVIE_STAT_ADD(reference);original();return 1;
            }
            references[i]=(PilotMovieReference){(const uint8_t*)XBOX_PTR(y),(const uint8_t*)XBOX_PTR(cb),
                (const uint8_t*)XBOX_PTR(cr),reference_ys,reference_cs};
        }
    }
    if(!movie_feed(context)){movie_native_decline(context,MOVIE_STREAM);MOVIE_STAT_ADD(reference);original();return 1;}
    PilotMoviePicture picture;
    if(!pilot_movie_decoder_picture(context->decoder,width,height,type,MEM32(state+0x2dc),
            PILOT_MOVIE_PROVIDER==1 && type!=1?references:NULL,&picture)) {
        movie_native_decline(context,MOVIE_DECODE);MOVIE_STAT_ADD(reference);original();return 1;
    }
    MOVIE_STAT_ADD(decoded);
    if(context->fed<picture.remaining+4){movie_native_decline(context,MOVIE_POSITION);MOVIE_STAT_ADD(reference);original();return 1;}
    uint64_t end=context->fed-picture.remaining-4;
    if(end<context->position || end-context->position>MEM32(stream+0xc)) {
        movie_native_decline(context,MOVIE_POSITION);MOVIE_STAT_ADD(reference);original();return 1;
    }
    if(PILOT_MOVIE_PROVIDER==2) {
        uint32_t before[]={MEM32(state+0x1e8),MEM32(state+0x1ec)};
        MOVIE_STAT_ADD(reference);original();movie_position_sync(context);MOVIE_STAT_ADD(compared);
        int position=context->position!=end;
        if(position) {
            MOVIE_STAT_ADD(byte_mismatches);
            if(movie_native_stats.byte_mismatches<=8)fprintf(stderr,"[MPEG SHADOW POSITION] type=%u expected=%llu actual=%llu status=%08x\n",type,(unsigned long long)end,(unsigned long long)context->position,g_eax);
            context->disabled=1;
        }
        unsigned error=movie_compare(&picture,planes,ys,cs);
        if((error>8 || position) && movie_native_stats.mismatches<8)fprintf(stderr,"[MPEG SHADOW JOB] temporal=%u original_temporal=%u type=%u output_mode=%u storage=%u writer=%08x residual=%u counter_delta=%u,%u\n",
            picture.temporal_reference,MEM32(state+0x1bc),type,MEM32(state+0x178),MEM32(state+0x180),MEM32(state+0x25c),MEM32(state+0x12b0),MEM32(state+0x1e8)-before[0],MEM32(state+0x1ec)-before[1]);
        if(error>8){MOVIE_STAT_ADD(mismatches);if(movie_native_stats.mismatches<=8)fprintf(stderr,"[MPEG SHADOW PIXEL] type=%u max_rgb=%u bound=8\n",type,error);}
        return 1;
    }
    if(!movie_consume(context,end))stop("native MPEG input commit differs from decoded picture",stream);
    movie_copy_plane(planes[0],ys,picture.y,picture.y_stride,yw,yh);
    movie_copy_plane(planes[1],cs,picture.cb,picture.chroma_stride,yw/2,yh/2);
    movie_copy_plane(planes[2],cs,picture.cr,picture.chroma_stride,yw/2,yh/2);
    /* The current cursor is at a non-slice start code. Retain the original
     * completion/control shell: it owns status and marker counter changes,
     * and cannot dispatch MPEG slices from this qualified boundary. */
    original();MOVIE_STAT_ADD(native);return 1;
}
static void movie_native_before(unsigned role,const uint32_t args[3])
{
    if(PILOT_MOVIE_PROVIDER==0)return;
    if(role==PILOT_MOVIE_START || role==PILOT_MOVIE_STOP) {
        uint32_t state=0,player=args[0];
        if(movie_ram(player,0x44,0)) {
            uint32_t lower=MEM32(player+0x40);
            if(movie_ram(lower+0x3f30,4,0))state=MEM32(lower+0x3f30);
        }
        if(state) {
            AcquireSRWLockExclusive(&movie_context_lock);
            for(unsigned i=0;i<8;++i)if(movie_contexts[i].state==state) {
                if(movie_contexts[i].active)movie_contexts[i].reset_pending=1;
                else movie_context_clear(movie_contexts+i);
                MOVIE_STAT_ADD(resets);
            }
            ReleaseSRWLockExclusive(&movie_context_lock);
        }
    } else if(role==PILOT_MOVIE_HEADER) {
        struct MovieContext *context=movie_context(args[0],args[1]);
        if(!context){movie_native_decline(NULL,MOVIE_CAPACITY);return;}
        if(!context->disabled && !movie_feed(context))movie_native_decline(context,MOVIE_STREAM);
        movie_context_release(context);
    }
}
void pilot_movie_report(const char *phase)
{
    fprintf(stderr,"[MPEG SERVICE] {\"phase\":\"%s\",\"provider\":\"%s\",\"job\":\"coded-picture\",\"jobs\":%llu,\"native\":%llu,\"original\":%llu,\"control\":%llu,\"decoded\":%llu,\"shadow_compared\":%llu,\"pixel_mismatches\":%llu,\"source_mismatches\":%llu,\"max_rgb\":%u,\"rgb_bound\":8,\"max_y\":%u,\"max_cb\":%u,\"max_cr\":%u,\"resets\":%llu,\"declines\":[",
        phase,PILOT_MOVIE_PROVIDER==0?"reference":PILOT_MOVIE_PROVIDER==2?"shadow":"native",
        (unsigned long long)movie_native_stats.jobs,(unsigned long long)movie_native_stats.native,(unsigned long long)movie_native_stats.reference,
        (unsigned long long)movie_native_stats.control,(unsigned long long)movie_native_stats.decoded,(unsigned long long)movie_native_stats.compared,
        (unsigned long long)movie_native_stats.mismatches,(unsigned long long)movie_native_stats.byte_mismatches,
        movie_native_stats.max_rgb,movie_native_stats.max_y,movie_native_stats.max_cb,movie_native_stats.max_cr,(unsigned long long)movie_native_stats.resets);
    for(unsigned i=0;i<MOVIE_REASONS;++i)fprintf(stderr,"%s%llu",i?",":"",(unsigned long long)movie_native_stats.declines[i]);
    fprintf(stderr,"],\"original_demux_pts_audio_queue\":true}\n");
}
