/*************************************************************************/
/*                                                                       */
/*                  Language Technologies Institute                      */
/*                     Carnegie Mellon University                        */
/*                      Copyright (c) 2007-2017                          */
/*                        All Rights Reserved.                           */
/*                                                                       */
/*  Permission is hereby granted, free of charge, to use and distribute  */
/*  this software and its documentation without restriction, including   */
/*  without limitation the rights to use, copy, modify, merge, publish,  */
/*  distribute, sublicense, and/or sell copies of this work, and to      */
/*  permit persons to whom this work is furnished to do so, subject to   */
/*  the following conditions:                                            */
/*   1. The code must retain the above copyright notice, this list of    */
/*      conditions and the following disclaimer.                         */
/*   2. Any modifications must be clearly marked as such.                */
/*   3. Original authors' names are not deleted.                         */
/*   4. The authors' names are not used to endorse or promote products   */
/*      derived from this software without specific prior written        */
/*      permission.                                                      */
/*                                                                       */
/*  CARNEGIE MELLON UNIVERSITY AND THE CONTRIBUTORS TO THIS WORK         */
/*  DISCLAIM ALL WARRANTIES WITH REGARD TO THIS SOFTWARE, INCLUDING      */
/*  ALL IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS, IN NO EVENT   */
/*  SHALL CARNEGIE MELLON UNIVERSITY NOR THE CONTRIBUTORS BE LIABLE      */
/*  FOR ANY SPECIAL, INDIRECT OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES    */
/*  WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN   */
/*  AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION,          */
/*  ARISING OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF       */
/*  THIS SOFTWARE.                                                       */
/*                                                                       */
/*************************************************************************/
/*             Author:  Alan W Black (awb@cs.cmu.edu)                    */
/*               Date:  November 2007                                    */
/*************************************************************************/
/*                                                                       */
/*  clustergen db                                                        */
/*                                                                       */
/*  A statistical corpus based synthesizer.                              */
/*  See Black, A. (2006), CLUSTERGEN: A Statistical Parametric           */
/*  Synthesizer using Trajectory Modeling", Interspeech 2006 - ICSLP,    */
/*  Pittsburgh, PA.                                                      */
/*  http://www.cs.cmu.edu/~awb/papers/is2006/IS061394.PDF                */
/*                                                                       */
/*************************************************************************/
#ifndef _CST_CG_H__
#define _CST_CG_H__

/* Modified for Godot (2026): one structure for the voices of .flitevox files
   and for the compact voices made from them, whose trees and numbers are used
   where they lie: in memory, or as constants in the executable. */

#include "cst_hrg.h"
#include "cst_lexicon.h"
#include "cst_synth.h"
#include "cst_voice.h"
#include "cst_wave.h"

#define CST_CG_MCEP 25     /* numbers of the timbre, the first is the loudness */
#define CST_CG_STR 5       /* how much voice is in each of five bands, 0 is only noise */
#define CST_CG_MAX_ME 64   /* longest filter of those bands */

/* What a model says about a frame, as float: mean and deviation of each number
   of the timbre, the same for their slopes, the bands, and how voiced it is */
#define CST_CG_ROW (CST_CG_MCEP * 4 + CST_CG_STR + 1)
#define CST_CG_ROW_STR (CST_CG_MCEP * 4)
#define CST_CG_ROW_VOICING (CST_CG_ROW - 1)

/* How they are stored */
#define CST_CG_SHAPE_16 1     /* unsigned short, from min over range */
#define CST_CG_SHAPE_TABLE 3  /* 41 unsigned short, each two places in a table of 256 */
#define CST_CG_SHAPE_8 8      /* unsigned char, from min over range */
#define CST_CG_BLOCK 64       /* rows that lie together */

/* A node of a tree. head: feature, then what is asked, then the node for "no",
   in 8, 8 and 16 bits; the node for "yes" is the next one. bits: a float, or the
   number of a text or a row. A tree ends at a leaf on every way. */
typedef struct cst_cg_node_struct {
    unsigned int head;
    unsigned int bits;
} cst_cg_node;
#define CST_CG_IS 0           /* a text */
#define CST_CG_IS_NUMBER 1
#define CST_CG_LESS 2
#define CST_CG_GREATER 3
#define CST_CG_LEAF 255

/* What the trees ask for, and for how long its answer stays the same */
#define CST_CG_FEAT_SEGMENT 0
#define CST_CG_FEAT_STATE 1
#define CST_CG_FEAT_FRAME 2   /* a text */
#define CST_CG_FEAT_NUMBER 3  /* a number for every frame */
typedef struct cst_cg_feat_struct {
    int kind;
    int which;                /* of the last two kinds, see cst_cg.c */
    const char *path;         /* of the first two, from the segment or the state on */
} cst_cg_feat;

typedef struct cst_cg_phone_struct {
    const char *name;
    int num_states;
    const int *types;
} cst_cg_phone;

typedef struct cst_cg_model_struct {
    int num_rows;
    const unsigned char **blocks;     /* of CST_CG_BLOCK rows. NULL: read when needed */
    const float * const *table;       /* CST_CG_SHAPE_TABLE */
    long at;                          /* where the rows start for fetch() */
} cst_cg_model;

