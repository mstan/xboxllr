/* The pinned MIT implementation has the documented DC-VLC coverage patch.
 * This adapter uses its coded
 * picture producer so B pictures are returned in the original caller's order;
 * plm_video_decode's display reordering/time and MPEG-PS player are not used. */
#include "movie_decoder.h"
#include <math.h>
#define PLM_NO_STDIO
#define PL_MPEG_IMPLEMENTATION
#include "../../src/third_party/pl_mpeg/pl_mpeg.h"

struct PilotMovieDecoder {plm_buffer_t *buffer;plm_video_t *video;int initialized;};
PilotMovieDecoder *pilot_movie_decoder_create(void)
{
    PilotMovieDecoder *decoder=calloc(1,sizeof(*decoder));
    if(!decoder)return NULL;
    decoder->buffer=plm_buffer_create_with_capacity(512u*1024u);
    if(!decoder->buffer){free(decoder);return NULL;}
    return decoder;
}
void pilot_movie_decoder_destroy(PilotMovieDecoder *decoder)
{
    if(!decoder)return;
    if(decoder->video)plm_video_destroy(decoder->video);
    plm_buffer_destroy(decoder->buffer);free(decoder);
}
int pilot_movie_decoder_append(PilotMovieDecoder *decoder,const uint8_t *bytes,size_t count)
{
    if(!decoder || !bytes || count>2u*1024u*1024u ||
       plm_buffer_get_remaining(decoder->buffer)>2u*1024u*1024u-count)return 0;
    return plm_buffer_write(decoder->buffer,(uint8_t*)bytes,count)==count;
}
static void movie_import_reference(plm_frame_t *frame,const PilotMovieReference *reference)
{
    for(unsigned row=0;row<frame->y.height;++row)
        memcpy(frame->y.data+row*frame->y.width,reference->y+row*reference->y_stride,frame->y.width);
    for(unsigned row=0;row<frame->cb.height;++row) {
        memcpy(frame->cb.data+row*frame->cb.width,reference->cb+row*reference->chroma_stride,frame->cb.width);
        memcpy(frame->cr.data+row*frame->cr.width,reference->cr+row*reference->chroma_stride,frame->cr.width);
    }
}
static int movie_next_start_code(plm_buffer_t *buffer)
{
    int code=plm_buffer_next_start_code(buffer);
    size_t cursor=buffer->bit_index>>3;
    if(code<0 && cursor+4==buffer->length &&
       !memcmp(buffer->bytes+cursor,"\0\0\1\267",4)) {
        buffer->bit_index+=32;return 0xb7;
    }
    return code;
}
int pilot_movie_decoder_picture(PilotMovieDecoder *decoder,unsigned width,unsigned height,
                               unsigned type,unsigned dc_precision,const PilotMovieReference references[2],
                               PilotMoviePicture *picture)
{
    if(!decoder || !picture || !width || !height || width>2048 || height>2048 || type<1 || type>3 || dc_precision>3)return 0;
    if(!decoder->video)decoder->video=plm_video_create_with_buffer(decoder->buffer,0);
    plm_video_t *video=decoder->video;
    if(!video || !plm_video_has_header(video) || video->width!=(int)width || video->height!=(int)height)return 0;
    if(!decoder->initialized) {video->start_code=-1;decoder->initialized=1;}
    while(video->start_code!=PLM_START_PICTURE) {
        if(video->start_code==PLM_START_SEQUENCE) {
            /* Repeated sequence headers may change quantization matrices.
             * Retain references for unchanged dimensions; do not silently
             * skip the header as the simple high-level file player does. */
            uint8_t *old_data=video->frames_data;
            plm_frame_t old_current=video->frame_current,old_forward=video->frame_forward,old_backward=video->frame_backward;
            if(!plm_video_decode_sequence_header(video))return 0;
            if(video->width!=(int)width || video->height!=(int)height) {free(old_data);return 0;}
            free(video->frames_data);video->frames_data=old_data;
            video->frame_current=old_current;video->frame_forward=old_forward;video->frame_backward=old_backward;
        }
        video->start_code=movie_next_start_code(video->buffer);
        if(video->start_code<0)return 0;
    }
    if(video->start_code!=PLM_START_PICTURE)return 0;
    /* Require a complete coded picture. A sequence end is a sufficient final
     * boundary; no synthetic PTS, frame or audio completion is introduced. */
    size_t saved=video->buffer->bit_index;
    int boundary=-1;
    while((boundary=movie_next_start_code(video->buffer))!=-1)
        if(boundary==PLM_START_PICTURE || boundary==0xb7)break;
    video->buffer->bit_index=saved;
    if(boundary==-1)return 0;
    plm_buffer_discard_read_bytes(video->buffer);
    /* Native callers own the prediction buffers, including valid RAM edits.
     * P rotates backward into forward before predicting. B uses both as-is.
     * Review SHADOW passes NULL: its independent prediction is never reseeded
     * from original outputs, so accumulated decoder error stays observable. */
    if(references && type==PLM_VIDEO_PICTURE_TYPE_PREDICTIVE)
        movie_import_reference(&video->frame_backward,&references[0]);
    else if(references && type==PLM_VIDEO_PICTURE_TYPE_B) {
        movie_import_reference(&video->frame_forward,&references[0]);
        movie_import_reference(&video->frame_backward,&references[1]);
    }
    size_t picture_header=video->buffer->bit_index;
    unsigned temporal_reference=plm_buffer_read(video->buffer,10);
    video->buffer->bit_index=picture_header;
    video->intra_dc_precision=(int)dc_precision;video->decode_error=0;video->precise_idct=1;
    plm_video_decode_picture(video);
    if(video->decode_error || video->picture_type!=(int)type || video->macroblock_address<video->mb_size-1)return 0;
    /* The upstream producer may stop on its last macroblock without scanning
     * the next start code. Original queue publication leaves that code unread. */
    if(PLM_START_IS_SLICE(video->start_code))
        video->start_code=movie_next_start_code(video->buffer);
    if(video->start_code<0 || PLM_START_IS_SLICE(video->start_code))return 0;
    plm_frame_t *frame=type==PLM_VIDEO_PICTURE_TYPE_B?&video->frame_current:&video->frame_backward;
    picture->y=frame->y.data;picture->cb=frame->cb.data;picture->cr=frame->cr.data;
    picture->width=width;picture->height=height;
    picture->temporal_reference=temporal_reference;
    picture->y_stride=frame->y.width;picture->chroma_stride=frame->cb.width;picture->type=type;
    picture->remaining=plm_buffer_get_remaining(video->buffer);
    picture->next_start_code=(unsigned)video->start_code;
    return 1;
}
