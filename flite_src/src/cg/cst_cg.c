/*************************************************************************/
/*                                                                       */
/*                  Language Technologies Institute                      */
/*                     Carnegie Mellon University                        */
/*                     Copyright (c) 2007-2017                           */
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
/*             Authors:  Alan W Black (awb@cs.cmu.edu)                   */
/*                Date:  November 2007                                   */
/*************************************************************************/
/*                                                                       */
/*  Implementation of Clustergen, Statistical Parameter Synthesizer in   */
/*  Flite                                                                */
/*                                                                       */
/*  A statistical corpus based synthesizer.                              */
/*  See Black, A. (2006), CLUSTERGEN: A Statistical Parametric           */
/*  Synthesizer using Trajectory Modeling", Interspeech 2006 - ICSLP,    */
/*  Pittsburgh, PA.                                                      */
/*  http://www.cs.cmu.edu/~awb/papers/is2006/IS061394.PDF                */
/*                                                                       */
/*  Uses MLSA for resynthesis and MLPG for smoothing                     */
/*  mlsa and mlpg come from Festvox's VC code (which came in turn        */
/*  came from NITECH's HTS                                               */
/*                                                                       */
/*************************************************************************/
/*  Modified for Godot (2026): no items for every frame, the answers to the  */
/*  trees' questions are kept for as long as they are the same, and the work */
/*  is split so that the numbers can be changed before they are spoken.      */
/*************************************************************************/

#include "cst_cg.h"
#include "cst_hrg.h"
#include "cst_utt_utils.h"
#include "cst_vocoder.h"

CST_VAL_REGISTER_TYPE(cg_db,cst_cg_db)

/* ------------------------------------------------------------------ */
/*    The questions of the trees                                      */
/* ------------------------------------------------------------------ */

typedef struct cg_answer_struct {
    const cst_val *val;      /* owned. NULL for the frame's answers */
    const char *text;        /* NULL if it is a number */
    int text_id;             /* in the voice's strings, -2 before it was looked for */
    float number;
    int has_number;
    unsigned int when;
} cg_answer;

/* cst_cg_feat.which, in the order of the names in cg_frame_feats */
enum {
    AT_STATE_INDEX, AT_STATE_RINDEX, AT_STATE_PLACE,
    AT_PHONE_INDEX, AT_PHONE_RINDEX, AT_PHONE_PLACE,
    AT_PHRASE, AT_PHRASEP, AT_SENTENCE, NUM_NUMBERS,
    AT_POS = NUM_NUMBERS, AT_NAME, AT_NEXT_NAME, AT_PREVIOUS_NAME
};
const char * const cg_frame_feats[] = {
    "lisp_cg_state_index", "lisp_cg_state_rindex", "lisp_cg_state_place",
    "lisp_cg_phone_index", "lisp_cg_phone_rindex", "lisp_cg_phone_place",
    "lisp_cg_position_in_phrase", "lisp_cg_position_in_phrasep", "lisp_cg_position_in_sentence",
    "lisp_cg_state_pos", "name", "n.name", "p.name", NULL };
const int cg_num_number_feats = NUM_NUMBERS;

typedef struct cst_cg_cache_struct {
    cg_answer *answers;
    unsigned int now[3];         /* by kind */
    unsigned int clock;
    cst_item *segment, *state;
    /* the frame */
    cst_cg_score *score;
    int frame, state_index;
    float state_start, state_end, phone_start, phone_end;
    float phrase_start, phrase_end, phrase_number;
    int has_phrase;
} cg_cache;

static void cache_next(cg_cache *c, int kind)
{
    c->now[kind] = ++c->clock;
}

static void cache_segment(cg_cache *c, cst_item *segment)
{
    c->segment = segment;
    c->has_phrase = 0;
    cache_next(c,CST_CG_FEAT_SEGMENT);
}

static void cache_state(cg_cache *c, cst_item *state)
{
    c->state = state;
    cache_next(c,CST_CG_FEAT_STATE);
}

