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
/*  Modified for Godot (2026): reads .flitevox files from anywhere, only as  */
/*  many models as wanted, into a few blocks of memory. Also reads, writes   */
/*  and uses in place a compact voice: one model in 8 bits.                  */
/*************************************************************************/

#include "cst_cg.h"
#include "cst_endian.h"
#include "cst_error.h"
#include "cst_file.h"
#include "cst_string.h"
#include "flite.h"

/* ------------------------------------------------------------------ */
/*    Memory that is freed at once                                    */
/* ------------------------------------------------------------------ */

typedef struct memory_block_struct {
    struct memory_block_struct *next;
    size_t used, size;
    double align;
} memory_block;
#define MEMORY_BLOCK 16384

static void *take(void **memory, size_t bytes)
{
    memory_block *b = (memory_block *)*memory, *n;
    void *p;

    bytes = (bytes + 7) & ~(size_t)7;
    if (b == NULL || b->size - b->used < bytes)
    {
        size_t size = bytes > MEMORY_BLOCK/4 ? bytes : MEMORY_BLOCK;
        n = (memory_block *)cst_alloc(char,sizeof(memory_block) + size);
        n->size = size;
        if (b && size == bytes)
        {   /* large ones go behind, so that there is still room in the first */
            n->next = b->next;
            b->next = n;
        }
        else
        {
            n->next = b;
            *memory = n;
        }
        b = n;
    }
    p = (char *)(b + 1) + b->used;
    b->used += bytes;
    return p;
}
#define TAKE(DB,TYPE,N) ((TYPE *)take(&(DB)->memory,sizeof(TYPE)*(N)))

static const char *take_string(cst_cg_db *db, const char *s)
{
    char *p = TAKE(db,char,strlen(s)+1);
    strcpy(p,s);
    return p;
}

static void free_memory(void *memory)
{
    memory_block *b = (memory_block *)memory, *n;

    for (; b; b=n)
    {
        n = b->next;
        cst_free(b);
    }
}

void delete_cg_db(cst_cg_db *db)
{
    if (db == NULL)
        return;
    if (db->fetch_close)
        db->fetch_close(db->fetch_from);
    free_memory(db->memory);
    cst_free(db);
}

/* ------------------------------------------------------------------ */
/*    Rows                                                            */
/* ------------------------------------------------------------------ */

typedef union { unsigned int bits; float f; } float_bits;

static const unsigned char *find_row(cst_cg_db *db, int model, int row)
{
    cst_cg_model *m = &db->models[model];
    const int block = row / CST_CG_BLOCK, bytes = CST_CG_BLOCK*db->row_bytes;
    int i, oldest = 0, rows;

    if (m->blocks)
        return m->blocks[block] + (row % CST_CG_BLOCK)*db->row_bytes;

    for (i=0; i<CST_CG_FETCH_SLOTS; i++)
    {
        if (db->slot_used[i] && db->slot_model[i] == model && db->slot_block[i] == block)
            break;
        if (db->slot_used[i] < db->slot_used[oldest])
            oldest = i;
    }
    if (i == CST_CG_FETCH_SLOTS)
    {
        i = oldest;
        rows = m->num_rows - block*CST_CG_BLOCK;
        if (rows > CST_CG_BLOCK)
            rows = CST_CG_BLOCK;
        if (!db->fetch(db->fetch_from,m->at + (long)block*bytes,db->slots + i*bytes,(long)rows*db->row_bytes))
        {
            cst_errmsg("cg voice: can't read its numbers\n");
            memset(db->slots + i*bytes,0,bytes);
        }
        db->slot_model[i] = model;
        db->slot_block[i] = block;
    }
    db->slot_used[i] = ++db->slot_clock;
    return db->slots + i*bytes + (row % CST_CG_BLOCK)*db->row_bytes;
}

void cst_cg_row(cst_cg_db *db, int model, int row, float *v)
{
    const unsigned char *b;
    const unsigned short *m;
    const float * const *q;
    int i;

    if (row < 0 || row >= db->models[model].num_rows)
        row = 0;
    b = find_row(db,model,row);
    m = (const unsigned short *)(const void *)b;
    if (db->shape == CST_CG_SHAPE_8)
        for (i=0; i<CST_CG_ROW; i++)
            v[i] = db->min[i] + b[i]*db->range[i];
    else if (db->shape == CST_CG_SHAPE_16)
        for (i=0; i<CST_CG_ROW; i++)
            v[i] = db->min[i] + m[i]*db->range[i];
    else
    {   /* The columns of the table are numbered as in the file: two for the
           pitch, two for each number of the timbre and its slope, two for each band */
        q = db->models[model].table;
        for (i=0; i<25; i++)          /* mcep static mean/stddev */
        {
            v[i*2] = q[2+i*2][m[i]>>8];
            v[i*2+1] = q[2+i*2+1][m[i]&255];
        }
        for (i=0; i<12; i++)          /* mcep deltas: only their stddev */
        {
            v[50+i*4] = v[50+i*4+2] = 0.0f;
            v[50+i*4+1] = q[52+i*4+1][m[25+i]>>8];
            v[50+i*4+3] = q[52+i*4+3][m[25+i]&255];
        }
        v[98] = 0.0f;
        v[99] = q[101][m[37]>>8];
        v[100] = q[102][m[37]&255];
        v[101] = q[104][m[38]>>8];
        v[102] = q[106][m[38]&255];
        v[103] = q[108][m[39]>>8];
        v[104] = q[110][m[39]&255];
        v[105] = q[112][m[40]>>8];
    }
}

