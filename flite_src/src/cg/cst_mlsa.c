/*  ---------------------------------------------------------------  */
/*      The HMM-Based Speech Synthesis System (HTS): version 1.1b    */
/*                        HTS Working Group                          */
/*                                                                   */
/*                   Department of Computer Science                  */
/*                   Nagoya Institute of Technology                  */
/*                                and                                */
/*    Interdisciplinary Graduate School of Science and Engineering   */
/*                   Tokyo Institute of Technology                   */
/*                      Copyright (c) 2001-2003                      */
/*                        All Rights Reserved.                       */
/*                                                                   */
/*  Permission is hereby granted, free of charge, to use and         */
/*  distribute this software and its documentation without           */
/*  restriction, including without limitation the rights to use,     */
/*  copy, modify, merge, publish, distribute, sublicense, and/or     */
/*  sell copies of this work, and to permit persons to whom this     */
/*  work is furnished to do so, subject to the following conditions: */
/*                                                                   */
/*    1. The code must retain the above copyright notice, this list  */
/*       of conditions and the following disclaimer.                 */
/*                                                                   */
/*    2. Any modifications must be clearly marked as such.           */
/*                                                                   */    
/*  NAGOYA INSTITUTE OF TECHNOLOGY, TOKYO INSITITUTE OF TECHNOLOGY,  */
/*  HTS WORKING GROUP, AND THE CONTRIBUTORS TO THIS WORK DISCLAIM    */
/*  ALL WARRANTIES WITH REGARD TO THIS SOFTWARE, INCLUDING ALL       */
/*  IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS, IN NO EVENT   */
/*  SHALL NAGOYA INSTITUTE OF TECHNOLOGY, TOKYO INSITITUTE OF        */
/*  TECHNOLOGY, HTS WORKING GROUP, NOR THE CONTRIBUTORS BE LIABLE    */
/*  FOR ANY SPECIAL, INDIRECT OR CONSEQUENTIAL DAMAGES OR ANY        */
/*  DAMAGES WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS,  */
/*  WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTUOUS   */
/*  ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR          */
/*  PERFORMANCE OF THIS SOFTWARE.                                    */
/*                                                                   */
/*  ---------------------------------------------------------------  */
/*   This is Zen's MLSA filter as ported by Toda to festvox vc       */
/*   and back ported into hts/festival so we can do MLSA filtering   */
/*   If I took more time I could probably make this use the same as  */
/*   as the other code in this directory -- awb@cs.cmu.edu 03JAN06   */
/*  ---------------------------------------------------------------  */
/*   and then ported into Flite (November 2007 awb@cs.cmu.edu)       */
/*     with some speed uptimizations                                 */

/*********************************************************************/
/*                                                                   */
/*  Mel-cepstral vocoder (pulse/noise excitation & MLSA filter)      */
/*                                    2003/12/26 by Heiga Zen        */
/*                                                                   */
/*  Extracted from HTS and slightly modified                         */
/*   by Tomoki Toda (tomoki@ics.nitech.ac.jp)                        */
/*  June 2004                                                        */
/*  Integrate as a Voice Conversion module                           */
/*                                                                   */
/*-------------------------------------------------------------------*/

/*  Modified for Godot (2026): rewritten in float around the same method.   */
/*  - the filter's four stages are independent of each other within a sample, */
/*    so they run side by side, and the delay lines don't move               */
/*  - loudness correction with a table instead of transforming every time     */
/*  - noise and pulses are filtered a frame at a time                        */
/*  - its own random numbers, so it is the same on every run and thread      */
/*-------------------------------------------------------------------*/

#include "cst_alloc.h"
#include "cst_math.h"
#include "cst_string.h"
#include "cst_vocoder.h"

#define STAGES 4 /* order of the Pade approximation */
#define IR 64    /* samples of the impulse response that loudness is measured with */
/* The original looked at its delays before it moved them, so all of these filters
   but their first number work a sample later than they are written. It is how the
   voices sound, so they are stored with a 0 after the first number. */
#define MAX_ME (CST_CG_MAX_ME + 4)
#define MAX_PULSES 16

/* Four floats side by side, where the processor can. */
#if defined(__GNUC__) && (defined(__SSE__) || defined(__ARM_NEON) || defined(__ARM_NEON__))
#define SIDE_BY_SIDE
typedef float v4 __attribute__((vector_size(16)));
#endif