static const char *frame_name(const cg_cache *c, int frame)
{
    int s = c->state_index;
    const cst_cg_state *states = c->score->states;

    if (frame < 0 || frame >= c->score->num_frames)
        return "0";
    while (frame < states[s].first)
        s--;
    while (frame >= states[s].first + states[s].frames)
        s++;
    return states[s].name;
}

static const char *frame_text(const cg_cache *c, int which)
{
    const char *name = c->score->states[c->state_index].name;

    switch (which)
    {
    case AT_POS:
        if (!cst_streq(name,frame_name(c,c->frame-1)))
            return "b";
        return cst_streq(name,frame_name(c,c->frame+1)) ? "m" : "e";
    case AT_NEXT_NAME: return frame_name(c,c->frame+1);
    case AT_PREVIOUS_NAME: return frame_name(c,c->frame-1);
    default: return name;
    }
}

static void find_phrase(cg_cache *c)
{
#define PHRASE "R:SylStructure.parent.parent.R:Phrase.parent."
    c->phrase_start = ffeature_float(c->segment,PHRASE "daughter1.R:SylStructure.daughter1.daughter1.R:Segment.p.end");
    c->phrase_end = ffeature_float(c->segment,PHRASE "daughtern.R:SylStructure.daughtern.daughtern.R:Segment.end");
    c->phrase_number = ffeature_float(c->segment,PHRASE "lisp_cg_find_phrase_number");
    c->has_phrase = 1;
}

static float frame_number(cg_cache *c, int which)
{
#define CG_FRAME_SHIFT 0.005
    const int f = c->frame;
    float start, end;

    switch (which)
    {
    case AT_STATE_INDEX: return f - c->state_start;
    case AT_STATE_RINDEX: return c->state_end - f;
    case AT_STATE_PLACE:
        return c->state_end == c->state_start ? 0.0f : (f - c->state_start) / (c->state_end - c->state_start);
    case AT_PHONE_INDEX: return f - c->phone_start;
    case AT_PHONE_RINDEX: return c->phone_end - f;
    case AT_PHONE_PLACE:
        return c->phone_end == c->phone_start ? 0.0f : (f - c->phone_start) / (c->phone_end - c->phone_start);
    case AT_SENTENCE:
        start = ffeature_float(c->segment,"R:SylStructure.parent.parent.R:Word.first.R:SylStructure.daughter1.daughter1.R:Segment.p.end");
        end = ffeature_float(c->segment,"R:SylStructure.parent.parent.R:Word.last.R:SylStructure.daughtern.daughtern.R:Segment.end");
        return end == start ? -1.0f : (float)(((CG_FRAME_SHIFT * f) - start) / (end - start));
    default: /* AT_PHRASE, AT_PHRASEP */
        if (!c->has_phrase)
            find_phrase(c);
        if (c->phrase_end == c->phrase_start)
            return -1.0f;
        return (float)((which == AT_PHRASEP ? c->phrase_number : 0.0f) +
                       ((CG_FRAME_SHIFT * f) - c->phrase_start) / (c->phrase_end - c->phrase_start));
    }
}

static cg_answer *ask(cg_cache *c, const cst_cg_db *db, int id)
{
    const cst_cg_feat *feat = &db->feats[id];
    cg_answer *a = &c->answers[id];
    const unsigned int now = c->now[feat->kind == CST_CG_FEAT_NUMBER ? CST_CG_FEAT_FRAME : feat->kind];

    if (a->when == now)
        return a;
    a->when = now;
    a->text = NULL;
    a->text_id = -2;
    a->has_number = 0;
    if (feat->kind == CST_CG_FEAT_NUMBER)
    {
        a->number = frame_number(c,feat->which);
        a->has_number = 1;
    }
    else if (feat->kind == CST_CG_FEAT_FRAME)
        a->text = frame_text(c,feat->which);
    else
    {
        delete_val((cst_val *)(void *)a->val);
        a->val = val_inc_refcount(ffeature(feat->kind == CST_CG_FEAT_SEGMENT ? c->segment : c->state,feat->path));
        if (CST_VAL_TYPE(a->val) == CST_VAL_TYPE_STRING)
            a->text = CST_VAL_STRING(a->val);
    }
    return a;
}