/* ------------------------------------------------------------------ */
/*    .flitevox files                                                 */
/* ------------------------------------------------------------------ */

static const char * const flitevox_header = "CMU_FLITE_CG_VOXDATA-v2.0";
#define CHANNELS 114

typedef struct loaded_tree_struct {
    cst_cg_node *nodes;
    int num_nodes;
    struct loaded_tree_struct *next;
} loaded_tree;

typedef struct reader_struct {
    long (*read)(void *from, void *to, long bytes);
    void *from;
    int swap, failed;
    int at, have;
    unsigned char buffer[4096];

    void *scratch;            /* memory for while it is loaded */
    cst_cg_db *db;
    loaded_tree *trees;
    int num_strings, max_strings, num_feats, max_feats;
    const char **strings;
    cst_cg_feat *feats;
} reader;

static void get(reader *r, void *to, long bytes)
{
    unsigned char *p = (unsigned char *)to;
    long n;

    while (bytes > 0 && !r->failed)
    {
        if (r->at == r->have)
        {
            if (p && bytes >= (long)sizeof(r->buffer))
            {   /* directly */
                n = r->read(r->from,p,bytes);
                if (n != bytes)
                    r->failed = 1;
                return;
            }
            r->at = 0;
            r->have = (int)r->read(r->from,r->buffer,sizeof(r->buffer));
            if (r->have <= 0)
            {
                r->have = 0;
                r->failed = 1;
                break;
            }
        }
        n = r->have - r->at < bytes ? r->have - r->at : bytes;
        if (p)
        {
            memcpy(p,r->buffer + r->at,n);
            p += n;
        }
        r->at += n;
        bytes -= n;
    }
    if (r->failed && p)
        memset(p,0,bytes);
}

static int get_int(reader *r)
{
    int v = 0;
    get(r,&v,sizeof(v));
    return r->swap ? SWAPINT(v) : v;
}

static unsigned short get_short(reader *r)
{
    unsigned short v = 0;
    get(r,&v,sizeof(v));
    return r->swap ? SWAPSHORT(v) : v;
}

static float get_float(reader *r)
{
    float_bits v;
    v.bits = (unsigned int)get_int(r);
    return v.f;
}

/* How much of something follows. The largest is far below the limit */
static int get_count(reader *r)
{
    int n = get_int(r);
    if (n < 0 || n > (1<<27))
    {
        r->failed = 1;
        return 0;
    }
    return n;
}

static char *get_string(reader *r, char *to, int size)
{
    int n = get_count(r), m = n < size ? n : size-1;
    get(r,to,m);
    get(r,NULL,n-m);
    to[m] = '\0';
    return to;
}

static const char *get_new_string(reader *r)
{
    int n = get_count(r);
    char *s = (char *)take(&r->db->memory,n+1);
    get(r,s,n);
    s[n] = '\0';
    return s;
}

static int add_string(reader *r, const char *s)
{
    int i;

    for (i=0; i<r->num_strings; i++)
        if (cst_streq(s,r->strings[i]))
            return i;
    if (i == r->max_strings)
    {
        r->max_strings = i*2 + 64;
        r->strings = cst_realloc(r->strings,const char *,r->max_strings);
    }
    r->strings[i] = take_string(r->db,s);
    return r->num_strings++;
}

/* A question gets the span that its answer holds for. of_frames: asked for each
   frame, not for each state */
static int add_feat(reader *r, const char *name, int of_frames)
{
    static const char * const to_state = "R:mcep_link.parent.";
    static const char * const to_segment = "R:segstate.parent.";
    cst_cg_feat f;
    int i;

    f.kind = CST_CG_FEAT_STATE;
    f.which = 0;
    f.path = name;
    if (of_frames)
    {
        if (strncmp(name,to_state,strlen(to_state)) == 0)
            f.path += strlen(to_state);
        else
        {
            for (i=0; cg_frame_feats[i]; i++)
                if (cst_streq(name,cg_frame_feats[i]))
                    break;
            if (cg_frame_feats[i] == NULL)
            {
                cst_errmsg("cg voice: unknown question %s\n",name);
                r->failed = 1;
                return 0;
            }
            f.kind = i < cg_num_number_feats ? CST_CG_FEAT_NUMBER : CST_CG_FEAT_FRAME;
            f.which = i;
            f.path = "";
        }
    }
    if (f.kind == CST_CG_FEAT_STATE && strncmp(f.path,to_segment,strlen(to_segment)) == 0)
    {
        f.kind = CST_CG_FEAT_SEGMENT;
        f.path += strlen(to_segment);
    }
    for (i=0; i<r->num_feats; i++)
        if (r->feats[i].kind == f.kind && r->feats[i].which == f.which && cst_streq(r->feats[i].path,f.path))
            return i;
    if (i == 256)
    {
        cst_errmsg("cg voice: too many questions\n");
        r->failed = 1;
        return 0;
    }
    if (i == r->max_feats)
    {
        r->max_feats = i*2 + 64;
        r->feats = cst_realloc(r->feats,cst_cg_feat,r->max_feats);
    }
    f.path = take_string(r->db,f.path);
    r->feats[i] = f;
    return r->num_feats++;
}

