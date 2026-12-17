/* Player-build implementation of native_debug.h. Player builds carry no
 * listener, no review controls and no diagnostic ring: nothing here opens a
 * socket, reads guest memory or pauses execution, so every query reports the
 * same state a development build reports when no endpoint was requested.
 *
 * The one active service is the unattended launcher run's still image. The
 * packaged runtime script sets XLLE_PILOT_AUTOMATED_STILL only for a hidden
 * launcher Play (--automated); the presented frame selected by
 * XLLE_PILOT_AUTOMATED_STILL_FRAME is written once as an RGB PNG. The run
 * still ends through the ordinary window close path. */
#include "native_debug.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <retro_presentation/png.h>

static char still_path[1024];
static uint64_t still_frame,frames;
static int still_pending;

static int parse_frame(const char *text,uint64_t *value)
{
    if(!text || !*text)return 0;
    char *end=NULL;unsigned long long parsed=strtoull(text,&end,10);
    if(!end || *end || !parsed || parsed>100000000ull)return 0;
    *value=parsed;return 1;
}
int pilot_debug_start_configured(void)
{
    const char *path=getenv("XLLE_PILOT_AUTOMATED_STILL");
    if(!path || !*path)return 0;
    if(strlen(path)>=sizeof(still_path)-8 || !parse_frame(getenv("XLLE_PILOT_AUTOMATED_STILL_FRAME"),&still_frame)) {
        fprintf(stderr,"[AUTOMATED STILL] invalid path or frame\n");return 1;
    }
    strcpy(still_path,path);still_pending=1;
    fprintf(stderr,"[AUTOMATED STILL] presented frame %llu\n",(unsigned long long)still_frame);
    return 0;
}
int pilot_debug_start(const char *port)
{
    if(!port || !*port)return 0;
    fprintf(stderr,"[NATIVE] player builds have no review endpoint\n");
    return 1;
}
int pilot_debug_active(void){return 0;}
int pilot_debug_quit_requested(void){return 0;}
void pilot_debug_review_audio(PilotDebugReviewAudio barrier){(void)barrier;}
int pilot_debug_review_present(int (*pump)(void)){(void)pump;return 0;}
void pilot_debug_memory_reader(PilotDebugReadMemory reader){(void)reader;}
int pilot_debug_input(uint8_t pad[18]){(void)pad;return 0;}
int pilot_debug_input_port(unsigned port,uint8_t pad[18]){(void)port;(void)pad;return 0;}
int pilot_debug_connected(unsigned port){(void)port;return 0;}
int pilot_debug_take_client_size(uint32_t size[2]){(void)size;return 0;}
void pilot_debug_frame(void){if(still_pending)++frames;}
void pilot_debug_bind_guest(PilotDebugRead read){(void)read;}
int pilot_debug_guest_requested(uint32_t pc){(void)pc;return 0;}
void pilot_debug_guest_checkpoint(const PilotDebugGuest *guest){(void)guest;}
/* Presentation owner only: requested before, and completed during, the
 * same presented frame. Request 1 is the only request this build issues. */
uint64_t pilot_debug_capture_requested(void){return still_pending && frames+1>=still_frame?1:0;}

/* The still is an opaque RGB PNG from the presented RGBA8 bytes, encoded by
 * recomp-presentation-core's dependency-free writer (its ARGB-to-RGB form). */
static int write_png(const char *path,const unsigned char *rgba,unsigned width,unsigned height)
{
    const size_t count=(size_t)width*height;
    uint32_t *argb=malloc(count*sizeof(*argb));
    if(!argb)return 0;
    for(size_t i=0;i<count;++i,rgba+=4)
        argb[i]=0xff000000u|((uint32_t)rgba[0]<<16)|((uint32_t)rgba[1]<<8)|rgba[2];
    int ok=rp_png_write_argb(path,argb,(int)width,(int)height,(int)width)==0;
    free(argb);
    return ok;
}
void pilot_debug_capture_complete(uint64_t request,const unsigned char *rgba,unsigned width,unsigned height,int status)
{
    if(request!=1 || !still_pending)return;
    still_pending=0;
    char partial[sizeof(still_path)];
    snprintf(partial,sizeof(partial),"%s.part",still_path);
    if(status || !rgba || !width || !height || (uint64_t)width*height>16u*1024*1024) {
        fprintf(stderr,"[AUTOMATED STILL] presented frame unavailable status=%d\n",status);return;
    }
    remove(partial);
    if(!write_png(partial,rgba,width,height) || (remove(still_path),rename(partial,still_path))) {
        remove(partial);fprintf(stderr,"[AUTOMATED STILL] write failed\n");return;
    }
    fprintf(stderr,"[AUTOMATED STILL] wrote %ux%u at presented frame %llu\n",width,height,(unsigned long long)(frames+1));
}