static const float pade[STAGES + 1] = { 1.0f, 0.4999273f, 0.1067005f, 0.01170221f, 0.0005656279f };

struct cst_vocoder_struct {
    /* the delays of the filter: [coefficient][stage]. First, as it has to be aligned */
    float d[CST_CG_MCEP + 1][STAGES];
    float d1[STAGES + 1], pt1[STAGES + 1], pt2[STAGES + 1];

    int framel;
    float rate, alpha, beta, gain;
    unsigned int seed;
    int started;
    float period, count;
    float c[CST_CG_MCEP];

    float to_cep[CST_CG_MCEP][IR];
    float inverse[IR];

    int me_num, me_order;
    float h[CST_CG_STR][MAX_ME];
    float noise[MAX_ME + CST_VOCODER_MAX_FRAME];
    int num_pulses;
    int pulse_at[MAX_PULSES];
    float pulse[MAX_PULSES];

    void *memory;
};

/* The table for energy(): what each mel-cepstral coefficient adds to the plain cepstrum */
static void make_table(cst_vocoder *v)
{
    float g[IR], d[IR];
    const float a = -v->alpha, b = 1 - a * a;
    int i, j, k;

    for (k = 0; k < CST_CG_MCEP; k++)
    {
        memset(g, 0, sizeof(g));
        memset(d, 0, sizeof(d));
        for (i = k; i >= 0; i--)
        {
            d[0] = g[0];
            g[0] = (i == k ? 1.0f : 0.0f) + a * d[0];
            d[1] = g[1];
            g[1] = b * d[0] + a * d[1];
            for (j = 2; j < IR; j++)
            {
                d[j] = g[j];
                g[j] = d[j - 1] + a * (d[j] - g[j - 1]);
            }
        }
        for (j = 0; j < IR; j++)
            v->to_cep[k][j] = j ? j * g[j] : g[j];
    }
    for (j = 1; j < IR; j++)
        v->inverse[j] = 1.0f / j;
}

/* Logarithm of the energy of the impulse response that belongs to a mel-cepstrum */
static float energy(const cst_vocoder *v, const float *mc)
{
    float c[IR], h[IR], sum = 1.0f, x;
    int i, j, k, n;

    for (j = 0; j < IR; j++)
        c[j] = 0.0f;
    for (k = 0; k + 5 <= CST_CG_MCEP; k += 5)
    {
        const float *t0 = v->to_cep[k], *t1 = v->to_cep[k + 1], *t2 = v->to_cep[k + 2];
        const float *t3 = v->to_cep[k + 3], *t4 = v->to_cep[k + 4];
        const float m0 = mc[k], m1 = mc[k + 1], m2 = mc[k + 2], m3 = mc[k + 3], m4 = mc[k + 4];
        for (j = 0; j < IR; j++)
            c[j] += m0 * t0[j] + m1 * t1[j] + m2 * t2[j] + m3 * t3[j] + m4 * t4[j];
    }

    /* c[k] has k in it already */
    h[0] = 1.0f;
    for (n = 1; n < IR; n++)
    {
        float s0 = 0, s1 = 0, s2 = 0, s3 = 0;
        for (i = 1; i + 4 <= n + 1; i += 4)
        {
            s0 += c[i] * h[n - i];
            s1 += c[i + 1] * h[n - i - 1];
            s2 += c[i + 2] * h[n - i - 2];
            s3 += c[i + 3] * h[n - i - 3];
        }
        for (; i <= n; i++)
            s0 += c[i] * h[n - i];
        x = (s0 + s1 + s2 + s3) * v->inverse[n];
        h[n] = x;
        sum += x * x;
    }
    return 2 * c[0] + logf(sum);
}

/* Mel-cepstrum -> coefficients of the filter, with the postfilter that makes the voice clearer */
static void coefficients(const cst_vocoder *v, const float *mc, float *b)
{
    float mc2[CST_CG_MCEP], e;
    int k;

    b[CST_CG_MCEP - 1] = mc[CST_CG_MCEP - 1];
    for (k = CST_CG_MCEP - 2; k >= 0; k--)
        b[k] = mc[k] - v->alpha * b[k + 1];

    if (v->beta > 0)
    {
        e = energy(v, mc);
        b[1] -= v->beta * v->alpha * mc[2];
        for (k = 2; k < CST_CG_MCEP; k++)
            b[k] *= 1 + v->beta;
        for (k = 0; k < CST_CG_MCEP - 1; k++)
            mc2[k] = b[k] + v->alpha * b[k + 1];
        mc2[k] = b[k];
        b[0] += 0.5f * (e - energy(v, mc2));
    }
}