/* leaves: 0 for floats, 1 for rows. Not kept if keep is 0 */
static const cst_cg_node *get_tree(reader *r, int of_frames, int leaves, int keep)
{
    int i, n = get_count(r), type, ids[256], feats;
    unsigned char feat, op;
    unsigned short no;
    float_bits v;
    cst_cg_node *nodes;
    loaded_tree *t;
    char s[200];

    if (n > 65536 || n == 0)
        r->failed = 1;
    if (r->failed)
        return NULL;
    nodes = keep ? TAKE(r->db,cst_cg_node,n) : NULL;
    for (i=0; i<n; i++)
    {
        get(r,&feat,1);
        get(r,&op,1);
        no = get_short(r);
        type = (short)get_short(r);
        if (type == CST_VAL_TYPE_STRING)
        {
            get_string(r,s,sizeof(s));
            v.bits = keep ? add_string(r,s) : 0;
            if (op == CST_CART_OP_LESS || op == CST_CART_OP_GREATER)
                v.f = (float)cst_atof(s);
        }
        else if (type == CST_VAL_TYPE_FLOAT)
        {
            v.f = get_float(r);
            if (op == CST_CART_OP_LEAF && leaves)
                v.bits = (int)v.f;
        }
        else
        {
            v.bits = get_int(r);
            if (op != CST_CART_OP_LEAF || !leaves)
                v.f = (float)(int)v.bits;
        }
        if (op == CST_CART_OP_IS)
            op = type == CST_VAL_TYPE_STRING ? CST_CG_IS : CST_CG_IS_NUMBER;
        else if (op == CST_CART_OP_LESS)
            op = CST_CG_LESS;
        else if (op == CST_CART_OP_GREATER)
            op = CST_CG_GREATER;
        else if (op != CST_CART_OP_LEAF)
            r->failed = 1; /* no voice has the others */
        if (op != CST_CART_OP_LEAF && (no >= n || i+1 >= n))
            r->failed = 1;
        if (keep)
        {
            nodes[i].head = feat | ((unsigned int)op << 8) | ((unsigned int)no << 16);
            nodes[i].bits = v.bits;
        }
    }
    feats = get_count(r);
    for (i=0; i<feats; i++)
    {
        get_string(r,s,sizeof(s));
        if (i < 256)
            ids[i] = keep && !r->failed ? add_feat(r,s,of_frames) : 0;
    }
    if (!keep || r->failed)
        return NULL;
    for (i=0; i<n; i++)
    {
        if (((nodes[i].head >> 8) & 255) == CST_CG_LEAF)
            continue;
        if ((int)(nodes[i].head & 255) >= feats)
            r->failed = 1;
        else
            nodes[i].head = (nodes[i].head & ~255u) | ids[nodes[i].head & 255];
    }
    t = (loaded_tree *)take(&r->scratch,sizeof(loaded_tree));
    t->nodes = nodes;
    t->num_nodes = n;
    t->next = r->trees;
    r->trees = t;
    return nodes;
}

static const cst_cg_node **get_trees(reader *r, int leaves, int keep)
{
    const int n = get_count(r);
    const cst_cg_node **trees = keep ? TAKE(r->db,const cst_cg_node *,r->db->num_types) : NULL, *t;
    int i;

    if (n < r->db->num_types)
        r->failed = 1;
    for (i=0; i<n && !r->failed; i++)
    {
        t = get_tree(r,1,leaves,keep);
        if (keep && i < r->db->num_types)
            trees[i] = t;
    }
    return trees;
}

/* Where a number of a row is in a file */
static int channel(int i)
{
    return i < CST_CG_ROW_STR ? i+2 : i < CST_CG_ROW_VOICING ? 102 + (i-CST_CG_ROW_STR)*2 : 112;
}

static void get_rows(reader *r, cst_cg_model *m, int keep, int file_shape)
{
    const int rows = get_count(r), in_file = file_shape == CST_CG_SHAPE_TABLE ? 41 : CHANNELS;
    unsigned short in[CHANNELS], v;
    unsigned char *p = NULL, *block;
    int i, j;

    if (keep)
    {
        m->num_rows = rows;
        m->blocks = TAKE(r->db,const unsigned char *,rows/CST_CG_BLOCK+1);
    }
    for (i=0; i<rows && !r->failed; i++)
    {
        if (get_count(r) != in_file*2)
        {
            r->failed = 1;
            return;
        }
        if (!keep)
        {
            get(r,NULL,in_file*2);
            continue;
        }
        if (i % CST_CG_BLOCK == 0)
        {
            j = rows - i < CST_CG_BLOCK ? rows - i : CST_CG_BLOCK;
            block = TAKE(r->db,unsigned char,j*r->db->row_bytes);
            m->blocks[i/CST_CG_BLOCK] = p = block;
        }
        get(r,in,in_file*2);
        for (j=0; j<(file_shape == CST_CG_SHAPE_TABLE ? 41 : CST_CG_ROW); j++)
        {
            v = in[file_shape == CST_CG_SHAPE_TABLE ? j : channel(j)];
            if (r->swap)
                v = SWAPSHORT(v);
            if (r->db->shape == CST_CG_SHAPE_8)
                p[j] = v >> 8;
            else
                ((unsigned short *)(void *)p)[j] = v;
        }
        p += r->db->row_bytes;
    }
}

