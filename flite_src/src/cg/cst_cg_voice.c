/*************************************************************************/
/*                                                                       */
/*                  Language Technologies Institute                      */
/*                     Carnegie Mellon University                        */
/*                      Copyright (c) 2010-2017                          */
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
/*             Author:  Alok Parlikar (aup@cs.cmu.edu)                   */
/*               Date:  April 2010                                       */
/*************************************************************************/
/*                                                                       */
/*  A clustergen generic voice, that can load from a file                */
/*                                                                       */
/*************************************************************************/
/*  Modified for Godot (2026): rewritten for a compact file with one model   */
/*  in 8 bits and the dictionary. Its parts are used where they are, or read */
/*  from the file when they are needed. Made by VoiceTest/compact_voice.py.  */
/*************************************************************************/

#include "cst_cg.h"
#include "cst_error.h"
#include "cst_string.h"

/* The file, all numbers little endian:
   - words that are read when it is opened, in the order of cst_cg_use_voice()
   - the tree of the lengths
   - for each type its pitch tree, its timbre tree, its rows (CST_CG_ROW bytes each)
   - the dictionary, cut into pages between two words. Each starts with a 0 byte and
     is a small dictionary for lex_lookup()
   - the spelling rules
   Every part starts at a multiple of 4. */
#define MAGIC_0 0x54494c46u   /* FLIT */
#define MAGIC_1 0x3856u       /* V8 */

typedef union { unsigned int bits; float f; } float_bits;

/* ------------------------------------------------------------------ */
/*    What stays in memory                                            */
/* ------------------------------------------------------------------ */

typedef struct memory_block_struct {
    struct memory_block_struct *next;
    size_t used, size;
    double align;
} memory_block;
#define MEMORY_BLOCK 4096

typedef struct cst_cg_memory_struct {
    memory_block *blocks;     /* freed at once */
    lex_pages pages;
    unsigned char *page;      /* the last one that was read */
    unsigned int page_at;
    cst_lts_model *rules;
} voice_memory;

#define TAKE(DB,TYPE,N) ((TYPE *)take((DB)->memory,sizeof(TYPE)*(N)))
static void *take(voice_memory *m, size_t bytes)
{
    memory_block *b = m->blocks;
    void *p;

    bytes = (bytes + 7) & ~(size_t)7;
    if (b == NULL || b->size - b->used < bytes)
    {
        size_t size = bytes > MEMORY_BLOCK/4 ? bytes : MEMORY_BLOCK;
        b = (memory_block *)(void *)cst_alloc(char,sizeof(memory_block) + size);
        b->size = size;
        if (m->blocks && size == bytes)
        {   /* large ones go behind, so that there is still room in the first */
            b->next = m->blocks->next;
            m->blocks->next = b;
        }
        else
        {
            b->next = m->blocks;
            m->blocks = b;
        }
    }
    p = (char *)(b + 1) + b->used;
    b->used += bytes;
    return p;
}

void delete_cg_db(cst_cg_db *db)
{
    memory_block *b, *n;

    if (db == NULL)
        return;
    if (db->lexicon)
        delete_val(db->lexicon->lex_addenda);
    if (db->source.close)
        db->source.close(db->source.from);
    for (b=db->memory->blocks; b; b=n)
    {
        n = b->next;
        cst_free(b);
    }
    cst_free(db->memory->page);
    cst_free(db->memory->rules);
    cst_free(db->memory);
    cst_free(db);
}

/* ------------------------------------------------------------------ */
/*    Parts                                                           */
/* ------------------------------------------------------------------ */

const void *cst_cg_part(const cst_cg_db *db, unsigned int at, void *buffer, unsigned int bytes)
{
    if (db->source.all)
        return db->source.all + at;
    if (db->source.fetch(db->source.from,at,buffer,bytes))
        return buffer;
    cst_errmsg("cg voice: can't read from its file\n");
    return NULL;
}

static void swap_words(unsigned int *w, int n)
{
    for (; n > 0; n--, w++)
        *w = (*w >> 24) | ((*w >> 8) & 0xff00) | ((*w << 8) & 0xff0000) | (*w << 24);
}

const cst_cg_node *cst_cg_trees(const cst_cg_db *db, unsigned int at, cst_cg_node *buffer, int nodes)
{
    const void *t = cst_cg_part(db,at,buffer,nodes*sizeof(cst_cg_node));
    int i;

    if (t == NULL)
        for (i=0; i<nodes; i++)
        {
            buffer[i].head = CST_CG_LEAF << 8;
            buffer[i].bits = 0;
        }
#ifdef WORDS_BIGENDIAN
    else if (t == buffer)
        swap_words((unsigned int *)buffer,nodes*2);
#endif
    return t ? (const cst_cg_node *)t : buffer;
}

