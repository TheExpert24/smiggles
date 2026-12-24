#ifndef SMIGGLES_PNG_H
#define SMIGGLES_PNG_H

#include <stdint.h>

typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t* pixels;
} PngImage;

int png_load(const char* path, PngImage* image);
void png_release(PngImage* image);

#endif