cst_vocoder *new_vocoder(const cst_cg_db *db, float alpha, unsigned int seed)
{
    void *memory = cst_alloc(char, sizeof(cst_vocoder) + 15);
    cst_vocoder *v = (cst_vocoder *)(((size_t)memory + 15) & ~(size_t)15);
    int i, j;

    v->memory = memory;
    v->rate = db->sample_rate;
    v->framel = (int)(0.5f + db->frame_advance * db->sample_rate);
    if (v->framel > CST_VOCODER_MAX_FRAME)
        v->framel = CST_VOCODER_MAX_FRAME;
    v->alpha = alpha;
    v->beta = db->mlsa_beta;
    v->gain = db->gain != 0.0f ? db->gain : 1.0f;
    if (db->sample_rate == 8000)
        v->gain = 2.0f; /* 8KHz voices are too quiet: this is probably not general */
    v->seed = seed;
    v->me_num = db->ME_num < CST_CG_STR ? db->ME_num : CST_CG_STR;
    v->me_order = db->ME_order + 1;
    for (i = 0; i < v->me_num; i++)
        for (j = 0; j < db->ME_order; j++)
            v->h[i][j ? j + 1 : 0] = db->me_h[i][j];
    make_table(v);
    return v;
}

void delete_vocoder(cst_vocoder *v)
{
    if (v)
        cst_free(v->memory);
}

/* The excitation of one frame: shaped pulses plus shaped noise */
static void excite(cst_vocoder *v, float inc, const float *str, float *x)
{
    float hp[MAX_ME], hn[MAX_ME], s;
    const int order = v->me_order, n = v->framel;
    float *noise = v->noise + order - 1;
    unsigned int seed = v->seed;
    int i, j, k, first, last;

    for (i = 0; i < order; i++)
    {
        float p = 0, q = 0;
        for (j = 0; j < v->me_num; j++)
        {
            p += str[j] * v->h[j][i];
            q += v->h[j][i];
        }
        hp[i] = p;
        hn[i] = q - p;
    }

    for (i = 0; i < n; i++)
    {
        seed = seed * 1103515245u + 12345u;
        noise[i] = (seed & 0x40000000u) ? 1.0f : -1.0f;
        x[i] = 0;
        if (v->period != 0.0f)
        {
            v->count += 1.0f;
            if (v->count >= v->period)
            {
                if (v->num_pulses < MAX_PULSES)
                {
                    v->pulse_at[v->num_pulses] = i;
                    v->pulse[v->num_pulses++] = sqrtf(v->period);
                }
                v->count -= v->period;
            }
            v->period += inc;
        }
    }
    v->seed = seed;

    for (k = 0; k + 4 <= order; k += 4)
    {
        const float h0 = hn[k], h1 = hn[k + 1], h2 = hn[k + 2], h3 = hn[k + 3];
        const float *q = noise - k;
        for (i = 0; i < n; i++)
            x[i] += h0 * q[i] + h1 * q[i - 1] + h2 * q[i - 2] + h3 * q[i - 3];
    }
    for (; k < order; k++)
        for (i = 0; i < n; i++)
            x[i] += hn[k] * noise[i - k];
    memmove(v->noise, v->noise + n, sizeof(float) * (order - 1));

    for (j = k = 0; j < v->num_pulses; j++)
    {
        first = v->pulse_at[j] < 0 ? 0 : v->pulse_at[j];
        last = v->pulse_at[j] + order < n ? v->pulse_at[j] + order : n;
        s = v->pulse[j];
        for (i = first; i < last; i++)
            x[i] += s * hp[i - v->pulse_at[j]];
        if (v->pulse_at[j] + order > n) /* goes on in the next frame */
        {
            v->pulse_at[k] = v->pulse_at[j] - n;
            v->pulse[k++] = s;
        }
    }
    v->num_pulses = k;
}