static int find_string(const cst_cg_db *db, const char *text)
{
    int low = 0, high = db->num_strings - 1, mid, r;

    while (low <= high)
    {
        mid = (low + high) / 2;
        r = strcmp(text,db->strings[mid]);
        if (r == 0)
            return mid;
        else if (r < 0)
            high = mid - 1;
        else
            low = mid + 1;
    }
    return -1;
}

typedef union { unsigned int bits; float f; } cg_bits;

/* As cart_interpret(). Returns the leaf's bits */
static unsigned int climb(cg_cache *c, const cst_cg_db *db, const cst_cg_node *tree)
{
    const cst_cg_node *node = tree;
    unsigned int op;
    cg_answer *a;
    cg_bits limit;
    int r;

    while ((op = (node->head >> 8) & 255) != CST_CG_LEAF)
    {
        a = ask(c,db,node->head & 255);
        limit.bits = node->bits;
        if (op == CST_CG_IS)
        {
            if (a->text_id == -2)
                a->text_id = a->text ? find_string(db,a->text) : -1;
            r = a->text_id == (int)node->bits;
        }
        else
        {
            if (!a->has_number)
            {
                a->number = a->text ? (float)cst_atof(a->text) : val_float(a->val);
                a->has_number = 1;
            }
            r = op == CST_CG_LESS ? a->number < limit.f :
                op == CST_CG_GREATER ? a->number > limit.f : !a->text && a->number == limit.f;
        }
        node = r ? node + 1 : tree + (node->head >> 16);
    }
    return node->bits;
}

static float climb_float(cg_cache *c, const cst_cg_db *db, const cst_cg_node *tree)
{
    cg_bits leaf;
    leaf.bits = climb(c,db,tree);
    return leaf.f;
}

/* ------------------------------------------------------------------ */
/*    Sounds and their lengths                                        */
/* ------------------------------------------------------------------ */

static float state_duration(cst_cg_score *score, int type)
{
    const cst_cg_db *db = score->db;
    float zdur = 0.0f;
    int i;

    for (i=0; i < db->num_dur_models; i++)
        zdur += climb_float(score->cache,db,db->dur_trees[i]);
    zdur /= i;

    return (zdur*db->dur_stddev[type])+db->dur_mean[type];
}

