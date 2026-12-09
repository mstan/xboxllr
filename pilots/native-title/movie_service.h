#ifndef PILOT_MOVIE_SERVICE_H
#define PILOT_MOVIE_SERVICE_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
void pilot_movie_call(unsigned role, void (*original)(void));
void pilot_movie_code_changed(uint32_t address,size_t bytes);
void pilot_movie_report(const char *phase);
#ifdef __cplusplus
}
#endif
#endif
