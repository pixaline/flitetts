/* The last step of a Clustergen voice: numbers for every 5 ms -> audio.
   Pulse and noise excitation through an MLSA filter. See src/cg/cst_mlsa.c
   for the authors and the license. */
#ifndef _CST_VOCODER_H__
#define _CST_VOCODER_H__

#include "cst_cg.h"

typedef struct cst_vocoder_struct cst_vocoder;

#define CST_VOCODER_MAX_FRAME 256 /* samples of one frame, at most */

/* alpha is the voice's own (mlsa_alpha) for its own timbre. Lower is a smaller
   mouth, higher a bigger one. The same seed gives the same noise. A vocoder
   shares nothing, so several can run at the same time. */
cst_vocoder *new_vocoder(const cst_cg_db *db, float alpha, unsigned int seed);
void delete_vocoder(cst_vocoder *v);

/* One frame. f0 in Hz, 0 for noise only. Returns the samples written to out:
   0 for the first frame, which the filter starts from. Not clipped. */
int vocoder_frame(cst_vocoder *v, float f0, const float *mcep, const float *str, float *out);

#endif