cst_cg_score *new_cg_score(cst_utterance *utt)
{
    cst_cg_score *score = cst_alloc(cst_cg_score,1);
    cst_cg_db *db = val_cg_db(utt_feat_val(utt,"cg_db"));
    cst_relation *hmmstate, *segstate;
    cst_item *seg, *s, *ss;
    cst_cg_segment *g;
    cst_cg_state *st;
    const char *segname;
    int n, p, sp, size, type;

    score->utt = utt;
    score->db = db;
    hmmstate = utt_relation_create(utt,"HMMstate");
    segstate = utt_relation_create(utt,"segstate");

    for (n=0, seg=utt_rel_head(utt,"Segment"); seg; seg=item_next(seg))
        n++;
    score->num_segments = n;
    score->segments = cst_alloc(cst_cg_segment,n+1);
    for (size=p=0; p<db->num_phones; p++)
        if (db->phones[p].num_states > size)
            size = db->phones[p].num_states;
    score->states = cst_alloc(cst_cg_state,n*size+1);

    /* Build HMM state structure below the segment structure */
    for (n=0, seg=utt_rel_head(utt,"Segment"); seg; seg=item_next(seg), n++)
    {
        g = &score->segments[n];
        ss = relation_append(segstate,seg);
        g->item = ss;
        g->first_state = score->num_states;
        segname = item_feat_string(seg,"name");
        g->pause = cst_streq(segname,"pau");
        g->vowel = cst_streq(ffeature_string(seg,"ph_vc"),"+");
        for (p=0; p<db->num_phones; p++)
            if (cst_streq(segname,db->phones[p].name))
                break;
        if (p == db->num_phones)
            p = 0;  /* unknown phoneme */
        for (sp=1; sp<=db->phones[p].num_states; sp++)
        {
            s = relation_append(hmmstate,NULL);
            item_add_daughter(ss,s);
            type = db->phones[p].types[sp-1];
            item_set_string(s,"name",db->types[type]);
            item_set_int(s,"statepos",sp);
            st = &score->states[score->num_states++];
            st->item = s;
            st->name = item_feat_string(s,"name");
            st->segment = n;
            st->type = type;
        }
        g->num_states = score->num_states - g->first_state;
    }

    score->cache = cst_alloc(cg_cache,1);
    score->cache->answers = cst_alloc(cg_answer,db->num_feats+1);
    score->cache->score = score;
    for (n=0; n<score->num_states; n++)
    {
        st = &score->states[n];
        if (n == 0 || st->segment != st[-1].segment)
            cache_segment(score->cache,score->segments[st->segment].item);
        cache_state(score->cache,st->item);
        st->duration = state_duration(score,st->type);
    }
    return score;
}

void delete_cg_score(cst_cg_score *score)
{
    int i;

    if (score == NULL)
        return;
    for (i=0; i<score->db->num_feats; i++)
        delete_val((cst_val *)(void *)score->cache->answers[i].val);
    cst_free(score->cache->answers);
    cst_free(score->cache);
    cst_free(score->segments);
    cst_free(score->states);
    cst_free(score->f0);
    cst_free(score->mcep);
    cst_free(score->str);
    cst_free(score);
}

/* Copy duration up onto Segment relation */
static void finish_frames(cst_cg_score *score)
{
    cst_item *s;

    for (s = utt_rel_head(score->utt,"Segment"); s; s=item_next(s))
        item_set(s,"end",ffeature(s,"R:segstate.daughtern.end"));
}

void cg_score_own_frames(cst_cg_score *score)
{
    const float stretch = get_param_float(score->utt->features,"duration_stretch",1.0);
    const float advance = score->db->frame_advance;
    float start, end = 0.0, tok_stretch = 1.0, rdur;
    cst_cg_state *st;
    int i, n = 0;

    for (i=0; i<score->num_states; i++)
    {
        st = &score->states[i];
        start = end;
        if (i == 0 || st->segment != st[-1].segment)
        {
            tok_stretch = ffeature_float(score->segments[st->segment].item,"R:SylStructure.parent.parent.R:Token.parent.local_duration_stretch");
            if (tok_stretch == 0)
                tok_stretch = 1.0;
        }
        rdur = tok_stretch*stretch*st->duration;
        /* Guarantee duration to be alt least one frame */
        if (rdur < advance)
            end = start + advance;
        else
            end = start + rdur;
        item_set_float(st->item,"end",end);
        st->first = n;
        while ((n * advance) <= end)
            n++;
        st->frames = n - st->first;
    }
    score->num_frames = n;
    finish_frames(score);
}

void cg_score_set_frames(cst_cg_score *score, const int *frames)
{
    cst_cg_state *st;
    int i, n = 0;

    for (i=0; i<score->num_states; i++)
    {
        st = &score->states[i];
        st->first = n;
        st->frames = frames[i] < 1 ? 1 : frames[i];
        n += st->frames;
        item_set_float(st->item,"end",n*score->db->frame_advance);
    }
    score->num_frames = n;
    finish_frames(score);
}

/* ------------------------------------------------------------------ */
/*    The numbers of every frame                                      */
/* ------------------------------------------------------------------ */

static int first_frame(const cst_cg_state *s) { return s->frames ? s->first : 0; }
static int last_frame(const cst_cg_state *s) { return s->frames ? s->first + s->frames - 1 : 0; }