static void get_floats(reader *r, float *to, int n)
{
    int i, have = get_count(r)/sizeof(float);

    for (i=0; i<n; i++)
        to[i] = i < have ? get_float(r) : 0.0f;
    if (have > n)
        get(r,NULL,(long)(have-n)*sizeof(float));
}

static int limit(int have, int wanted) { return wanted > 0 && wanted < have ? wanted : have; }

static int compare_strings(const void *a, const void *b)
{
    return strcmp(*(const char * const *)a,*(const char * const *)b);
}

/* The strings are looked up by their text, so they get sorted */
static void sort_strings(reader *r)
{
    const char **sorted = TAKE(r->db,const char *,r->num_strings+1);
    int *moved = (int *)take(&r->scratch,sizeof(int)*(r->num_strings+1));
    loaded_tree *t;
    int i, j;

    memcpy(sorted,r->strings,sizeof(char *)*r->num_strings);
    qsort(sorted,r->num_strings,sizeof(char *),compare_strings);
    for (i=0; i<r->num_strings; i++)
        for (j=0; j<r->num_strings; j++)
            if (sorted[i] == r->strings[j])
                moved[j] = i;
    for (t=r->trees; t; t=t->next)
        for (i=0; i<t->num_nodes; i++)
            if (((t->nodes[i].head >> 8) & 255) == CST_CG_IS)
                t->nodes[i].bits = moved[t->nodes[i].bits];
    r->db->strings = sorted;
    r->db->num_strings = r->num_strings;
}

