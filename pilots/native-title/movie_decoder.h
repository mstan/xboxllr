#ifndef PILOT_MOVIE_DECODER_H
#define PILOT_MOVIE_DECODER_H
#include <stddef.h>
#include <stdint.h>
typedef struct PilotMovieDecoder PilotMovieDecoder;
typedef struct PilotMoviePicture {
    const uint8_t *y,*cb,*cr;
    unsigned width,height,y_stride,chroma_stride,type,temporal_reference;
    size_t remaining;
    unsigned next_start_code;
} PilotMoviePicture;
typedef struct PilotMovieReference {
    const uint8_t *y,*cb,*cr;
    unsigned y_stride,chroma_stride;
} PilotMovieReference;
PilotMovieDecoder *pilot_movie_decoder_create(void);
void pilot_movie_decoder_destroy(PilotMovieDecoder *decoder);
int pilot_movie_decoder_append(PilotMovieDecoder *decoder,const uint8_t *bytes,size_t count);
/* One coded picture, without the library's display-order queue or time clock.
 * Original callers retain both. On failure no guest state has been touched. */
int pilot_movie_decoder_picture(PilotMovieDecoder *decoder,unsigned width,unsigned height,
                               unsigned type,unsigned dc_precision,const PilotMovieReference references[2],
                               PilotMoviePicture *picture);
#endif