static float catmull_rom_spline(float p,float p0,float p1,float p2,float p3)
/* http://www.mvps.org/directx/articles/ */
{
    float q;

    q = ( 0.5f * 
          ( ( 2.0f * p1 ) +
            ( p * (-p0 + p2) ) +
            ( (p*p) * (((2.0f * p0) - (5.0f * p1)) +
                       ((4.0f * p2) - p3))) +
            ( (p*p*p) * (-p0 +
                         ((3.0f * p1) - (3.0f * p2)) +
                         p3))));
     /*    (set! q (* 0.5 (+ (* 2 p1) 
           (* (+ (* -1 p0) p2) p)
            (* (+ (- (* 2 p0) (* 5 p1)) (- (* 4 p2) p3)) (* p p))
            (* (+ (* -1 p0) (- (* 3 p1) (* 3 p2)) p3) (* p p p)))))
     */
    return q;
}


/* The first and last frame of a syllable */
static int syllable_frames(const cst_cg_score *score, const cst_item *syl, int *at, int *start, int *end)
{
    const cst_item *first = item_daughter(item_as(syl,"SylStructure"));
    const cst_item *last = item_last_daughter(item_as(syl,"SylStructure"));
    const cst_cg_segment *g;
    int i;

    *start = *end = 0;
    for (i = *at; i < score->num_segments && !item_equal(score->segments[i].item,first); i++);
    if (i == score->num_segments)
        return 0;
    *at = i;
    g = &score->segments[i];
    *start = first_frame(&score->states[g->first_state]);
    for (; i < score->num_segments && !item_equal(score->segments[i].item,last); i++);
    if (i == score->num_segments)
        return 0;
    g = &score->segments[i];
    *end = last_frame(&score->states[g->first_state + g->num_states - 1]);
    return 1;
}

static void interpolate_f0(cst_cg_score *score)
{
    float start_f0, mid_f0, end_f0, nmid_f0, pmid_f0, m;
    float *f0 = score->f0;
    int start_index, end_index, mid_index, nsi, nei, i, at = 0, next_at;
    cst_item *syl;

    start_f0 = mid_f0 = end_f0 = -1.0;
    for (syl=utt_rel_head(score->utt,"Syllable"); syl; syl=item_next(syl))
    {
        syllable_frames(score,syl,&at,&start_index,&end_index);
        mid_index = (start_index + end_index)/2;
        if (end_index <= start_index)
            continue;

        start_f0 = f0[start_index];
        if (end_f0 > 0.0)
            start_f0 = end_f0;  /* not first time through */
        if (mid_f0 < 0.0)
            pmid_f0 = start_f0;  /* first time through */
        else
            pmid_f0 = mid_f0;
        mid_f0 = f0[mid_index];
        if (item_next(syl)) /* not last syllable */
            end_f0 = (f0[end_index-1]+f0[end_index])/2.0f;
        else
            end_f0 = f0[end_index-1];
        nmid_f0 = end_f0; /* in case there is no next syl */

        if (item_next(syl))
        {
            next_at = at;
            syllable_frames(score,item_next(syl),&next_at,&nsi,&nei);
            nmid_f0 = f0[(nsi + nei)/2];
        }
        /* start to mid syl */
        m = 1.0f / (mid_index - start_index);
        for (i=0; ((start_index+i)<mid_index); i++)
            f0[start_index+i] = catmull_rom_spline(i*m,pmid_f0,start_f0,mid_f0,end_f0);

        /* mid syl to end */
        m = 1.0f / (end_index - mid_index);
        for (i=0; ((mid_index+i)<end_index); i++)
            f0[mid_index+i] = catmull_rom_spline(i*m,start_f0,mid_f0,end_f0,nmid_f0);
    }
}