static void get_voice(reader *r, int models, int eight_bits)
{
    cst_cg_db *db = r->db;
    char name[64], value[200], (*stat_names)[16];
    int i, j, k, n, m, num_f0 = 1, num_param = 1, num_dur = 1, file_shape = CST_CG_SHAPE_16, same;
    float *mean, *stddev, *stats;
    int *num_rows;
    cst_cg_phone *phones;
    const float **table;

    db->language = "eng";
    db->copyright = "";
    while (!r->failed)
    {
        get_string(r,name,sizeof(name));
        if (cst_streq(name,"end_of_features"))
        {
            get_string(r,value,sizeof(value));
            break;
        }
        if (cst_streq(name,"copyright"))
        {
            db->copyright = get_new_string(r);
            continue;
        }
        get_string(r,value,sizeof(value));
        if (cst_streq(name,"language"))
            db->language = take_string(db,value);
        else if (cst_streq(name,"num_f0_models"))
            num_f0 = atoi(value);
        else if (cst_streq(name,"num_param_models"))
            num_param = atoi(value);
        else if (cst_streq(name,"num_dur_models"))
            num_dur = atoi(value);
        else if (cst_streq(name,"model_shape"))
            file_shape = atoi(value);
    }
    if (r->failed || (file_shape != CST_CG_SHAPE_16 && file_shape != CST_CG_SHAPE_TABLE) ||
        num_f0 < 1 || num_param < 1 || num_dur < 1 || num_f0 > 64 || num_param > 64 || num_dur > 64)
    {
        r->failed = 1;
        return;
    }

    db->name = get_new_string(r);
    db->num_types = get_count(r);
    if (db->num_types < 1 || db->num_types > 4096)
    {
        r->failed = 1;
        return;
    }
    db->types = TAKE(db,const char *,db->num_types);
    for (i=0; i<db->num_types; i++)
        db->types[i] = get_new_string(r);
    get_int(r); /* the same number once more */
    db->sample_rate = get_int(r);
    db->f0_mean = get_float(r);
    db->f0_stddev = get_float(r);

    db->num_f0_models = limit(num_f0,models);
    db->num_param_models = limit(num_param,models);
    db->num_dur_models = limit(num_dur,models);
    db->f0_trees = TAKE(db,const cst_cg_node **,db->num_f0_models);
    db->param_trees = TAKE(db,const cst_cg_node **,db->num_param_models);
    db->dur_trees = TAKE(db,const cst_cg_node *,db->num_dur_models);
    db->models = TAKE(db,cst_cg_model,db->num_param_models);
    db->shape = file_shape == CST_CG_SHAPE_16 && eight_bits ? CST_CG_SHAPE_8 : file_shape;
    db->row_bytes = db->shape == CST_CG_SHAPE_8 ? CST_CG_ROW : (db->shape == CST_CG_SHAPE_16 ? CST_CG_ROW : 41)*2;

    for (i=0; i<num_f0 && !r->failed; i++)
        if (i < db->num_f0_models)
            db->f0_trees[i] = get_trees(r,0,1);
        else
            get_trees(r,0,0);
    for (i=0; i<num_param && !r->failed; i++)
        if (i < db->num_param_models)
            db->param_trees[i] = get_trees(r,1,1);
        else
            get_trees(r,1,0);

    if (get_int(r)) /* spamf0, another way to make a melody. No voice has it */
        r->failed = 1;

    num_rows = (int *)take(&r->scratch,sizeof(int)*num_param);
    for (i=0; i<num_param && !r->failed; i++)
    {
        if (get_int(r) != CHANNELS)
            r->failed = 1;
        num_rows[i] = get_int(r);
        get_rows(r,&db->models[i < db->num_param_models ? i : 0],i < db->num_param_models,file_shape);
    }
    /* In voices that were built before, they might have NULLs as the */
    /* the vectors rather than a real model */
    for (i=0; i<db->num_param_models; i++)
        if (db->models[i].num_rows == 0)
            break;
    db->num_param_models = i;
    if (i == 0)
        r->failed = 1;
    if (r->failed)
        return;

    {
        float min[CHANNELS], range[CHANNELS];
        get_floats(r,min,CHANNELS);
        get_floats(r,range,CHANNELS);
        for (i=0; i<CST_CG_ROW; i++)
        {
            db->min[i] = min[channel(i)];
            db->range[i] = range[channel(i)] / 65535.0f;
            if (db->shape == CST_CG_SHAPE_8)
            {   /* the middle of what became the same number */
                db->min[i] += 128*db->range[i];
                db->range[i] *= 256;
            }
        }
    }
    if (file_shape == CST_CG_SHAPE_TABLE)
        for (i=0; i<num_param && !r->failed; i++)
        {
            n = get_count(r);
            if (n > CHANNELS || n < 113)
                r->failed = 1;
            table = i < db->num_param_models ? TAKE(db,const float *,CHANNELS) : NULL;
            for (j=0; j<n && !r->failed; j++)
            {
                k = get_count(r);
                if (table && k)
                {
                    float *t = TAKE(db,float,256);
                    for (m=0; m<k/4; m++)
                    {
                        float x = get_float(r);
                        if (m < 256)
                            t[m] = x;
                    }
                    table[j] = t;
                }
                else
                    get(r,NULL,k);
            }
            if (table)
            {
                for (j=0; j<CHANNELS; j++)
                    if (table[j] == NULL)
                        table[j] = TAKE(db,float,256);
                db->models[i].table = table;
            }
        }

    db->frame_advance = get_float(r);

    mean = TAKE(db,float,db->num_types);
    stddev = TAKE(db,float,db->num_types);
    for (i=0; i<num_dur && !r->failed; i++)
    {
        n = get_count(r);
        if (n > 4096)
            r->failed = 1;
        if (r->failed)
            return;
        stats = (float *)take(&r->scratch,sizeof(float)*2*(n+1));
        stat_names = (char (*)[16])take(&r->scratch,16*(n+1));
        for (j=0; j<n; j++)
        {
            stats[j*2] = get_float(r);
            stats[j*2+1] = get_float(r);
            get_string(r,stat_names[j],16);
        }
        if (i == 0) /* only the first ones are used */
            for (k=0; k<db->num_types; k++)
            {
                for (j=0; j<n; j++)
                    if (cst_streq(stat_names[j],db->types[k]))
                        break;
                if (j == n)
                    j = 0;
                mean[k] = stats[j*2];
                stddev[k] = stats[j*2+1];
            }
        if (i < db->num_dur_models)
            db->dur_trees[i] = get_tree(r,0,0,1);
        else
            get_tree(r,0,0,0);
    }
    db->dur_mean = mean;
    db->dur_stddev = stddev;

    db->num_phones = get_count(r);
    if (db->num_phones < 1 || db->num_phones > 4096)
    {
        r->failed = 1;
        return;
    }
    phones = TAKE(db,cst_cg_phone,db->num_phones);
    for (i=0; i<db->num_phones && !r->failed; i++)
    {
        int *types;
        n = get_count(r) - 1;
        if (n < 1 || n > 64)
        {
            r->failed = 1;
            break;
        }
        phones[i].name = get_new_string(r);
        phones[i].num_states = n;
        phones[i].types = types = TAKE(db,int,n);
        for (j=0; j<n; j++)
        {
            get_string(r,value,sizeof(value));
            for (k=0; k<db->num_types; k++)
                if (cst_streq(value,db->types[k]))
                    types[j] = k; /* if there isn't one, use the first one */
        }
    }
    db->phones = phones;

    same = get_int(r); /* do_mlpg: smooth curves. All voices have it */
    get_floats(r,db->window,3);
    if (!same || get_int(r) != 3 || db->window[1] != 0.0f)
        r->failed = 1;
    db->mlsa_alpha = get_float(r);
    db->mlsa_beta = get_float(r);
    get_int(r); /* multimodel */
    if (!get_int(r)) /* mixed excitation. All voices have it */
        r->failed = 1;
    db->ME_num = get_int(r);
    db->ME_order = get_int(r);
    if (db->ME_num != CST_CG_STR || db->ME_order < 1 || db->ME_order > CST_CG_MAX_ME || get_count(r) != db->ME_num)
    {
        r->failed = 1;
        return;
    }
    for (i=0; i<db->ME_num; i++)
    {
        n = get_count(r)/sizeof(double);
        for (j=0; j<n; j++)
        {
            double d;
            get(r,&d,sizeof(d));
            if (r->swap)
                swapdouble(&d);
            if (j < db->ME_order)
                db->me_h[i][j] = (float)d;
        }
    }
    get_int(r); /* spamf0 again */
    db->gain = get_float(r);

    sort_strings(r);
    db->num_feats = r->num_feats;
    {
        cst_cg_feat *f = TAKE(db,cst_cg_feat,r->num_feats+1);
        memcpy(f,r->feats,sizeof(cst_cg_feat)*r->num_feats);
        db->feats = f;
    }
}

