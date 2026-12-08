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
#include <zlib.h>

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

static int put32(FILE *file,uint32_t value)
{
    const unsigned char bytes[4]={(unsigned char)(value>>24),(unsigned char)(value>>16),(unsigned char)(value>>8),(unsigned char)value};
    return fwrite(bytes,1,4,file)==4;
}
static int chunk(FILE *file,const char *type,const unsigned char *data,uint32_t bytes)
{
    uLong crc=crc32(0L,(const Bytef*)type,4);
    if(bytes)crc=crc32(crc,data,bytes);
    return put32(file,bytes) && fwrite(type,1,4,file)==4 && (!bytes || fwrite(data,1,bytes,file)==bytes) &&
           put32(file,(uint32_t)crc);
}
static int write_png(const char *path,const unsigned char *rgba,unsigned width,unsigned height)
{
    const size_t row=(size_t)width*3+1,raw_bytes=row*height;
    unsigned char *raw=malloc(raw_bytes);
    uLongf packed_bytes=compressBound((uLong)raw_bytes);
    unsigned char *packed=malloc(packed_bytes);
    int ok=raw && packed;
    for(unsigned y=0;ok && y<height;++y) {
        unsigned char *out=raw+row*y;*out++=0;
        const unsigned char *in=rgba+(size_t)y*width*4;
        for(unsigned x=0;x<width;++x,in+=4){*out++=in[0];*out++=in[1];*out++=in[2];}
    }
    ok=ok && compress2(packed,&packed_bytes,raw,(uLong)raw_bytes,6)==Z_OK;
    free(raw);
    FILE *file=ok?fopen(path,"wb"):NULL;
    const unsigned char header[13]={(unsigned char)(width>>24),(unsigned char)(width>>16),(unsigned char)(width>>8),(unsigned char)width,
        (unsigned char)(height>>24),(unsigned char)(height>>16),(unsigned char)(height>>8),(unsigned char)height,8,2,0,0,0};
    ok=file && fwrite("\x89PNG\r\n\x1a\n",1,8,file)==8 && chunk(file,"IHDR",header,13) &&
       chunk(file,"IDAT",packed,(uint32_t)packed_bytes) && chunk(file,"IEND",NULL,0);
    free(packed);
    if(file && fclose(file))ok=0;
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