/* Smooth F0 and mark unvoice frames as 0.0 */
static void smooth_f0(cst_cg_score *score, const float *voicing)
{
    const cst_features *feats = score->utt->features;
    const cst_cg_db *db = score->db;
    float base_mean, base_stddev, mean, stddev, x;
    const cst_cg_segment *g;
    int i, f, end;

    interpolate_f0(score);

    base_mean = get_param_float(feats,"int_f0_target_mean",db->f0_mean);
    base_mean *= get_param_float(feats,"f0_shift",1.0);
    base_stddev = get_param_float(feats,"int_f0_target_stddev",db->f0_stddev);

    for (i=0; i<score->num_segments; i++)
    {
        g = &score->segments[i];
        mean = ffeature_float(g->item,"R:SylStructure.parent.parent.R:Token.parent.local_f0_mean");
        if (mean == 0.0)
            mean = base_mean;
        /* ffeature_float returns 0 by default, shifted to allow 0 to be passed. */
        stddev = ffeature_float(g->item,"R:SylStructure.parent.parent.R:Token.parent.local_f0_range");
        stddev = stddev > 0.0 ? stddev - 1.0f : base_stddev;
        f = score->states[g->first_state].first;
        end = score->states[g->first_state+g->num_states-1].first + score->states[g->first_state+g->num_states-1].frames;
        for (; f<end; f++)
        {
            /* Even though the range is 0-10, I *do* mean 0.5 */
            if (g->pause || !(g->vowel || voicing[f] > 0.5f))
            {
                score->f0[f] = 0.0;
                continue;
            }
            /* scale the F0 -- which normally wont change it at all */
            x = (((score->f0[f]-db->f0_mean)/db->f0_stddev)*stddev)+mean;
            score->f0[f] = x < 50 ? 50 : x > 700 ? 700 : x;
        }
    }
}