void cst_cg_swap_trees(const cst_cg_db *db, unsigned char *all)
{
    int i;

    swap_words((unsigned int *)(void *)(all + db->dur_at),db->dur_nodes*2);
    for (i=0; i<db->num_types; i++)
        swap_words((unsigned int *)(void *)(all + db->types[i].at),(db->types[i].f0_nodes + db->types[i].param_nodes)*2);
}

/* ------------------------------------------------------------------ */
/*    The dictionary                                                  */
/* ------------------------------------------------------------------ */

static const unsigned char *get_page(void *from, unsigned int at, unsigned int bytes)
{
    const cst_cg_db *db = (const cst_cg_db *)from;
    voice_memory *m = db->memory;

    if (db->source.all)
        return db->source.all + at;
    if (m->page_at != at)
    {
        m->page_at = cst_cg_part(db,at,m->page,bytes) ? at : 0;
        if (m->page_at == 0)
            return NULL;
    }
    return m->page;
}

static const cst_lts_model *get_rules(void *from)
{
    const cst_cg_db *db = (const cst_cg_db *)from;
    voice_memory *m = db->memory;

    if (db->source.all == NULL)
        m->rules = cst_alloc(cst_lts_model,db->rules_bytes);
    return (const cst_lts_model *)cst_cg_part(db,db->rules_at,m->rules,db->rules_bytes);
}

void cst_cg_forget_rules(cst_cg_db *db)
{
    voice_memory *m = db->memory;

    db->rules->models = NULL;
    cst_free(m->rules);
    m->rules = NULL;
}

/* ------------------------------------------------------------------ */
/*    Opening                                                         */
/* ------------------------------------------------------------------ */

int cst_cg_header(const unsigned int *w, unsigned int *words, unsigned int *bytes)
{
    if (w[0] != MAGIC_0 || w[1] != MAGIC_1 || w[2] == 0)
        return 0;
    *words = w[3];
    *bytes = w[4];
    if (w[2] == CST_CG_VERSION &&
        (w[3] < CST_CG_HEADER_WORDS || w[3] > (1u<<20) || w[4] < w[3]*4 || w[4] > (1u<<30)))
        return 0;
    return (int)w[2];
}

typedef struct cursor_struct {
    const unsigned int *w, *end;
    unsigned int bytes;       /* of the whole file */
    int ok;
} cursor;

static unsigned int next(cursor *c)
{
    if (c->w < c->end)
        return *c->w++;
    c->ok = 0;
    return 0;
}

static float next_float(cursor *c)
{
    float_bits v;
    v.bits = next(c);
    return v.f;
}

static int next_count(cursor *c)
{
    unsigned int n = next(c);
    if (n <= (unsigned int)(c->end - c->w))
        return (int)n;
    c->ok = 0;
    return 0;
}

static const char *next_string(cst_cg_db *db, cursor *c)
{
    unsigned int n = next(c), i, v = 0;
    char *s;

    if (n/4 > (unsigned int)(c->end - c->w))
    {
        c->ok = 0;
        n = 0;
    }
    s = TAKE(db,char,n+1);
    for (i=0; i<n; i++)
    {
        if (i%4 == 0)
            v = next(c);
        s[i] = (char)((v >> (i%4*8)) & 255);
    }
    return s;
}

/* A part of the file has to be in it */
static void check(cursor *c, unsigned int at, unsigned int n, unsigned int size)
{
    if (at % 4 || at > c->bytes || n > (c->bytes - at)/size)
        c->ok = 0;
}

