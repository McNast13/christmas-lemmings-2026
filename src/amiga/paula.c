/* Paula audio: 4 DMA channels, mixed to 48 kHz stereo (channels 0+3 left, 1+2 right). */
#include "amiga.h"
#include <string.h>

#define OUT_RATE   48000
#define CCK_RATE   3546895.0
#define RING       (OUT_RATE)          /* one second of stereo frames */

typedef struct {
    bool on;
    uint32_t pt;
    uint32_t left;        /* words left in this block */
    uint16_t word;
    int byte;             /* 0 = high byte next, 1 = low byte next, 2 = need word */
    int8_t sample;
    int per_count;
} Chan;

static Chan ch[4];
static int16_t ring[RING * 2];
static int ring_w, ring_r;
static double out_frac;

void paula_reset(void)
{
    memset(ch, 0, sizeof ch);
    ring_w = ring_r = 0;
    out_frac = 0;
}

static void chan_start(int i)
{
    Chan *c = &ch[i];
    c->on = true;
    c->pt = cu.aud[i].lc;
    c->left = cu.aud[i].len ? cu.aud[i].len : 0x10000;
    c->byte = 2;
    c->per_count = 0;
    custom_raise((uint16_t)(0x0080 << i));
}

void paula_dma_changed(uint16_t old, uint16_t now)
{
    for (int i = 0; i < 4; i++) {
        bool was = (old & 0x0200) && (old & (1 << i));
        bool is = (now & 0x0200) && (now & (1 << i));
        if (is && !was) {
            chan_start(i);
            if (amiga_verbose) amiga_log("aud%d start lc %06x len %u per %u vol %u", i, cu.aud[i].lc, cu.aud[i].len, cu.aud[i].per, cu.aud[i].vol);
        }
        if (!is && was) { ch[i].on = false; ch[i].sample = 0; }
    }
}

static void chan_next_sample(int i)
{
    Chan *c = &ch[i];
    if (c->byte == 2) {
        c->word = chip_r16(c->pt);
        c->pt += 2;
        if (--c->left == 0) {
            c->pt = cu.aud[i].lc;
            c->left = cu.aud[i].len ? cu.aud[i].len : 0x10000;
            custom_raise((uint16_t)(0x0080 << i));
        }
        c->byte = 0;
    }
    if (c->byte == 0) { c->sample = (int8_t)(c->word >> 8); c->byte = 1; }
    else { c->sample = (int8_t)(c->word & 0xFF); c->byte = 2; }
}

void paula_run(int cck)
{
    for (int i = 0; i < 4; i++) {
        Chan *c = &ch[i];
        if (!c->on) continue;
        int per = cu.aud[i].per < 124 ? 124 : cu.aud[i].per;
        c->per_count -= cck;
        while (c->per_count <= 0) {
            chan_next_sample(i);
            c->per_count += per;
        }
    }
    out_frac += cck;
    const double step = CCK_RATE / OUT_RATE;
    while (out_frac >= step) {
        out_frac -= step;
        int v[4];
        for (int i = 0; i < 4; i++) {
            int vol = cu.aud[i].vol > 64 ? 64 : cu.aud[i].vol;
            v[i] = ch[i].on ? ch[i].sample * vol : 0;
        }
        int l = (v[0] + v[3]) * 2, r = (v[1] + v[2]) * 2;   /* 2 x 128 x 64 x 2 = 32768: no clipping */
        int next = (ring_w + 1) % RING;
        if (next == ring_r) break;                        /* host not draining: drop */
        ring[ring_w * 2] = (int16_t)l;
        ring[ring_w * 2 + 1] = (int16_t)r;
        ring_w = next;
    }
}

int paula_fetch(int16_t *out, int frames)
{
    int n = 0;
    while (n < frames && ring_r != ring_w) {
        out[n * 2] = ring[ring_r * 2];
        out[n * 2 + 1] = ring[ring_r * 2 + 1];
        ring_r = (ring_r + 1) % RING;
        n++;
    }
    return n;
}
