/* 8520 CIA-A / CIA-B: timers, TOD, ICR, keyboard serial, ports. */
#include "amiga.h"
#include <string.h>

CIA cia_a, cia_b;

static uint8_t mouse_left_down, mouse_right_down;

/* keyboard queue */
static uint8_t keyq[32];
static int keyq_head, keyq_tail;
static int key_holdoff;          /* lines until the next key may be sent */

void cia_reset(void)
{
    memset(&cia_a, 0, sizeof cia_a);
    memset(&cia_b, 0, sizeof cia_b);
    cia_a.ta = cia_a.tb = cia_b.ta = cia_b.tb = 0xFFFF;
    cia_a.ta_latch = cia_a.tb_latch = cia_b.ta_latch = cia_b.tb_latch = 0xFFFF;
    cia_b.prb = 0xFF;
    cia_b.ddrb = 0xFF;
    cia_a.pra = 0x03;
    cia_a.ddra = 0x03;
    keyq_head = keyq_tail = 0;
}

static void cia_irq(CIA *c, uint8_t bit)
{
    c->icr_data |= bit;
    if (c->icr_mask & bit) custom_raise(c == &cia_a ? 0x0008 : 0x2000);
}

uint8_t cia_a_pra_inputs(void)
{
    uint8_t v = 0xFF;
    if (mouse_left_down) v &= ~0x40;
    v = (v & ~0x3C) | (floppy_pra_bits() & 0x3C);
    return v;
}

void input_mouse_buttons(bool left, bool right)
{
    mouse_left_down = left;
    mouse_right_down = right;
    /* right button is read through POTGOR bit 10 (DATLY) */
    extern bool potgo_right_down;
    potgo_right_down = right;
}

uint8_t cia_read(CIA *c, int reg)
{
    switch (reg) {
    case 0x0:
        if (c == &cia_a) return (c->pra & c->ddra) | (cia_a_pra_inputs() & ~c->ddra);
        return (c->pra & c->ddra) | (0xFF & ~c->ddra);
    case 0x1:
        return (c->prb & c->ddrb) | (0xFF & ~c->ddrb);
    case 0x2: return c->ddra;
    case 0x3: return c->ddrb;
    case 0x4: return c->ta & 0xFF;
    case 0x5: return c->ta >> 8;
    case 0x6: return c->tb & 0xFF;
    case 0x7: return c->tb >> 8;
    case 0x8: {
        uint32_t t = c->tod_latched ? c->tod_latch : c->tod;
        c->tod_latched = false;
        return t & 0xFF;
    }
    case 0x9: return ((c->tod_latched ? c->tod_latch : c->tod) >> 8) & 0xFF;
    case 0xA:
        c->tod_latch = c->tod;
        c->tod_latched = true;
        return (c->tod >> 16) & 0xFF;
    case 0xC: return c->sdr;
    case 0xD: {
        uint8_t v = c->icr_data;
        if (v & c->icr_mask) v |= 0x80;
        c->icr_data = 0;
        return v;
    }
    case 0xE: return c->cra & ~0x10;
    case 0xF: return c->crb & ~0x10;
    }
    return 0xFF;
}