void cg_score_predict(cst_cg_score *score)
{
    cst_cg_db *db = score->db;
    const int frames = score->num_frames, models = db->num_param_models;
    cg_cache *c = score->cache;
    const float magic_covariance = 0.0962f; /* for a variance of 0, see mlpg.cc in festival */
    float *pdf, *voicing, *unpacked, *all, *p, *u, gain = 1.0, f0, v;
    int *last;
    const cst_cg_segment *g = NULL;
    const cst_cg_state *st;
    int s, i, j, f, pm, leaf, changed;

    cst_free(score->f0);
    cst_free(score->mcep);
    cst_free(score->str);
    score->f0 = cst_alloc(float,frames+1);
    score->mcep = cst_alloc(float,frames*CST_CG_MCEP+1);
    score->str = cst_alloc(float,frames*CST_CG_STR+1);
    pdf = cst_alloc(float,frames*CST_CG_MCEP*4+1);
    voicing = cst_alloc(float,frames+1);
    unpacked = cst_alloc(float,CST_CG_ROW*models);
    all = cst_alloc(float,CST_CG_ROW);
    last = cst_alloc(int,models);
    for (pm=0; pm<models; pm++)
        last[pm] = -1;

    for (s=0; s<score->num_states; s++)
    {
        st = &score->states[s];
        if (s == 0 || st->segment != st[-1].segment)
        {
            g = &score->segments[st->segment];
            cache_segment(c,g->item);
            gain = ffeature_float(g->item,"R:SylStructure.parent.parent.R:Token.parent.local_gain");
            if (gain == 0.0) gain = 1.0;
            c->phone_start = first_frame(&score->states[g->first_state]);
            c->phone_end = last_frame(&score->states[g->first_state+g->num_states-1]);
        }
        cache_state(c,st->item);
        c->state_index = s;
        c->state_start = first_frame(st);
        c->state_end = last_frame(st);

        for (i=st->first; i<st->first+st->frames; i++)
        {
            c->frame = i;
            cache_next(c,CST_CG_FEAT_FRAME);

            /* Predict F0 */
            for (f0=pm=0; pm<db->num_f0_models; pm++)
                f0 += climb_float(c,db,db->f0_trees[pm][st->type]);
            f0 /= db->num_f0_models;
            score->f0[i] = f0 < 50.0 ? 0.0 : f0;

            /* Predict spectral coeffs: the average of all models */
            for (changed=pm=0; pm<models; pm++)
            {
                leaf = (int)climb(c,db,db->param_trees[pm][st->type]);
                if (leaf != last[pm])
                {
                    cst_cg_row(db,pm,leaf,unpacked + pm*CST_CG_ROW);
                    last[pm] = leaf;
                    changed = 1;
                }
            }
            if (changed)
            {
                const float part = 1.0f / models;
                for (j=0; j<CST_CG_ROW; j++)
                    all[j] = unpacked[j]*part;
                for (pm=1; pm<models; pm++)
                    for (j=0, u=unpacked + pm*CST_CG_ROW; j<CST_CG_ROW; j++)
                        all[j] += u[j]*part;
            }
            for (v=pm=0; pm<models; pm++) /* average voicing for cluster */
            {
                v /= (float)(pm+1);
                v += unpacked[pm*CST_CG_ROW + CST_CG_ROW_VOICING] / (float)(pm+1);
            }
            voicing[i] = v;

            /* means and variances of the coefficients, then of their slopes */
            p = pdf + i*CST_CG_MCEP*4;
            if (changed || i == 0)
            {
                for (j=0, u=all; j<CST_CG_MCEP; j++, u+=2, p+=4)
                {
                    const float *d = u + CST_CG_MCEP*2;
                    p[0] = u[0];
                    f0 = u[1]*u[1];
                    p[1] = 1.0f / (f0 > 0 ? f0 : magic_covariance);
                    p[2] = d[0];
                    f0 = d[1]*d[1];
                    p[3] = 1.0f / (f0 > 0 ? f0 : magic_covariance);
                }
                p = pdf + i*CST_CG_MCEP*4;
            }
            else
                memcpy(p,p - CST_CG_MCEP*4,sizeof(float)*CST_CG_MCEP*4);
            p[0] = all[0]*gain; /* Apply local gain to c0 */

            for (j=0; j<CST_CG_STR; j++)
                score->str[i*CST_CG_STR+j] = all[CST_CG_ROW_STR+j];
        }
    }

    smooth_f0(score,voicing);
    cst_mlpg(pdf,frames,db->window,score->mcep);

    cst_free(pdf);
    cst_free(voicing);
    cst_free(unpacked);
    cst_free(all);
    cst_free(last);
}

/* */
cst_utterance *cg_synth(cst_utterance *utt)
{
    cst_cg_score *score = new_cg_score(utt);
    cst_vocoder *v;
    cst_wave *w = new_wave();
    float out[CST_VOCODER_MAX_FRAME];
    const int frame = (int)(0.5f + score->db->frame_advance * score->db->sample_rate);
    int i, j, n, pos = 0;

    cg_score_own_frames(score);
    w->sample_rate = score->db->sample_rate;
    if (feat_present(utt->features,"only_length"))
    {   /* a wave without samples */
        w->num_samples = score->num_frames > 1 ? (score->num_frames-1) * frame : 0;
        utt_set_wave(utt,w);
        delete_cg_score(score);
        return utt;
    }
    cg_score_predict(score);

    v = new_vocoder(score->db,score->db->mlsa_alpha,1);
    cst_wave_resize(w,score->num_frames * frame,1);
    for (i=0; i<score->num_frames; i++)
    {
        n = vocoder_frame(v,score->f0[i],score->mcep + i*CST_CG_MCEP,score->str + i*CST_CG_STR,out);
        for (j=0; j<n; j++)
            w->samples[pos++] = out[j] >= 32767.0f ? 32767 : out[j] <= -32768.0f ? -32768 : (short)out[j];
    }
    w->num_samples = pos;
    utt_set_wave(utt,w);

    delete_vocoder(v);
    delete_cg_score(score);
    return utt;
}