/* The voice around the numbers: its language and how it is spoken */
static cst_voice *make_voice(cst_cg_db *db, const cst_lang *lang_table)
{
    cst_voice *vox;
    cst_lexicon *lex = NULL;
    int i;

    for (i=0; lang_table[i].lang; i++)
        if (cst_streq(db->language,lang_table[i].lang))
            break;
    if (lang_table[i].lang == NULL)
    {   /* Language is not supported */
        cst_errmsg("Error load voice: lang/lex %s not supported in this binary\n",db->language);
        delete_cg_db(db);
        return NULL;
    }
    vox = new_voice();
    (lang_table[i].lang_init)(vox);
    lex = (lang_table[i].lex_init)();

    vox->name = db->name;
    flite_feat_set_string(vox->features,"name",db->name);
    flite_feat_set_string(vox->features,"language",db->language);
    flite_feat_set(vox->features,"lexicon",lexicon_val(lex));
    flite_feat_set(vox->features,"postlex_func",uttfunc_val(lex->postlex));

    /* No standard segment durations are needed as its done at the */
    /* HMM state level */
    flite_feat_set_string(vox->features,"no_segment_duration_model","1");
    flite_feat_set_string(vox->features,"no_f0_target_model","1");

    /* Waveform synthesis */
    flite_feat_set(vox->features,"wave_synth_func",uttfunc_val(&cg_synth));
    flite_feat_set(vox->features,"cg_db",cg_db_val(db));
    flite_feat_set_int(vox->features,"sample_rate",db->sample_rate);
    return vox;
}

cst_voice *cst_cg_read_voice(long (*read)(void *from, void *to, long bytes), void *from,
                             const cst_lang *lang_table, int models, int eight_bits)
{
    reader *r = cst_alloc(reader,1);
    cst_cg_db *db = cst_alloc(cst_cg_db,1);
    char header[32];
    int bytes = (int)strlen(flitevox_header)+1, order, failed;

    r->read = read;
    r->from = from;
    r->db = db;
    get(r,header,bytes);
    if (r->failed || memcmp(header,flitevox_header,bytes) != 0)
        r->failed = 1;
    else
    {
        get(r,&order,sizeof(int));
        r->swap = order != cst_endian_loc;
        get_voice(r,models,eight_bits);
    }
    failed = r->failed;
    free_memory(r->scratch);
    cst_free(r->strings);
    cst_free(r->feats);
    cst_free(r);
    if (failed)
    {
        cst_errmsg("cg voice: not a voice that can be read\n");
        delete_cg_db(db);
        return NULL;
    }
    return make_voice(db,lang_table);
}

static long read_file(void *from, void *to, long bytes)
{
    return (long)cst_fread((cst_file)from,to,1,bytes);
}

cst_voice *cst_cg_load_voice(const char *path, const cst_lang *lang_table)
{
    cst_file fd = cst_fopen(path,CST_OPEN_READ);
    cst_voice *vox;

    if (fd == NULL)
    {
        cst_errmsg("Error load voice: can't open file %s\n",path);
        return NULL;
    }
    vox = cst_cg_read_voice(read_file,fd,lang_table,0,0);
    cst_fclose(fd);
    return vox;
}

/* ------------------------------------------------------------------ */
/*    Compact voices                                                  */
/* ------------------------------------------------------------------ */

/* Everything but the rows is 32 bit words, little endian in a file. Texts are
   packed four letters to a word, the first in the lowest bits. The header: */
#define MAGIC_0 0x54494c46u  /* FLIT */
#define MAGIC_1 0x3856u      /* V8 */
#define COMPACT_VERSION 1
/* magic, magic, version, number of words, number of rows, bytes of a row */

typedef struct words_struct {
    unsigned int *w;
    int num, max;
} words;

static void put(words *o, unsigned int v)
{
    if (o->num == o->max)
    {
        o->max = o->max*2 + 1024;
        o->w = cst_realloc(o->w,unsigned int,o->max);
    }
    o->w[o->num++] = v;
}

static void put_float(words *o, float f)
{
    float_bits v;
    v.f = f;
    put(o,v.bits);
}

static void put_string(words *o, const char *s)
{
    int i, n = (int)strlen(s);
    unsigned int v = 0;

    put(o,n);
    for (i=0; i<n; i++)
    {
        v |= (unsigned int)(unsigned char)s[i] << (i%4*8);
        if (i%4 == 3 || i == n-1)
        {
            put(o,v);
            v = 0;
        }
    }
}

/* All nodes that can be reached lie together, so the last one tells the size */
static int tree_size(const cst_cg_node *t)
{
    int i, last = 0;

    for (i=0; i<=last; i++)
        if (((t[i].head >> 8) & 255) != CST_CG_LEAF)
        {
            if (i+1 > last)
                last = i+1;
            if ((int)(t[i].head >> 16) > last)
                last = t[i].head >> 16;
        }
    return last+1;
}

static void put_tree(words *o, const cst_cg_node *t)
{
    int i, n = tree_size(t);

    put(o,n);
    for (i=0; i<n; i++)
    {
        put(o,t[i].head);
        put(o,t[i].bits);
    }
}