int vocoder_frame(cst_vocoder *v, float f0, const float *mcep, const float *str, float *out)
{
    float target[CST_CG_MCEP], c[CST_CG_MCEP], step[CST_CG_MCEP];
    float d1[STAGES + 1], pt1[STAGES + 1], pt2[STAGES + 1];
    float p = f0 != 0.0f ? v->rate / f0 : 0.0f, inc = 0.0f, gain, gain_step, x, sum;
    const float a = v->alpha, aa = 1 - a * a, per = 1.0f / v->framel;
    int i, j, k;

    if (!v->started)
    {
        v->started = 1;
        v->period = v->count = p;
        coefficients(v, mcep, v->c);
        return 0;
    }

    coefficients(v, mcep, target);
    for (k = 0; k < CST_CG_MCEP; k++)
    {
        c[k] = v->c[k];
        step[k] = (target[k] - c[k]) * per;
    }
    if (v->period != 0.0f && p != 0.0f)
        inc = (p - v->period) * per;
    else
    {
        v->count = p;
        v->period = 0.0f;
    }

    excite(v, inc, str, out);

    memcpy(d1, v->d1, sizeof(d1));
    memcpy(pt1, v->pt1, sizeof(pt1));
    memcpy(pt2, v->pt2, sizeof(pt2));
    gain = expf(c[0]) * v->gain;
    gain_step = expf(step[0]);

    for (i = 0; i < v->framel; i++)
    {
        x = out[i] * gain;
        gain *= gain_step;

        /* first coefficient */
        sum = 0;
        for (j = STAGES; j >= 1; j--)
        {
            float t;
            d1[j] = aa * pt1[j - 1] + a * d1[j];
            pt1[j] = d1[j] * c[1];
            t = pt1[j] * pade[j];
            x += (j & 1) ? t : -t;
            sum += t;
        }
        pt1[0] = x;
        x += sum;

        /* all others. Row k is the delay of coefficient k + 1 */
        {
#ifdef SIDE_BY_SIDE
            v4 *d = (v4 *)v->d;
            const v4 va = { a, a, a, a }, in = { pt2[0], pt2[1], pt2[2], pt2[3] };
            v4 prev = aa * in + va * d[0], y = { 0, 0, 0, 0 }, t;
            d[0] = prev;
            for (k = 2; k < CST_CG_MCEP; k++)
            {
                t = d[k - 1] + va * (d[k] - prev);
                y += t * c[k];
                d[k - 1] = prev;
                prev = t;
                c[k] += step[k];
            }
            d[CST_CG_MCEP - 1] = prev;
            pt2[1] = y[0]; pt2[2] = y[1]; pt2[3] = y[2]; pt2[4] = y[3];
#else
            float *d = v->d[0];
            float p0 = aa * pt2[0] + a * d[0], p1 = aa * pt2[1] + a * d[1];
            float p2 = aa * pt2[2] + a * d[2], p3 = aa * pt2[3] + a * d[3];
            float y0 = 0, y1 = 0, y2 = 0, y3 = 0, t0, t1, t2, t3, ck;
            d[0] = p0; d[1] = p1; d[2] = p2; d[3] = p3;
            for (d += STAGES, k = 2; k < CST_CG_MCEP; k++, d += STAGES)
            {
                ck = c[k];
                t0 = d[0] + a * (d[4] - p0);
                t1 = d[1] + a * (d[5] - p1);
                t2 = d[2] + a * (d[6] - p2);
                t3 = d[3] + a * (d[7] - p3);
                d[0] = p0; d[1] = p1; d[2] = p2; d[3] = p3;
                y0 += t0 * ck; y1 += t1 * ck; y2 += t2 * ck; y3 += t3 * ck;
                p0 = t0; p1 = t1; p2 = t2; p3 = t3;
                c[k] = ck + step[k];
            }
            d[0] = p0; d[1] = p1; d[2] = p2; d[3] = p3;
            pt2[1] = y0; pt2[2] = y1; pt2[3] = y2; pt2[4] = y3;
#endif
        }
        sum = pt2[1] * pade[1] + pt2[2] * pade[2] + pt2[3] * pade[3] + pt2[4] * pade[4];
        x += pt2[1] * pade[1] - pt2[2] * pade[2] + pt2[3] * pade[3] - pt2[4] * pade[4];
        pt2[0] = x;
        out[i] = x + sum;
        c[1] += step[1];
    }

    memcpy(v->d1, d1, sizeof(d1));
    memcpy(v->pt1, pt1, sizeof(pt1));
    memcpy(v->pt2, pt2, sizeof(pt2));
    memcpy(v->c, target, sizeof(target));
    v->period = p;
    return v->framel;
}