#define CST_CG_FETCH_SLOTS 12

typedef struct cst_cg_db_struct {
    const char *name, *language, *copyright;
    int sample_rate;
    float f0_mean, f0_stddev;
    float frame_advance, gain;
    float mlsa_alpha, mlsa_beta;
    float window[3];                  /* for the slopes */
    int ME_num, ME_order;             /* filters for mixed excitation */
    float me_h[CST_CG_STR][CST_CG_MAX_ME];

    int num_types;                    /* a third of a phone each */
    const char **types;
    const float *dur_mean, *dur_stddev;
    int num_phones;
    const cst_cg_phone *phones;

    int num_feats;
    const cst_cg_feat *feats;
    int num_strings;                  /* sorted */
    const char **strings;

    int num_f0_models, num_param_models, num_dur_models;
    const cst_cg_node ***f0_trees;    /* [model][type] */
    const cst_cg_node ***param_trees;
    const cst_cg_node **dur_trees;    /* [model] */
    cst_cg_model *models;             /* [num_param_models] */
    int shape, row_bytes;
    float min[CST_CG_ROW], range[CST_CG_ROW];

    /* Rows that stay in the file: the last blocks that were read */
    int (*fetch)(void *from, long at, void *to, long bytes);
    void *fetch_from;
    void (*fetch_close)(void *from);
    unsigned char *slots;
    int slot_model[CST_CG_FETCH_SLOTS], slot_block[CST_CG_FETCH_SLOTS];
    unsigned int slot_used[CST_CG_FETCH_SLOTS], slot_clock;

    void *memory;                     /* everything above, freed at once */
} cst_cg_db;

CST_VAL_USER_TYPE_DCLS(cg_db,cst_cg_db)
void delete_cg_db(cst_cg_db *db);

cst_utterance *cg_synth(cst_utterance *utt);

/* ---- The two halves of cg_synth(), for changing the numbers in between.
   A score knows the sounds of an utterance and their states (three each), then
   how many frames each state takes, then the numbers of every frame. */
typedef struct cst_cg_state_struct {
    cst_item *item;        /* in HMMstate */
    const char *name;
    int type;              /* index of its trees */
    int segment;
    int first, frames;
    float duration;        /* seconds, by the voice */
} cst_cg_state;
typedef struct cst_cg_segment_struct {
    cst_item *item;        /* in segstate */
    int first_state, num_states;
    int vowel, pause;
} cst_cg_segment;
typedef struct cst_cg_score_struct {
    cst_utterance *utt;    /* not owned */
    cst_cg_db *db;
    int num_segments, num_states, num_frames;
    cst_cg_segment *segments;
    cst_cg_state *states;
    float *f0;             /* Hz, 0 where there is no voice */
    float *mcep;           /* CST_CG_MCEP for every frame */
    float *str;            /* CST_CG_STR for every frame */
    struct cst_cg_cache_struct *cache;
} cst_cg_score;

/* From an utterance whose Segment relation is complete */
cst_cg_score *new_cg_score(cst_utterance *utt);
void delete_cg_score(cst_cg_score *score);
/* Lengths by the voice, or given: frames for every state */
void cg_score_own_frames(cst_cg_score *score);
void cg_score_set_frames(cst_cg_score *score, const int *frames);
/* Fills in f0, mcep and str */
void cg_score_predict(cst_cg_score *score);

/* Smooth curves through means, helped by what is known about their slopes.
   pdf: for every frame and coefficient the mean and 1/variance, then the same
   of the slope */
void cst_mlpg(const float *pdf, int num_frames, const float *window, float *out);

/* ---- Files (cst_cg_voice.c) */

/* A .flitevox file or a compact voice. read() returns the bytes it got.
   models: how many of the voice's models to load and average, 0 for all.
   eight_bits: keep its numbers in 8 bits. Both make it smaller. */
cst_voice *cst_cg_read_voice(long (*read)(void *from, void *to, long bytes), void *from,
                             const cst_lang *lang_table, int models, int eight_bits);
/* A compact voice where it lies. Pass its words, then either its rows, or what reads them */
cst_voice *cst_cg_use_voice(const unsigned int *words, const unsigned char *rows,
                            int (*fetch)(void *from, long at, void *to, long bytes),
                            void (*fetch_close)(void *from), void *fetch_from,
                            const cst_lang *lang_table);
/* The first words of a compact voice: 0 if it isn't one, else how many it has */
int cst_cg_voice_words(const unsigned int *words, int *row_bytes);
#define CST_CG_HEADER_WORDS 6
/* Writes the first model of a voice as a compact one. write() returns 0 for an error */
int cst_cg_write_voice(const cst_voice *voice, int (*write)(void *to, const void *from, long bytes), void *to);

/* One row of a model, as float */
void cst_cg_row(cst_cg_db *db, int model, int row, float *v);

cst_voice *cst_cg_load_voice(const char *path, const cst_lang *lang_table);
extern const char * const cg_frame_feats[];
extern const int cg_num_number_feats;

#endif