int cst_cg_write_voice(const cst_voice *voice, int (*write)(void *to, const void *from, long bytes), void *to)
{
    cst_cg_db *db;
    words o;
    int i, j, k, ok, rows;
    float min[CST_CG_ROW], range[CST_CG_ROW], v[CST_CG_ROW], x;
    unsigned char *out, b[4];

    if (!feat_present(voice->features,"cg_db"))
        return 0;
    db = val_cg_db(feat_val(voice->features,"cg_db"));
    rows = db->models[0].num_rows;
    for (j=0; j<CST_CG_ROW; j++)
    {
        min[j] = db->min[j];
        range[j] = db->range[j];
        if (db->shape == CST_CG_SHAPE_16)
        {
            min[j] += 128*range[j];
            range[j] *= 256;
        }
    }
    if (db->shape == CST_CG_SHAPE_TABLE)
    {
        for (i=0; i<rows; i++)
        {
            cst_cg_row(db,0,i,v);
            for (j=0; j<CST_CG_ROW; j++)
            {
                if (i == 0 || v[j] < min[j])
                    min[j] = v[j];
                if (i == 0 || v[j] > range[j])
                    range[j] = v[j]; /* the highest, for now */
            }
        }
        for (j=0; j<CST_CG_ROW; j++)
            range[j] = (range[j] - min[j]) / 255;
    }

    memset(&o,0,sizeof(o));
    put(&o,MAGIC_0);
    put(&o,MAGIC_1);
    put(&o,COMPACT_VERSION);
    put(&o,0); /* number of words, below */
    put(&o,rows);
    put(&o,CST_CG_ROW);
    put_string(&o,db->name);
    put_string(&o,db->language);
    put_string(&o,db->copyright);
    put(&o,db->sample_rate);
    put_float(&o,db->f0_mean);
    put_float(&o,db->f0_stddev);
    put_float(&o,db->frame_advance);
    put_float(&o,db->gain);
    put_float(&o,db->mlsa_alpha);
    put_float(&o,db->mlsa_beta);
    for (i=0; i<3; i++)
        put_float(&o,db->window[i]);
    put(&o,db->ME_num);
    put(&o,db->ME_order);
    for (i=0; i<db->ME_num; i++)
        for (j=0; j<db->ME_order; j++)
            put_float(&o,db->me_h[i][j]);
    put(&o,db->num_types);
    for (i=0; i<db->num_types; i++)
    {
        put_string(&o,db->types[i]);
        put_float(&o,db->dur_mean[i]);
        put_float(&o,db->dur_stddev[i]);
    }
    put(&o,db->num_phones);
    for (i=0; i<db->num_phones; i++)
    {
        put_string(&o,db->phones[i].name);
        put(&o,db->phones[i].num_states);
        for (j=0; j<db->phones[i].num_states; j++)
            put(&o,db->phones[i].types[j]);
    }
    put(&o,db->num_feats);
    for (i=0; i<db->num_feats; i++)
    {
        put(&o,db->feats[i].kind);
        put(&o,db->feats[i].which);
        put_string(&o,db->feats[i].path);
    }
    put(&o,db->num_strings);
    for (i=0; i<db->num_strings; i++)
        put_string(&o,db->strings[i]);
    for (i=0; i<CST_CG_ROW; i++)
    {
        put_float(&o,min[i]);
        put_float(&o,range[i]);
    }
    put_tree(&o,db->dur_trees[0]);
    for (i=0; i<db->num_types; i++)
    {
        put_tree(&o,db->f0_trees[0][i]);
        put_tree(&o,db->param_trees[0][i]);
    }
    o.w[3] = o.num;

    for (i=0, ok=1; i<o.num && ok; i++)
    {
        for (k=0; k<4; k++)
            b[k] = (o.w[i] >> (k*8)) & 255;
        ok = write(to,b,4);
    }
    cst_free(o.w);
    out = cst_alloc(unsigned char,CST_CG_ROW);
    for (i=0; i<rows && ok; i++)
    {
        cst_cg_row(db,0,i,v);
        for (j=0; j<CST_CG_ROW; j++)
        {
            x = range[j] > 0 ? (v[j] - min[j]) / range[j] + 0.5f : 0.0f;
            out[j] = x < 0 ? 0 : x > 255 ? 255 : (unsigned char)x;
        }
        ok = write(to,out,CST_CG_ROW);
    }
    cst_free(out);
    return ok;
}

int cst_cg_voice_words(const unsigned int *w, int *row_bytes)
{
    if (w[0] != MAGIC_0 || w[1] != MAGIC_1 || w[2] != COMPACT_VERSION ||
        w[3] < CST_CG_HEADER_WORDS || w[3] > (1u<<24) || w[4] < 1 || w[4] > (1u<<20) || w[5] != CST_CG_ROW)
        return 0;
    if (row_bytes)
        *row_bytes = (int)(w[4]*w[5]);
    return (int)w[3];
}

typedef struct cursor_struct {
    const unsigned int *w, *end;
} cursor;

static unsigned int next(cursor *c)
{
    return c->w < c->end ? *c->w++ : 0;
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
    return n > (unsigned int)(c->end - c->w) ? 0 : (int)n;
}

static const char *next_string(cst_cg_db *db, cursor *c)
{
    unsigned int n = next(c), i, v = 0;
    char *s;

    if (n/4 > (unsigned int)(c->end - c->w))
        n = 0;
    s = TAKE(db,char,n+1);
    for (i=0; i<n; i++)
    {
        if (i%4 == 0)
            v = next(c);
        s[i] = (char)((v >> (i%4*8)) & 255);
    }
    return s;
}