static void read_words(cst_cg_db *db, cursor *c)
{
    voice_memory *m = db->memory;
    cst_cg_type *types;
    cst_cg_phone *phones;
    cst_cg_feat *feats;
    const char **first;
    unsigned int *at, *bytes, largest = 0;
    int *states, i, j;

    db->name = next_string(db,c);
    db->language = next_string(db,c);
    db->copyright = next_string(db,c);
    db->sample_rate = next(c);
    db->f0_mean = next_float(c);
    db->f0_stddev = next_float(c);
    db->frame_advance = next_float(c);
    db->gain = next_float(c);
    db->mlsa_alpha = next_float(c);
    db->mlsa_beta = next_float(c);
    for (i=0; i<3; i++)
        db->window[i] = next_float(c);
    db->ME_num = next(c);
    db->ME_order = next(c);
    if (db->ME_num != CST_CG_STR || db->ME_order < 1 || db->ME_order > CST_CG_MAX_ME)
        c->ok = 0;
    for (i=0; i<db->ME_num && c->ok; i++)
        for (j=0; j<db->ME_order; j++)
            db->me_h[i][j] = next_float(c);

    db->num_types = next_count(c);
    types = TAKE(db,cst_cg_type,db->num_types);
    db->types = types;
    for (i=0; i<db->num_types; i++)
    {
        types[i].name = next_string(db,c);
        types[i].dur_mean = next_float(c);
        types[i].dur_stddev = next_float(c);
        types[i].at = next(c);
        types[i].f0_nodes = next(c) & 0xffff;
        types[i].param_nodes = next(c) & 0xffff;
        types[i].rows = next(c) & 0xffff;
        j = types[i].f0_nodes + types[i].param_nodes;
        if (types[i].f0_nodes == 0 || types[i].param_nodes == 0 || types[i].rows == 0)
            c->ok = 0;
        check(c,types[i].at,j*sizeof(cst_cg_node) + types[i].rows*CST_CG_ROW,1);
        if (j > db->max_nodes)
            db->max_nodes = j;
    }
    db->num_phones = next_count(c);
    phones = TAKE(db,cst_cg_phone,db->num_phones);
    db->phones = phones;
    for (i=0; i<db->num_phones; i++)
    {
        phones[i].name = next_string(db,c);
        phones[i].num_states = next_count(c);
        states = TAKE(db,int,phones[i].num_states);
        phones[i].types = states;
        for (j=0; j<phones[i].num_states; j++)
        {
            states[j] = next(c);
            if (states[j] < 0 || states[j] >= db->num_types)
                c->ok = 0;
        }
    }
    db->num_feats = next_count(c);
    feats = TAKE(db,cst_cg_feat,db->num_feats);
    db->feats = feats;
    for (i=0; i<db->num_feats; i++)
    {
        feats[i].kind = next(c);
        feats[i].which = next(c);
        feats[i].path = next_string(db,c);
        if (feats[i].kind < CST_CG_FEAT_SEGMENT || feats[i].kind > CST_CG_FEAT_NUMBER)
            c->ok = 0;
    }
    db->num_strings = next_count(c);
    db->strings = TAKE(db,const char *,db->num_strings);
    for (i=0; i<db->num_strings; i++)
        db->strings[i] = next_string(db,c);
    for (i=0; i<CST_CG_ROW; i++)
    {
        db->min[i] = next_float(c);
        db->range[i] = next_float(c);
    }
    db->dur_at = next(c);
    db->dur_nodes = next(c) & 0xffff;
    check(c,db->dur_at,db->dur_nodes,sizeof(cst_cg_node));
    db->rules_at = next(c);
    db->rules_bytes = next(c);
    check(c,db->rules_at,db->rules_bytes,1);

    m->pages.num = next_count(c);
    first = TAKE(db,const char *,m->pages.num);
    at = TAKE(db,unsigned int,m->pages.num);
    bytes = TAKE(db,unsigned int,m->pages.num);
    for (i=0; i<m->pages.num; i++)
    {
        at[i] = next(c);
        bytes[i] = next(c);
        first[i] = next_string(db,c);
        check(c,at[i],bytes[i],1);
        if (bytes[i] > largest)
            largest = bytes[i];
    }
    m->pages.first = first;
    m->pages.at = at;
    m->pages.bytes = bytes;
    if (!db->num_types || !db->num_phones || !db->dur_nodes || !db->rules_bytes || !m->pages.num)
        c->ok = 0;
    if (c->ok && db->source.all == NULL)
        m->page = cst_alloc(unsigned char,largest);
}

cst_voice *cst_cg_use_voice(const unsigned int *w, cst_cg_source source,
                            void (*lang_init)(cst_voice *v), const cst_lexicon *lexicon)
{
    cst_cg_db *db = cst_alloc(cst_cg_db,1);
    cst_voice *vox;
    cursor c;
    unsigned int words;

    db->source = source;
    db->memory = cst_alloc(voice_memory,1);
    if (cst_cg_header(w,&words,&c.bytes) != CST_CG_VERSION)
    {
        delete_cg_db(db);
        return NULL;
    }
    c.w = w + CST_CG_HEADER_WORDS;
    c.end = w + words;
    c.ok = 1;
    db->lexicon = TAKE(db,cst_lexicon,1);
    db->rules = TAKE(db,cst_lts_rules,1);
    *db->lexicon = *lexicon;
    *db->rules = *lexicon->lts_rule_set;
    db->rules->models = NULL;
    db->lexicon->lts_rule_set = db->rules;
    db->lexicon->lex_addenda = NULL;
    db->lexicon->pages = &db->memory->pages;
    db->memory->pages.get = get_page;
    db->memory->pages.get_rules = get_rules;
    db->memory->pages.from = db;

    read_words(db,&c);
    if (!c.ok)
    {
        cst_errmsg("cg voice: this voice is broken\n");
        delete_cg_db(db);
        return NULL;
    }

    vox = new_voice();
    lang_init(vox);
    vox->name = db->name;
    feat_set_string(vox->features,"name",db->name);
    feat_set(vox->features,"lexicon",lexicon_val(db->lexicon));
    feat_set(vox->features,"postlex_func",uttfunc_val(lexicon->postlex));
    feat_set(vox->features,"cg_db",cg_db_val(db));
    return vox;
}
