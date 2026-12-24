// Decoded pictures as GL textures. GL thread only.
#ifndef PIPE_TEXTURE_H
#define PIPE_TEXTURE_H
#include "vdec.h"

typedef struct Textures Textures;
Textures *textures_new(PipeHost *host);
// Uploads the picture and describes it in out (all fields but size and serial). False: GL cannot take it.
bool textures_show(Textures *t, const VFrame *f, PipeTexture *out);
void textures_lost(Textures *t);     // the context is gone: forget every name, no GL call
void textures_free(Textures *t);     // deletes the names; needs GL unless textures_lost came last
void texture_matrix(int space, bool full_range, int height, float out[12]);
#endif
