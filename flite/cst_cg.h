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

/* Modified for Godot (2026): one kind of voice, the compact file that
   Kemoverse/VoiceTest/compact_voice.py makes. It is in memory whole, or stays in its
   file and is read part by part while speaking. The dictionary is in it too. */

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

/* A node of a tree. head: feature, then what is asked, then the node for "no",
   in 8, 8 and 16 bits; the node for "yes" is the next one. bits: a float, or the
   number of a text or of a row of its type. A tree ends at a leaf on every way. */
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

/* A type's part of the file: its trees, then its rows, a byte for each number */
typedef struct cst_cg_type_struct {
    const char *name;
    float dur_mean, dur_stddev;
    unsigned int at;                  /* in the file */
    int f0_nodes, param_nodes, rows;
} cst_cg_type;

/* Where the parts come from */
typedef struct cst_cg_source_struct {
    const unsigned char *all;         /* the whole file, or NULL: then fetch() reads it */
    int (*fetch)(void *from, unsigned int at, void *to, unsigned int bytes);
    void (*close)(void *from);
    void *from;
} cst_cg_source;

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
    const cst_cg_type *types;
    int max_nodes;                    /* of a type's two trees together */
    unsigned int dur_at;
    int dur_nodes;
    int num_phones;
    const cst_cg_phone *phones;

    int num_feats;
    const cst_cg_feat *feats;
    int num_strings;                  /* sorted */
    const char **strings;
    float min[CST_CG_ROW], range[CST_CG_ROW];

    cst_cg_source source;
    cst_lexicon *lexicon;             /* its own */
    cst_lts_rules *rules;
    unsigned int rules_at, rules_bytes;

    struct cst_cg_memory_struct *memory;  /* everything above, and what was read last */
} cst_cg_db;

CST_VAL_USER_TYPE_DCLS(cg_db,cst_cg_db)
void delete_cg_db(cst_cg_db *db);

/* ---- From an utterance to numbers.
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
/* The lengths: frames for every state */
void cg_score_set_frames(cst_cg_score *score, const int *frames);
/* Fills in f0, mcep and str */
void cg_score_predict(cst_cg_score *score);

/* Smooth curves through means, helped by what is known about their slopes.
   pdf: for every frame and coefficient the mean and 1/variance, then the same
   of the slope */
void cst_mlpg(const float *pdf, int num_frames, const float *window, float *out);

/* ---- Files (cst_cg_voice.c) */

/* The first words of a file, little endian there */
#define CST_CG_HEADER_WORDS 5
#define CST_CG_VERSION 2
/* 0 if it isn't a voice, else its version. words: how many are read when it is opened,
   from the start; bytes: of the whole file */
int cst_cg_header(const unsigned int *header, unsigned int *words, unsigned int *bytes);
/* words: in the order of this machine. They aren't needed afterwards, but `all` is. NULL if
   something is wrong; source.close() is called then too */
cst_voice *cst_cg_use_voice(const unsigned int *words, cst_cg_source source,
                            void (*lang_init)(cst_voice *v), const cst_lexicon *lexicon);
/* Turns the trees of a whole file around, for a big endian machine */
void cst_cg_swap_trees(const cst_cg_db *db, unsigned char *all);

/* A part of the file: where it lies in memory, or read into the buffer. NULL if that failed */
const void *cst_cg_part(const cst_cg_db *db, unsigned int at, void *buffer, unsigned int bytes);
/* The same for trees. If that failed, there are only leaves in the buffer */
const cst_cg_node *cst_cg_trees(const cst_cg_db *db, unsigned int at, cst_cg_node *buffer, int nodes);
/* The spelling rules are read when a word needs them, this frees them again */
void cst_cg_forget_rules(cst_cg_db *db);


#endif