static const cst_cg_node *next_tree(cursor *c)
{
    int n = next_count(c);
    const cst_cg_node *t = (const cst_cg_node *)(const void *)c->w;

    if (n == 0 || n > (c->end - c->w)/2)
        return NULL;
    c->w += n*2;
    return t;
}

cst_voice *cst_cg_use_voice(const unsigned int *w, const unsigned char *rows,
                            int (*fetch)(void *from, long at, void *to, long bytes),
                            void (*fetch_close)(void *from), void *fetch_from,
                            const cst_lang *lang_table)
{
    cst_cg_db *db;
    cst_cg_phone *phones;
    cst_cg_feat *feats;
    cst_cg_model *m;
    float *mean, *stddev;
    int *types, i, j, ok = 1;
    cursor c;

    db = cst_alloc(cst_cg_db,1);
    db->fetch = fetch;
    db->fetch_close = fetch_close;
    db->fetch_from = fetch_from;
    if (!cst_cg_voice_words(w,NULL))
    {
        delete_cg_db(db);
        return NULL;
    }
    c.w = w + CST_CG_HEADER_WORDS;
    c.end = w + w[3];

    db->name = next_string(db,&c);
    db->language = next_string(db,&c);
    db->copyright = next_string(db,&c);
    db->sample_rate = next(&c);
    db->f0_mean = next_float(&c);
    db->f0_stddev = next_float(&c);
    db->frame_advance = next_float(&c);
    db->gain = next_float(&c);
    db->mlsa_alpha = next_float(&c);
    db->mlsa_beta = next_float(&c);
    for (i=0; i<3; i++)
        db->window[i] = next_float(&c);
    db->ME_num = next(&c);
    db->ME_order = next(&c);
    if (db->ME_num != CST_CG_STR || db->ME_order < 1 || db->ME_order > CST_CG_MAX_ME)
    {
        delete_cg_db(db);
        return NULL;
    }
    for (i=0; i<db->ME_num; i++)
        for (j=0; j<db->ME_order; j++)
            db->me_h[i][j] = next_float(&c);

    db->num_types = next_count(&c);
    db->types = TAKE(db,const char *,db->num_types+1);
    mean = TAKE(db,float,db->num_types+1);
    stddev = TAKE(db,float,db->num_types+1);
    for (i=0; i<db->num_types; i++)
    {
        db->types[i] = next_string(db,&c);
        mean[i] = next_float(&c);
        stddev[i] = next_float(&c);
    }
    db->dur_mean = mean;
    db->dur_stddev = stddev;
    db->num_phones = next_count(&c);
    db->phones = phones = TAKE(db,cst_cg_phone,db->num_phones+1);
    for (i=0; i<db->num_phones; i++)
    {
        phones[i].name = next_string(db,&c);
        phones[i].num_states = next_count(&c);
        phones[i].types = types = TAKE(db,int,phones[i].num_states+1);
        for (j=0; j<phones[i].num_states; j++)
        {
            types[j] = next(&c);
            if (types[j] < 0 || types[j] >= db->num_types)
                ok = 0;
        }
    }
    db->num_feats = next_count(&c);
    db->feats = feats = TAKE(db,cst_cg_feat,db->num_feats+1);
    for (i=0; i<db->num_feats; i++)
    {
        feats[i].kind = next(&c);
        feats[i].which = next(&c);
        feats[i].path = next_string(db,&c);
    }
    db->num_strings = next_count(&c);
    db->strings = TAKE(db,const char *,db->num_strings+1);
    for (i=0; i<db->num_strings; i++)
        db->strings[i] = next_string(db,&c);
    for (i=0; i<CST_CG_ROW; i++)
    {
        db->min[i] = next_float(&c);
        db->range[i] = next_float(&c);
    }

    db->num_f0_models = db->num_param_models = db->num_dur_models = 1;
    db->dur_trees = TAKE(db,const cst_cg_node *,1);
    db->f0_trees = TAKE(db,const cst_cg_node **,1);
    db->param_trees = TAKE(db,const cst_cg_node **,1);
    db->f0_trees[0] = TAKE(db,const cst_cg_node *,db->num_types+1);
    db->param_trees[0] = TAKE(db,const cst_cg_node *,db->num_types+1);
    db->dur_trees[0] = next_tree(&c);
    ok = ok && db->num_types && db->num_phones && db->dur_trees[0];
    for (i=0; i<db->num_types && ok; i++)
    {
        db->f0_trees[0][i] = next_tree(&c);
        db->param_trees[0][i] = next_tree(&c);
        ok = db->f0_trees[0][i] && db->param_trees[0][i];
    }

    db->shape = CST_CG_SHAPE_8;
    db->row_bytes = CST_CG_ROW;
    db->models = m = TAKE(db,cst_cg_model,1);
    m->num_rows = w[4];
    if (rows)
    {
        m->blocks = TAKE(db,const unsigned char *,m->num_rows/CST_CG_BLOCK+1);
        for (i=0; i<m->num_rows; i+=CST_CG_BLOCK)
            m->blocks[i/CST_CG_BLOCK] = rows + (long)i*CST_CG_ROW;
    }
    else
        db->slots = TAKE(db,unsigned char,CST_CG_FETCH_SLOTS*CST_CG_BLOCK*CST_CG_ROW);
    if (!ok)
    {
        cst_errmsg("cg voice: this compact voice is broken\n");
        delete_cg_db(db);
        return NULL;
    }
    return make_voice(db,lang_table);
}