void cia_write(CIA *c, int reg, uint8_t v)
{
    switch (reg) {
    case 0x0: c->pra = v; break;
    case 0x1: {
        uint8_t old = (c->prb & c->ddrb) | (0xFF & ~c->ddrb);
        c->prb = v;
        if (c == &cia_b) floppy_prb_write(old, (c->prb & c->ddrb) | (0xFF & ~c->ddrb));
        break;
    }
    case 0x2: c->ddra = v; break;
    case 0x3:
        c->ddrb = v;
        break;
    case 0x4: c->ta_latch = (c->ta_latch & 0xFF00) | v; break;
    case 0x5:
        c->ta_latch = (uint16_t)((c->ta_latch & 0x00FF) | (v << 8));
        if (!(c->cra & 1)) c->ta = c->ta_latch;
        if (c->cra & 0x08) { c->ta = c->ta_latch; c->cra |= 1; }
        break;
    case 0x6: c->tb_latch = (c->tb_latch & 0xFF00) | v; break;
    case 0x7:
        c->tb_latch = (uint16_t)((c->tb_latch & 0x00FF) | (v << 8));
        if (!(c->crb & 1)) c->tb = c->tb_latch;
        if (c->crb & 0x08) { c->tb = c->tb_latch; c->crb |= 1; }
        break;
    case 0x8:
        if (c->crb & 0x80) c->tod_alarm = (c->tod_alarm & 0xFFFF00) | v;
        else { c->tod = (c->tod & 0xFFFF00) | v; c->tod_stopped = false; }
        break;
    case 0x9:
        if (c->crb & 0x80) c->tod_alarm = (c->tod_alarm & 0xFF00FF) | (v << 8);
        else c->tod = (c->tod & 0xFF00FF) | (v << 8);
        break;
    case 0xA:
        if (c->crb & 0x80) c->tod_alarm = (c->tod_alarm & 0x00FFFF) | ((uint32_t)v << 16);
        else { c->tod = (c->tod & 0x00FFFF) | ((uint32_t)v << 16); c->tod_stopped = true; }
        break;
    case 0xC: c->sdr = v; break;
    case 0xD:
        if (v & 0x80) c->icr_mask |= v & 0x1F;
        else c->icr_mask &= ~(v & 0x1F);
        if (c->icr_data & c->icr_mask) custom_raise(c == &cia_a ? 0x0008 : 0x2000);
        break;
    case 0xE:
        if (v & 0x10) c->ta = c->ta_latch;
        if (c == &cia_a && (c->cra & 0x40) && !(v & 0x40)) {
            /* serial port back to input: keyboard handshake finished */
            if (key_holdoff > 2) key_holdoff = 2;
        }
        c->cra = v & ~0x10;
        break;
    case 0xF:
        if (v & 0x10) c->tb = c->tb_latch;
        c->crb = v & ~0x10;
        break;
    }
}

static void timer_tick(CIA *c, int n)
{
    int a_underflows = 0;
    if ((c->cra & 0x21) == 0x01) {
        int t = c->ta - n;
        while (t < 0) {
            a_underflows++;
            cia_irq(c, 0x01);
            if (c->cra & 0x08) { c->cra &= ~1; t = c->ta_latch; break; }
            t += c->ta_latch + 1;
        }
        c->ta = (uint16_t)t;
    }
    if (c->crb & 1) {
        int mode = (c->crb >> 5) & 3;
        int dec = (mode == 0) ? n : (mode == 2 ? a_underflows : 0);
        if (dec) {
            int t = c->tb - dec;
            while (t < 0) {
                cia_irq(c, 0x02);
                if (c->crb & 0x08) { c->crb &= ~1; t = c->tb_latch; break; }
                t += c->tb_latch + 1;
            }
            c->tb = (uint16_t)t;
        }
    }
}

void cia_tick(int eclocks)
{
    timer_tick(&cia_a, eclocks);
    timer_tick(&cia_b, eclocks);
}

static void tod_step(CIA *c)
{
    if (c->tod_stopped) return;
    c->tod = (c->tod + 1) & 0xFFFFFF;
    if (c->tod == c->tod_alarm) cia_irq(c, 0x04);
}

void cia_tod_vsync(void) { tod_step(&cia_a); }

void cia_tod_hsync(void)
{
    tod_step(&cia_b);
    /* keyboard delivery */
    if (key_holdoff > 0) { key_holdoff--; return; }
    if (keyq_head != keyq_tail && !(cia_a.cra & 0x40)) {
        uint8_t code = keyq[keyq_tail];
        keyq_tail = (keyq_tail + 1) & 31;
        cia_a.sdr = (uint8_t)~((code << 1) | (code >> 7));
        cia_irq(&cia_a, 0x08);
        key_holdoff = 200;    /* generous; shortened when the game acknowledges */
    }
}

void cia_key_event(uint8_t keycode, bool down)
{
    uint8_t code = (uint8_t)((keycode & 0x7F) | (down ? 0 : 0x80));
    int next = (keyq_head + 1) & 31;
    if (next == keyq_tail) return;
    keyq[keyq_head] = code;
    keyq_head = next;
}
