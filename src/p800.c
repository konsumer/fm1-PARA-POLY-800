/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 mtzvfilm (PARA/POLY-800, the engine and its measurements); fixed-point port for the FM-1.
 *
 * The Poly-800 engine of PARA/POLY-800 (engine/p800_dco.h), function by function, in integers:
 *   master clock (A4, bend CV smoothed) -> MSM5232 dividers -> footage counters 16' 8' 4' 2' (unipolar, every edge a
 *   band-limited step at its sub-sample time) -> measured footage gains per group / channel -> voice gate (7 % pedestal)
 *   x DEG1 / DEG2 (the CPU's 8-bit envelopes, ticked every 5.29 ms) -> DCO level law -> sum -> per-footage line HP ->
 *   y = x - 0.0108 x^3 -> + noise (DEG3) -> fixed path HP2 HP1 -> + large-step dips -> NJM2069 VCF (four OTA-C stages,
 *   bounded current law, zero-delay feedback) -> top-end LP -> chorus (BBD, compander).
 * What differs from the original, for the FM-1's CPU (no FPU) and memory:
 *   - it runs at 44.1 kHz, not 2x the host rate (no decimator): the BLEP is 8 zero crossings at 44.1 kHz instead of
 *     16 at 2x; edges keep their exact sub-sample time
 *   - pitch, MGs, levels, portamento are updated every 16 samples (0.36 ms; the MGs are smoothed at 13-20 Hz), the
 *     DEGs, gates, cutoff and everything in the signal path every sample
 *   - the sub-microsecond edge timing (16' lead, duty asymmetry) is left out: at 44.1 kHz it is under 1/20 sample
 *   - noise and drift use a sum of uniforms for the Gaussian
 *   - the VCF's small shift near cutoff 72 is applied as a cutoff offset (the same frequency change)
 *   - the held-key leak is max(level, leak) instead of sqrt(level^2 + leak^2) (it is at -88 dB) */
#include "fm1.h"
#include "p800.h"
#include "p800_tables.h"

/* The VCF's second solve with the stages' current-limited gains from the last sample instead of a fresh linear
 * pre-solve: 8 % less load. Against the two-solve engine, per 46 ms frame and third-octave band: median 0.001 dB,
 * 99.9 % within 0.27 dB, while the engine matches the Poly-800 within 0.6 dB (median, upstream's measurements).
 * -DP8_VCF_ONEPASS=0: the two solves (issue #5) */
#ifndef P8_VCF_ONEPASS
#define P8_VCF_ONEPASS 1
#endif

#define ONE24 (1 << 24)
#define ONE30 (1 << 30)
#define ONE16 (1 << 16)

static inline int32_t m30(int32_t a, int32_t b) { return (int32_t)(((int64_t)a * b) >> 30); }
static inline int32_t m24(int32_t a, int32_t b) { return (int32_t)(((int64_t)a * b) >> 24); }
static inline int32_t m16(int32_t a, int32_t b) { return (int32_t)(((int64_t)a * b) >> 16); }
static inline int clampi(int x, int lo, int hi) { return x < lo ? lo : x > hi ? hi
                                                                              : x; }
static inline int32_t absi(int32_t x) { return x < 0 ? -x : x; }
static inline int32_t sat(int32_t x, int32_t lim) { return x > lim ? lim : x < -lim ? -lim
                                                                                    : x; }

/* ---------------------------------------------------------------- random */
static uint64_t rng = 1; /* the original's xorshift64 */
static uint32_t urand32(void) {
  rng ^= rng << 13;
  rng ^= rng >> 7;
  rng ^= rng << 17;
  return (uint32_t)(rng >> 32);
}
static int32_t urand24(void) { return (int32_t)(urand32() >> 8); } /* [0, 1) Q24 */
static int32_t gauss24(void) {                                     /* unit variance, Q24 (sum of four uniforms) */
  int32_t s = 0;
  for (int i = 0; i < 4; i++) {
    s += urand24() - (ONE24 >> 1);
  }
  return m16(s, 113512); /* x sqrt(3) */
}

/* ---------------------------------------------------------------- filters: DF1 with the rounding carried (low
 * corners stay clean in fixed point) */
typedef struct {
  int32_t x1, x2, y1, y2, e;
} bq_t;
static inline int32_t bq_tick(bq_t *f, const int32_t *c, int32_t x) {
  int64_t acc = (int64_t)c[0] * x + (int64_t)c[1] * f->x1 + (int64_t)c[2] * f->x2 - (int64_t)c[3] * f->y1 - (int64_t)c[4] * f->y2 + f->e;
  int32_t y = (int32_t)(acc >> 30);
  f->e = (int32_t)(acc - ((int64_t)y << 30));
  f->x2 = f->x1, f->x1 = x, f->y2 = f->y1, f->y1 = y;
  return y;
}
static inline int32_t bq1_tick(bq_t *f, const int32_t *c, int32_t x) { /* first order (b2 = a2 = 0) */
  int64_t acc = (int64_t)c[0] * x + (int64_t)c[1] * f->x1 - (int64_t)c[3] * f->y1 + f->e;
  int32_t y = (int32_t)(acc >> 30);
  f->e = (int32_t)(acc - ((int64_t)y << 30));
  f->x1 = x, f->y1 = y;
  return y;
}
static void bq_clear(bq_t *f) { f->x1 = f->x2 = f->y1 = f->y2 = f->e = 0; }

/* ---------------------------------------------------------------- pitch: inc x 2^(cents / 1200) */
static uint32_t pitch_scale(uint32_t inc, int32_t cents8) { /* cents Q8 */
  int32_t o16 = (int32_t)(((int64_t)cents8 * 13981) >> 16); /* octaves Q16 */
  int oct = o16 >> 16;
  uint32_t fr = (uint32_t)o16 & 0xFFFF, i = fr >> 8, f = fr & 255;
  uint32_t m = P8_EXP2[i] + (uint32_t)(((uint64_t)(P8_EXP2[i + 1] - P8_EXP2[i]) * f) >> 8);
  uint64_t r = ((uint64_t)inc * m) >> 30;
  r = oct >= 0 ? r << oct : r >> -oct;
  return r > 0x7FFF0000u ? 0x7FFF0000u : (uint32_t)r;
}

int p8_fold_key(int n) {
  while (n < 36) {
    n += 12;
  }
  while (n > 84) {
    n -= 12;
  }
  return n;
}

/* ---------------------------------------------------------------- DEG: the CPU's envelopes (integer, as the unit) */
static int deg_lvl(int v) {
  v = clampi(v, 0, 31);
  return v <= 24 ? 8 * v : v < 31 ? 192 + 9 * (v - 24)
                                  : 254;
}
static int deg_rate(int v) {
  static const int8_t slow[7] = {2, 3, 4, 5, 6, 8, 10};
  v = clampi(v, 0, 31);
  if (v <= 8) {
    return (255 + v) / (v + 1); /* ceil(255 / (v + 1)) */
  }
  if (v == 9) {
    return 27;
  }
  if (v <= 18) {
    return 23 - 2 * (v - 10);
  }
  if (v <= 24) {
    return 25 - v;
  }
  return slow[v - 25];
}

typedef struct {
  int type, count, step, target, period, dir; /* type 0 hold, 1 ramp, 2 creep */
} stage_t;
typedef struct {
  stage_t decay, slope;
  int attackRate, releaseRate, attackCreep, releaseCreep;
} degtab_t;
static stage_t stage(int type, int count, int step, int target, int period, int dir) {
  stage_t s = {type, count, step, target, period, dir};
  return s;
}
static degtab_t deg_tab(const int8_t *d) { /* attack, decay, break, slope, sustain, release */
  degtab_t t;
  t.attackRate = deg_rate(d[0]);
  t.attackCreep = d[0] >= 25;
  {
    const int r = deg_rate(d[1]), u = 255 - deg_lvl(d[2]);
    t.decay = d[1] < 25 ? stage(1, u / r + 1, r, u, 1, 0) : stage(2, u, 0, 0, r, +1);
  }
  {
    const int r = deg_rate(d[3]), from = deg_lvl(d[2]), to = deg_lvl(d[4]), diff = from - to;
    if (d[3] < 25) {
      t.slope = stage(1, absi(diff) / r + 1, diff < 0 ? -r : r, 255 - to, 1, 0);
    } else {
      t.slope = diff >= 0 ? stage(2, diff + 1, 0, 0, r, +1) : stage(2, -diff, 0, 0, r, -1);
    }
  }
  t.releaseRate = deg_rate(d[5]);
  t.releaseCreep = d[5] >= 25;
  return t;
}

enum { D_ATTACK,
       D_DECAY,
       D_SLOPE,
       D_HOLD,
       D_RELEASE,
       D_IDLE };
typedef struct {
  int U, stage, type, cnt, step, target, period, pc, dir;
  int32_t lp; /* smoothed DAC (E = 255 - U), Q16 */
  int sU;     /* lp has settled on this U (its smoothing step is 0): nothing to do until U moves; -1 not settled */
} degch_t;
static const degch_t DEGCH0 = {255, D_IDLE, 0, 0, 0, 0, 1, 0, 0, 0, -1};

static void dc_begin(degch_t *g, stage_t s, int st) {
  g->stage = st, g->type = s.type, g->cnt = s.count, g->step = s.step, g->target = s.target;
  g->period = s.period, g->pc = s.period, g->dir = s.dir;
}
static void dc_next(degch_t *g, const degtab_t *t) {
  if (g->stage == D_ATTACK) {
    dc_begin(g, t->decay, D_DECAY);
  } else if (g->stage == D_DECAY) {
    dc_begin(g, t->slope, D_SLOPE);
  } else {
    g->stage = g->stage == D_SLOPE ? D_HOLD : D_IDLE;
    g->type = 0;
  }
}
static void dc_on(degch_t *g, const degtab_t *t) { /* a key restarts the attack from the current value */
  const int r = t->attackRate;
  dc_begin(g, !t->attackCreep ? stage(1, g->U / r + 1, -r, 0, 1, 0) : stage(2, g->U + 1, 0, 0, r, -1), D_ATTACK);
}
static void dc_off(degch_t *g, const degtab_t *t) { /* release from the current value */
  if (g->U == 255) {
    g->stage = D_IDLE, g->type = 0;
    return;
  }
  const int r = t->releaseRate;
  dc_begin(g, !t->releaseCreep ? stage(1, (255 - g->U) / r + 1, r, 255, 1, 0) : stage(2, 256 - g->U, 0, 0, r, +1), D_RELEASE);
}
static void dc_move_to(degch_t *g, int destination, int rate) {
  const int distance = absi(destination - g->U), direction = destination < g->U ? -1 : 1, r = deg_rate(rate);
  if (rate < 25) {
    dc_begin(g, stage(1, distance / r + 1, direction * r, destination, 1, 0), g->stage);
  } else {
    dc_begin(g, stage(2, distance + 1, 0, destination, r, direction), g->stage);
  }
}
static void dc_edit(degch_t *g, const int8_t *before, const int8_t *after, const degtab_t *t) {
  if (g->stage == D_ATTACK && before[0] != after[0]) {
    dc_on(g, t);
  } else if (g->stage == D_RELEASE && before[5] != after[5]) {
    dc_off(g, t);
  } else if (g->stage == D_DECAY && (before[1] != after[1] || before[2] != after[2])) {
    dc_move_to(g, 255 - deg_lvl(after[2]), after[1]);
  } else if (g->stage == D_SLOPE && (before[3] != after[3] || before[4] != after[4])) {
    dc_move_to(g, 255 - deg_lvl(after[4]), after[3]);
  } else if (g->stage == D_HOLD && before[4] != after[4]) {
    g->U = 255 - deg_lvl(after[4]);
  }
}
static void dc_tick(degch_t *g, const degtab_t *t) {
  if (g->type == 1) {
    if (--g->cnt) {
      g->U = (g->U + g->step) & 255;
    } else {
      g->U = g->target;
      dc_next(g, t);
    }
  } else if (g->type == 2) {
    if (--g->pc == 0) {
      g->pc = g->period;
      if (--g->cnt == 0) {
        dc_next(g, t);
      } else {
        g->U = (g->U + g->dir) & 255;
      }
    }
  }
}
static inline void dc_smooth(degch_t *g) {
  if (g->U == g->sU) {
    return; /* settled: the step below is 0 */
  }
  const int32_t d = m30(((255 - g->U) << 16) - g->lp, P8_A_DEG);
  if (d) {
    g->lp += d, g->sU = -1;
  } else {
    g->sU = g->U;
  }
}
static inline int32_t deg_amp(int32_t lp) { /* VCA law of the smoothed DAC, Q24 */
  int i = lp >> 16, f = (lp >> 8) & 255;
  if (i < 0) {
    return 0;
  }
  if (i > 255) {
    return P8_DEGAMP[256];
  }
  return P8_DEGAMP[i] + (((P8_DEGAMP[i + 1] - P8_DEGAMP[i]) * f) >> 8);
}

/* ---------------------------------------------------------------- MG */
typedef struct {
  uint32_t ph;
  int32_t lp, lpV, sh, g; /* Q24 */
  int32_t wait, ft;       /* samples */
} mg_t;
/* synced MG: MIDI clock ticks a cycle (MG_SYNC_BEATS x 24) */
static const uint16_t MG_SYNC_TICKS[16] = {384, 192, 96, 48, 32, 36, 24, 16, 18, 12, 8, 9, 6, 4, 3, 2};
static int mg_sync_ticks(int f) { return MG_SYNC_TICKS[f]; }

/* ---------------------------------------------------------------- voices, chains */
typedef struct {
  int idx, key, on, held, gate;
  uint32_t age;
  uint32_t ph[2], inc[2];
  int ksh[2];          /* inc >> ksh is 15..16 bits: edge times */
  int smax[2];         /* the largest footage shift that keeps inc << shift under half a cycle */
  int32_t gTone, gPed; /* Q24 */
  degch_t eg[2];
  int32_t onT, offT; /* samples to the CPU's key events, -1 none */
  int ckey;
  uint32_t cver;
  int8_t sh[2][4];          /* footage: log2 of its ratio to 16' after the fold */
  int32_t g[2][4];          /* footage gain, Q24 (0 off) */
  uint8_t n16[2];           /* the 16' note (dips) */
  int32_t pmc[2];           /* spread / drift / unison detune, cents Q8 */
  int32_t pan, ug, det, gl; /* pan Q16, unison gain Q24, detune cents Q8, portamento offset cents Q8 */
} voice_t;

#define NDIP 16
typedef struct {
  int32_t amp, t, ts; /* amp Q24, t kernel grid Q8, tail scale Q12 */
} dip_t;

enum { L_SQ16,
       L_SQ8,
       L_SAW16,
       L_SAW8,
       L_REST,
       NLINE };
typedef struct {
  bq_t footHp[4], sec[2], rlp;
  dip_t dips[NDIP];
  int ndip;
  int32_t gQ[2], gStep[2], gStepMax[2], gStepT[2];
  int gUp[2], gDown[2], gStepCh[2], gStepW[2], gStepN[2];
  int32_t vs[4], cutCur, kCur; /* VCF states Q24, cutoff Q16, k Q24 */
  int32_t co[4];               /* P8_VCF_ONEPASS: the stages' gains from the last sample (0: not yet) */
  int32_t lG, lF, lW[4], lCas; /* the linear pass's weights for G and feedback lG, lF (lG 0: none yet) */
  uint32_t lRec;
  int lastKey;
  degch_t e3ch;
  int32_t e3, e3v; /* noise VCA Q24, VCF CV Q16 */
  int32_t e3onT, e3offT;
  int32_t pan, gl, gr; /* Q16, Q24, Q24 */
  int32_t cutTgt;      /* Q16, control rate */
  uint32_t idle;       /* samples silent (POLY: a silent chain is skipped) */
  uint8_t loud;        /* an output past P8_REST_Q in the last run */
} chain_t;

/* A chain's excitation from one core's voices (p8_render runs the voices on two cores, each into its own): the
 * BLEP accumulators (the naive part added Z on) and each sample's group steps for the dips. Two cores' add up */
typedef struct {
  int32_t acc[NLINE][32];
  int32_t gQ[P8_CR][2], gStep[P8_CR][2], gMax[P8_CR][2], gT[P8_CR][2];
  int16_t gN[P8_CR][2];
  uint8_t gUp[P8_CR][2], gDown[P8_CR][2], gCh[P8_CR][2], gW[P8_CR][2];
} exc_t;
static exc_t X[2][8];

static struct {
  p8_prog_t p;
  p8_vcfg_t vc;
  int nv, rr, nChains, stereo;
  uint32_t clock, ver;
  voice_t voices[8];
  chain_t chains[8];
  degtab_t degTab[3];
  int32_t degPh; /* Q8 samples */
  int degNx;     /* 1 + the first DEG slot after degPh (0: not known yet) */
  int32_t lvCur[2];
  int32_t resonanceTarget;          /* Q24 */
  int32_t bendTarget, bendCur, a4c; /* cents Q8 */
  int joyDco;
  mg_t mg1, mg2, vmg1[8], vmg2[8];
  int32_t clkC, mg1C[2], ampMod;         /* cents Q8, Q24 */
  int32_t vClkC[8], vPmC[8][2], vAmp[8]; /* per-voice MG (POLY type, POLY mode) */
  int tempo;                             /* BPM x 100 */
  uint32_t syncTicks;
  int syncing;
  int stack[128], nstack;
  int32_t driftCom, driftV[16]; /* cents Q8 */
  int32_t lvScale;              /* Q16 */
  int apos;
  uint32_t nInt;
  uint32_t ctl;
  uint32_t sounding;
  /* chorus */
  int32_t chBuf[512];
  int chPos;
  uint32_t chPh;
  int32_t chEnv, chMix, chG; /* Q24, Q30, Q24 */
  int chActive;
  bq_t chHp, chLp1, chLp2, chLp3;
} E;

static int mgPerVoice(void) { return E.vc.type == 1 && E.vc.mode == 0; }
static int chainOf(int i) { return E.vc.type ? i : (E.vc.mode == 2 && E.vc.uwid > 0 ? (i & 1) : 0); }
static int uniN(void) { return E.vc.mode == 1 ? 1 : E.vc.mode == 2 ? clampi(E.vc.unin, 1, E.nv)
                                                                   : E.nv; }

/* ---------------------------------------------------------------- MG helpers (one control step = P8_CR samples) */
static void delayKey(mg_t *m, int steps, int soft) {
  m->wait = P8_MG_DELAY * steps;
  if (!soft || steps == 0) {
    m->g = steps > 0 ? 0 : ONE24;
  }
  m->ft = m->wait / 2;
}
static void gateStep(mg_t *m, int fade) {
  if (m->wait > 0) {
    m->wait -= P8_CR;
    if (fade) {
      int32_t g = m->g - (int32_t)((ONE24 / 220) * P8_CR / 1); /* 5 ms ramp down */
      m->g = g < 0 ? 0 : g;
    } else {
      m->g = 0;
    }
  } else if (m->g < ONE24) {
    if (fade && m->ft > 0) {
      int32_t g = m->g + (int32_t)((uint32_t)(ONE24 >> 4) / (uint32_t)m->ft * (P8_CR << 4) / 1);
      m->g = g > ONE24 ? ONE24 : g;
    } else {
      m->g = ONE24;
    }
  }
}
static void vmgKey(int i) {
  const int s = E.voices[i].gate;
  delayKey(&E.vmg2[i], E.p.mgDelay, s);
  delayKey(&E.vmg1[i], E.vc.mg1delay, s);
}
static void mgKey(void) {
  int sounding = 0;
  for (int i = 0; i < E.nv; i++) {
    sounding |= E.voices[i].gate;
  }
  if (!sounding || !mgPerVoice()) {
    if (!E.vc.mgsync) {
      E.mg2.ph = 0;
    }
    if (!E.vc.mg1sync) {
      E.mg1.ph = 0;
    }
  }
  delayKey(&E.mg2, E.p.mgDelay, 0);
  delayKey(&E.mg1, E.vc.mg1delay, sounding);
}
static int32_t mgWave(const mg_t *m, int wave) { /* the wave at the MG's phase, Q24 [-1, 1] */
  const int32_t p = (int32_t)(m->ph >> 8);
  switch (wave) {
    case 1:
      return p < ONE24 / 2 ? ONE24 : -ONE24;
    case 2:
      return ONE24 - 2 * p;
    case 3:
      return sine(m->ph) << 9;
    case 4:
      return m->sh;
    default:
      return p < ONE24 / 4 ? 4 * p : p < 3 * (ONE24 / 4) ? 2 * ONE24 - 4 * p
                                                         : 4 * p - 4 * ONE24;
  }
}
static int32_t mgStep(mg_t *m, int freq, int sync, int wave) { /* one control step, the raw wave */
  const uint32_t ph0 = m->ph;
  uint32_t inc;
  if (sync) {
    inc = (uint32_t)E.tempo * 66485u / (uint32_t)(P8_MGBEATS[clampi(freq, 0, 15)] >> 4);
  } else {
    inc = P8_MGINC[clampi(freq, 0, 15)];
  }
  m->ph += inc * P8_CR;
  if (wave == 4 && m->ph < ph0) {
    m->sh = 2 * urand24() - ONE24;
  }
  return mgWave(m, wave);
}
void p8_set_tempo(int bpm100) {
  if (bpm100 >= 2000 && bpm100 <= 40000) {
    E.tempo = bpm100;
  }
}
void p8_clock_tick(uint32_t ticks) { /* host clock position: synced MGs follow it */
  if (E.vc.mgsync) {
    uint32_t ct = (uint32_t)mg_sync_ticks(clampi(E.p.mgFreq, 0, 15));
    uint32_t ph = (ticks % ct) * (0xFFFFFFFFu / ct);
    if (E.vc.mg2wave == 4 && E.mg2.ph > ph && E.mg2.ph - ph > 0x80000000u) {
      E.mg2.sh = 2 * urand24() - ONE24;
    }
    E.mg2.ph = ph;
  }
  if (E.vc.mg1sync) {
    uint32_t ct = (uint32_t)mg_sync_ticks(clampi(E.vc.mg1freq, 0, 15));
    uint32_t ph = (ticks % ct) * (0xFFFFFFFFu / ct);
    if (E.vc.mg1wave == 4 && E.mg1.ph > ph && E.mg1.ph - ph > 0x80000000u) {
      E.mg1.sh = 2 * urand24() - ONE24;
    }
    E.mg1.ph = ph;
  }
}

/* ---------------------------------------------------------------- voice cache: footage folds, gains */
static uint32_t base_inc(int key, int c) { /* 16' step at A4 = 440, no detune */
  int k = clampi(key + (c == 1 ? E.p.interval : 0), 0, 127), oct = clampi(E.p.oct[c], 0, 2);
  uint32_t inc = P8_INC16[k];
  return oct == 0 ? inc >> 1 : oct == 2 ? inc << 1
                                        : inc;
}
static void cache(voice_t *v) {
  for (int c = 0; c < 2; c++) {
    const uint32_t f16 = base_inc(v->key, c);
    const int saw = E.p.wave[c] == 1;
    const int grp = E.p.dbl ? c : (v->idx < 4 ? 0 : 1), ch = v->idx % 4;
    const int nOn = E.p.feet[c][0] + E.p.feet[c][1] + E.p.feet[c][2] + E.p.feet[c][3];
    for (int f = 0; f < 4; f++) {
      int s = f;
      while (s > 0 && ((uint64_t)f16 << s) > P8_TOP_INC) {
        s--;
      }
      v->sh[c][f] = (int8_t)s;
      v->g[c][f] = E.p.feet[c][f] ? P8_FGAIN[saw][grp][ch][f][clampi(nOn, 0, 4)] : 0;
    }
    v->n16[c] = (uint8_t)clampi(v->key + (c == 1 ? E.p.interval : 0) + 12 * (E.p.oct[c] - 1) - 12, 0, 127);
  }
  v->ckey = v->key;
  v->cver = E.ver;
}

/* ---------------------------------------------------------------- layout: chains, pans, unison */
static void silenceExtraVoices(void) {
  for (int i = E.nv; i < 8; ++i) {
    voice_t *v = &E.voices[i];
    v->on = v->held = v->gate = 0;
    v->onT = v->offT = -1;
    v->key = -1;
    v->gTone = v->gPed = 0;
    v->eg[0] = v->eg[1] = DEGCH0;
  }
}
static void pan_gains(chain_t *C) { /* sqrt(2) cos / sin of (pan + 1) pi / 4 */
  int i = clampi((C->pan + ONE16) >> 9, 0, 256);
  C->gl = (P8_COS[i] * 46341) >> 6;
  C->gr = (P8_COS[256 - i] * 46341) >> 6;
}
/* the Poly-800's voices: 8, or 4 in DOUBLE (both DCOs a voice). The EX's true poly kept 8 in DOUBLE (16 DCOs and
 * 8 VCFs, past what the FM-1 can run); here POLY follows the instrument too */
static int voiceCount(void) { return E.p.dbl ? 4 : 8; }
static void layout(void) {
  E.nChains = E.vc.type ? E.nv : (E.vc.mode == 2 && E.vc.uwid > 0 ? 2 : 1);
  const int n = uniN(), w16 = clampi(E.vc.uwid, 0, 10) * ONE16 / 10;
  for (int i = 0; i < 8; i++) {
    voice_t *v = &E.voices[i];
    v->pan = 0, v->ug = ONE24;
    if (E.vc.mode == 2 && i < n && n > 1) {
      int32_t side = (i & 1) ? -ONE16 : ONE16;
      int32_t mag = 39322 + 26214 * 2 * (i / 2) / (n - 1 > 2 ? n - 1 : 2);
      mag = mag > ONE16 ? ONE16 : mag;
      v->pan = m16(m16(w16, side), mag);
      v->ug = P8_RSQRT[n];
      v->det = 4 * E.vc.udet * 256 * (2 * i - (n - 1)) / (n - 1);
    } else {
      v->det = 0;
    }
  }
  for (int j = 0; j < 8; j++) {
    chain_t *C = &E.chains[j];
    C->pan = E.vc.type ? E.voices[j].pan : (E.nChains == 2 ? (j ? -w16 : w16) : 0);
    pan_gains(C);
  }
  E.stereo = 0;
  for (int j = 0; j < E.nChains; j++) {
    E.stereo |= E.chains[j].pan != 0;
  }
  if (!E.vc.type && E.nChains == 2) {
    for (int i = 0; i < 8; i++) {
      E.voices[i].pan = 0;
    }
  }
  E.ver++;
}

/* ---------------------------------------------------------------- the cutoff */
static int32_t mgVcfOf(int j) { /* MG -> VCF of chain j, depth units Q24 */
  const int pv = mgPerVoice();
  const int32_t g2 = pv ? E.vmg2[j].g : E.mg2.g, g1 = pv ? E.vmg1[j].g : E.mg1.g;
  return E.p.mgVcf * m24(g2, E.mg2.lpV) + E.vc.mg1vcf * m24(g1, E.mg1.lpV);
}
static int32_t cutTarget(int j) { /* Q16 cutoff steps */
  const chain_t *C = &E.chains[j];
  int k = C->lastKey, hi = -1;
  for (int i = 0; i < E.nv; i++) {
    if (chainOf(i) == j && E.voices[i].on && E.voices[i].key > hi) {
      hi = E.voices[i].key;
    }
  }
  if (hi >= 0) {
    k = hi;
  }
  /* KBD follows the highest held key; half: floor(d / 2) + 0.5, d = key - C6 */
  int32_t off = E.p.kbd == 2 ? (k - 60) * ONE16 : E.p.kbd == 1 ? (((k - 84) >> 1) * ONE16 + ONE16 / 2)
                                                               : 0;
  int32_t eg = m16(P8_EG3K[E.p.egPol ? 1 : 0][clampi(E.p.egInt, 0, 15)], C->e3v);
  int32_t t = E.p.cutoff * ONE16 + off + eg + m24(P8_MG_VCF_STEP, mgVcfOf(j));
  return t < P8_VCF_CMIN ? P8_VCF_CMIN : t;
}

static void clear_chain_state(int j);
static void clear_chain_signal(int j) {
  for (int k = 0; k < 2; k++) {
    for (int l = 0; l < NLINE; l++) {
      for (int i = 0; i < 32; i++) {
        X[k][j].acc[l][i] = 0;
      }
    }
  }
  clear_chain_state(j);
}
static void clear_chain_state(int j) { /* (a chain at rest: its excitation is all zero already) */
  chain_t *C = &E.chains[j];
  for (int l = 0; l < 4; l++) {
    bq_clear(&C->footHp[l]);
  }
  bq_clear(&C->sec[0]);
  bq_clear(&C->sec[1]);
  bq_clear(&C->rlp);
  for (int i = 0; i < 4; i++) {
    C->vs[i] = C->co[i] = 0;
  }
  C->lG = 0;
  C->ndip = 0;
  C->cutCur = C->cutTgt = cutTarget(j);
  C->kCur = E.resonanceTarget;
}
static void clear_signal_state(void) {
  for (int j = 0; j < 8; j++) {
    clear_chain_signal(j);
  }
  for (int i = 0; i < 512; i++) {
    E.chBuf[i] = 0;
  }
  bq_clear(&E.chHp), bq_clear(&E.chLp1), bq_clear(&E.chLp2), bq_clear(&E.chLp3);
  E.chPos = 0, E.chEnv = 0, E.chActive = 0;
}

/* ---------------------------------------------------------------- program, voice settings */
static int eq8(const int8_t *a, const int8_t *b, int n) {
  for (int i = 0; i < n; i++) {
    if (a[i] != b[i]) {
      return 0;
    }
  }
  return 1;
}
static void chainOff(int j) {
  chain_t *C = &E.chains[j];
  C->e3offT = C->e3onT + P8_DEG_TICKS > P8_DEG_LOFF ? C->e3onT + P8_DEG_TICKS : P8_DEG_LOFF;
}
static void voiceOff(voice_t *v) {
  v->on = 0;
  v->offT = v->onT + P8_DEG_TICKS > P8_DEG_LOFF ? v->onT + P8_DEG_TICKS : P8_DEG_LOFF;
}
void p8_all_off(void) {
  E.nstack = 0;
  for (int i = 0; i < 8; i++) {
    if (E.voices[i].on) {
      voiceOff(&E.voices[i]);
    }
  }
  for (int j = 0; j < E.nChains; ++j) {
    chainOff(j);
  }
}

/* a program change restarts the voice rotation at voice 0 (measured); setProg(.., 0, 0) only edits values */
void p8_set_prog(const p8_prog_t *np, int snap, int programChange) {
  const int voiceCountChanged = np->dbl != E.p.dbl;
  if (voiceCountChanged) {
    p8_all_off();
  }
  int recache = voiceCountChanged || np->interval != E.p.interval || np->detune != E.p.detune;
  for (int c = 0; c < 2; ++c) {
    recache |= np->oct[c] != E.p.oct[c] || np->wave[c] != E.p.wave[c] || !eq8(np->feet[c], E.p.feet[c], 4);
  }
  for (int e = 0; e < 3; ++e) {
    if (programChange) {
      E.degTab[e] = deg_tab(np->deg[e]);
    } else if (!eq8(np->deg[e], E.p.deg[e], 6)) {
      const degtab_t tab = deg_tab(np->deg[e]);
      if (e == 2) {
        for (int j = 0; j < 8; j++) {
          dc_edit(&E.chains[j].e3ch, E.p.deg[e], np->deg[e], &tab);
        }
      } else if (e == 0 || E.p.dbl) {
        for (int i = 0; i < 8; i++) {
          dc_edit(&E.voices[i].eg[e], E.p.deg[e], np->deg[e], &tab);
        }
      }
      E.degTab[e] = tab;
    }
  }
  if (np->res != E.p.res || programChange) {
    E.resonanceTarget = P8_VCFK[clampi(np->res, 0, 15)];
  }
  E.p = *np;
  if (recache) {
    E.ver++;
  }
  if (voiceCountChanged || programChange) {
    E.nv = voiceCount();
    layout();
    silenceExtraVoices();
    if (voiceCountChanged) {
      for (int i = 0; i < 8; i++) {
        E.voices[i].eg[1] = DEGCH0;
      }
    }
  }
  if (programChange) {
    E.rr = 0;
    E.nstack = 0;
    for (int i = 0; i < 8; i++) {
      voice_t *v = &E.voices[i];
      v->on = 0, v->key = -1, v->gTone = v->gPed = 0;
      v->eg[0] = v->eg[1] = DEGCH0;
      v->onT = v->offT = -1;
      v->held = v->gate = 0;
    }
    for (int j = 0; j < 8; j++) {
      chain_t *C = &E.chains[j];
      C->e3ch = DEGCH0, C->e3 = C->e3v = 0, C->e3onT = C->e3offT = -1;
    }
  }
  if (E.rr >= E.nv) {
    E.rr = 0;
  }
  if (snap) {
    for (int c = 0; c < 2; c++) {
      E.lvCur[c] = P8_LV[clampi(E.p.level[c], 0, 31)];
    }
    for (int j = 0; j < 8; j++) {
      E.chains[j].cutCur = E.chains[j].cutTgt = cutTarget(j);
      E.chains[j].kCur = E.resonanceTarget;
    }
  }
}

void p8_set_vcfg(const p8_vcfg_t *cfg) {
  p8_vcfg_t vcfg = *cfg;
  vcfg.type = P8_POLY_VCF ? vcfg.type : 0; /* (the Poly-800's filter) */
  const p8_vcfg_t *c = &vcfg;
  const int re = c->mode != E.vc.mode || c->type != E.vc.type || c->unin != E.vc.unin;
  const int split = !re && !c->type && c->mode == 2 && E.vc.uwid <= 0 && c->uwid > 0;
  const int relayout = re || c->udet != E.vc.udet || c->uwid != E.vc.uwid;
  if (E.vc.porta && !c->porta) {
    for (int i = 0; i < 8; i++) {
      E.voices[i].gl = 0;
    }
  }
  E.vc = *c;
  if (relayout) {
    E.nv = voiceCount();
    layout();
    silenceExtraVoices();
  }
  if (split) {
    const chain_t *shared = &E.chains[0];
    chain_t *right = &E.chains[1];
    const int hasVoice = uniN() > 1;
    right->lastKey = shared->lastKey;
    right->e3ch = hasVoice ? shared->e3ch : DEGCH0;
    right->e3 = hasVoice ? shared->e3 : 0;
    right->e3v = hasVoice ? shared->e3v : 0;
    right->e3onT = hasVoice ? shared->e3onT : -1;
    right->e3offT = hasVoice ? shared->e3offT : -1;
    clear_chain_signal(1);
    if (hasVoice) {
      right->cutCur = shared->cutCur;
      right->kCur = shared->kCur;
    }
  }
  if (re) {
    E.rr = 0;
    E.nstack = 0;
    for (int i = 0; i < 8; i++) {
      if (E.voices[i].on) {
        voiceOff(&E.voices[i]);
      }
    }
    for (int j = 0; j < 8; j++) {
      chainOff(j);
    }
  }
}

void p8_set_bend(int msb) { E.bendTarget = P8_BENDC[clampi(msb, 0, 127)]; }
/* MIDI CC1 (joystick Y+, MG -> DCO): depth index cc >> 3 on the MG_DC table; the larger of it and the program's */
void p8_set_mod(int cc) { E.joyDco = clampi(cc, 0, 127) >> 3; }
void p8_set_a4(int a4x10) { E.a4c = P8_A4C[clampi(a4x10, 4150, 4650) - 4150] * 16; }

void p8_all_sound_off(void) {
  E.nstack = 0;
  E.rr = 0;
  for (int i = 0; i < 8; i++) {
    voice_t *v = &E.voices[i];
    v->on = v->held = v->gate = 0;
    v->onT = v->offT = -1;
    v->key = -1;
    v->gTone = v->gPed = 0;
    v->gl = 0;
    v->eg[0] = v->eg[1] = DEGCH0;
  }
  for (int j = 0; j < 8; j++) {
    chain_t *C = &E.chains[j];
    C->e3ch = DEGCH0, C->e3 = C->e3v = 0, C->e3onT = C->e3offT = -1;
  }
  clear_signal_state();
}
void p8_reset(void) {
  E.bendTarget = E.bendCur = 0;
  E.joyDco = 0;
  p8_set_prog(&E.p, 1, 1);
  for (int j = 0; j < 8; j++) {
    chain_t *C = &E.chains[j];
    C->e3ch = DEGCH0, C->e3 = C->e3v = 0, C->e3onT = C->e3offT = -1;
  }
  clear_signal_state();
}

/* ---------------------------------------------------------------- notes */
static void glideTo(voice_t *v, int key) { /* portamento: from the voice's current pitch */
  if (E.vc.porta <= 0 || v->key < 0 || v->key == key) {
    if (E.vc.porta <= 0) {
      v->gl = 0;
    }
    return;
  }
  v->gl += 25600 * (v->key - key);
}
static uint32_t d1d2_offset(int voice, int key) { /* fixed per voice / key while held (measured); the rule is unknown */
  uint32_t h = (uint32_t)voice * 2654435761u + (uint32_t)key * 40503u + 12345u;
  h ^= h >> 15;
  h *= 2246822519u;
  h ^= h >> 13;
  return (h & 0xFFFF) << 16;
}

static void stackOn(int key) {
  int n0 = 0;
  for (int i = 0; i < E.nstack; i++) {
    if (E.stack[i] != key) {
      E.stack[n0++] = E.stack[i];
    }
  }
  E.nstack = n0;
  E.stack[E.nstack++] = key;
  const int n = uniN(), legato = E.nstack > 1;
  if (!legato) {
    mgKey();
    for (int i = 0; i < n; i++) {
      chain_t *C = &E.chains[chainOf(i)];
      C->e3onT = P8_DEG_LON, C->e3offT = -1;
    }
  }
  for (int i = 0; i < n; i++) {
    voice_t *v = &E.voices[i];
    if (v->key != key && E.p.dbl) {
      v->ph[1] = v->ph[0] + d1d2_offset(v->idx, key);
    }
    glideTo(v, key);
    v->key = key, v->on = 1, v->age = ++E.clock;
    E.chains[chainOf(i)].lastKey = key;
    if (!legato) {
      v->onT = P8_DEG_LON, v->offT = -1;
    }
  }
}
static void stackOff(int key) {
  const int top = E.nstack > 0 && E.stack[E.nstack - 1] == key;
  int n0 = 0;
  for (int i = 0; i < E.nstack; i++) {
    if (E.stack[i] != key) {
      E.stack[n0++] = E.stack[i];
    }
  }
  E.nstack = n0;
  const int n = uniN();
  if (E.nstack == 0) {
    for (int i = 0; i < n; i++) {
      if (E.voices[i].on) {
        voiceOff(&E.voices[i]);
      }
    }
    for (int j = 0; j < E.nChains; j++) {
      chainOff(j);
    }
  } else if (top) { /* legato back to the previous key */
    int k = E.stack[E.nstack - 1];
    for (int i = 0; i < n; i++) {
      glideTo(&E.voices[i], k);
      E.voices[i].key = k;
      E.chains[chainOf(i)].lastKey = k;
    }
  }
}

/* voice allocation (measured): a key that still owns a voice reuses it; free voices in turn; else the oldest */
void p8_note_on(int key) {
  key = p8_fold_key(key);
  if (E.vc.mode != 0) {
    stackOn(key);
    return;
  }
  {
    int held = 0;
    for (int i = 0; i < E.nv; i++) {
      held |= E.voices[i].on;
    }
    if (!held) {
      mgKey(); /* first key: MGs restart (phase 0, rising) and their delays */
    }
  }
  voice_t *pick = 0;
  for (int i = 0; i < E.nv && !pick; i++) {
    if (E.voices[i].key == key) {
      pick = &E.voices[i];
    }
  }
  const int reuse = pick != 0;
  if (!pick) {
    int best = 1 << 30;
    for (int i = 0; i < E.nv; i++) {
      voice_t *v = &E.voices[i];
      if (!v->on) {
        int d = ((v->idx - E.rr) % E.nv + E.nv) % E.nv;
        if (d < best) {
          best = d;
          pick = v;
        }
      }
    }
    if (pick) {
      E.rr = (pick->idx + 1) % E.nv;
    } else {
      pick = &E.voices[0];
      for (int i = 1; i < E.nv; i++) {
        if (E.voices[i].age < pick->age) {
          pick = &E.voices[i];
        }
      }
    }
  }
  const int ci = chainOf(pick->idx);
  if (mgPerVoice()) {
    vmgKey(pick->idx);
  }
  { /* DEG3 of this chain */
    int held = 0;
    for (int i = 0; i < E.nv; i++) {
      if (chainOf(i) == ci) {
        held |= E.voices[i].on;
      }
    }
    if (!held || E.p.egTrig) {
      E.chains[ci].e3onT = P8_DEG_LON;
      E.chains[ci].e3offT = -1;
    }
  }
  if (reuse) {
    pick->on = 1, pick->age = ++E.clock, E.chains[ci].lastKey = key, pick->onT = P8_DEG_LON, pick->offT = -1;
    return;
  }
  if (pick->key != key && E.p.dbl) {
    pick->ph[1] = pick->ph[0] + d1d2_offset(pick->idx, key);
  }
  glideTo(pick, key);
  pick->key = key, pick->on = 1, pick->age = ++E.clock;
  E.chains[ci].lastKey = key;
  pick->onT = P8_DEG_LON, pick->offT = -1;
}

void p8_note_off(int key) {
  key = p8_fold_key(key);
  if (E.vc.mode != 0) {
    stackOff(key);
    return;
  }
  for (int i = 0; i < E.nv; i++) {
    if (E.voices[i].key == key && E.voices[i].on) {
      voiceOff(&E.voices[i]);
    }
  }
  for (int j = 0; j < E.nChains; j++) {
    int held = 0;
    for (int i = 0; i < E.nv; i++) {
      if (chainOf(i) == j) {
        held |= E.voices[i].on;
      }
    }
    if (!held) {
      chainOff(j);
    }
  }
}

void p8_choke(int key) {
  key = p8_fold_key(key);
  if (E.vc.mode != 0) {
    stackOff(key);
  }
  for (int i = 0; i < 8; i++) {
    voice_t *v = &E.voices[i];
    if (v->key == key) {
      v->on = v->held = v->gate = 0;
      v->onT = v->offT = -1;
      v->key = -1;
      v->gTone = v->gPed = 0;
      v->eg[0] = v->eg[1] = DEGCH0;
    }
  }
  for (int j = 0; j < E.nChains; ++j) {
    int held = 0;
    for (int i = 0; i < E.nv; ++i) {
      held |= chainOf(i) == j && E.voices[i].on;
    }
    if (!held) {
      chain_t *C = &E.chains[j];
      C->e3ch = DEGCH0, C->e3 = C->e3v = 0, C->e3onT = C->e3offT = -1;
    }
  }
}

/* ---------------------------------------------------------------- control: every P8_CR samples */
static void updatePitch(void) { /* every 256 samples: spread (static), drift, unison detune -> per-voice cents */
  const int drift = E.vc.drift;
  if (drift > 0) {
    E.driftCom = m30(E.driftCom, P8_DRIFT_AC) + (int32_t)(((int64_t)m30(gauss24(), P8_DRIFT_SC) * (13 * drift)) >> 24);
    const int sv = 205 * (drift - 1 > 0 ? drift - 1 : 0); /* 0.8 c per step beyond 1, Q8 */
    for (int k = 0; k < 16; k++) {
      E.driftV[k] = sv > 0 ? m30(E.driftV[k], P8_DRIFT_AV) + (int32_t)(((int64_t)m30(gauss24(), P8_DRIFT_SV) * sv) >> 24) : 0;
    }
  } else {
    E.driftCom = 0;
    for (int k = 0; k < 16; k++) {
      E.driftV[k] = 0;
    }
  }
  for (int i = 0; i < 8; i++) {
    for (int c = 0; c < 2; c++) {
      E.voices[i].pmc[c] = ((384 * E.vc.spread * P8_SPREAD[2 * i + c]) >> 16) + E.driftCom + E.driftV[2 * i + c] + E.voices[i].det;
    }
  }
}

/* control(), a voice's part: its DCO clocks (run with the voices, on their core) */
static void controlVoice(int i) {
  const int pv = mgPerVoice(), nch = E.p.dbl ? 2 : 1;
  voice_t *v = &E.voices[i];
  if (v->key < 0) {
    return;
  }
  if (v->ckey != v->key || v->cver != E.ver) {
    cache(v);
  }
  for (int c = 0; c < nch; c++) {
    int32_t ct = E.clkC + v->pmc[c] + v->gl + (pv ? E.vClkC[i] + E.vPmC[i][c] : E.mg1C[c]) + (c == 1 ? P8_DETC[clampi(E.p.detune, 0, 3)] : 0);
    uint32_t inc = pitch_scale(base_inc(v->key, c), ct);
    int k = 0;
    while ((inc >> k) >= 65536u) {
      k++;
    }
    v->inc[c] = inc;
    v->ksh[c] = k;
    k = 0;
    while (k < 3 && (inc << (k + 1)) < 0x80000000u && inc < 0x40000000u >> k) {
      k++;
    }
    v->smax[c] = k;
  }
}
static void control(void) {
  if ((E.ctl & 15) == 0) {
    updatePitch();
  }
  E.ctl++;
  if (E.vc.porta > 0) {
    const int32_t a = P8_PORTA[clampi(E.vc.porta, 0, 10)];
    for (int i = 0; i < 8; i++) {
      voice_t *v = &E.voices[i];
      if (v->gl) {
        v->gl = m30(v->gl, a);
        if (absi(v->gl) < 3) {
          v->gl = 0;
        }
      }
    }
  }
  E.bendCur += m30(E.bendTarget - E.bendCur, P8_A_BEND);
  int32_t cents = E.bendCur + E.a4c;
  { /* MG: wave -> 1-pole LP -> exponential pitch modulation of the master clock */
    const int32_t w2 = mgStep(&E.mg2, E.p.mgFreq, E.vc.mgsync, E.vc.mg2wave);
    E.mg2.lp += m30(w2 - E.mg2.lp, P8_A_MGP);
    E.mg2.lpV += m30(w2 - E.mg2.lpV, P8_A_MGV);
    gateStep(&E.mg2, 0);
    const int32_t dc2 = P8_MGDC[clampi(E.p.mgDco > E.joyDco ? E.p.mgDco : E.joyDco, 0, 15)];
    const int32_t c2 = m24(dc2, E.mg2.lp);
    const int m1 = E.vc.mg1dco1 || E.vc.mg1dco2 || E.vc.mg1vcf || E.vc.mg1amp;
    if (m1) {
      const int32_t w1 = mgStep(&E.mg1, E.vc.mg1freq, E.vc.mg1sync, E.vc.mg1wave);
      E.mg1.lp += m30(w1 - E.mg1.lp, P8_A_MGP);
      E.mg1.lpV += m30(w1 - E.mg1.lpV, P8_A_MGV);
      gateStep(&E.mg1, 1);
      for (int c = 0; c < 2; c++) { /* MG1 -> DCO1 / DCO2 separately */
        int d = c ? E.vc.mg1dco2 : E.vc.mg1dco1;
        E.mg1C[c] = d ? m24(m24(E.mg1.g, P8_MGDC[clampi(d, 0, 15)]), E.mg1.lp) : 0;
      }
      /* 1 - g 0.9 (amp / 15) 0.5 (1 - lp) */
      E.ampMod = ONE24 - m24(m24(E.mg1.g, 15099494 / 15 * E.vc.mg1amp / 2), ONE24 - E.mg1.lp);
    } else {
      E.ampMod = ONE24, E.mg1C[0] = E.mg1C[1] = 0;
    }
    E.clkC = cents + m24(E.mg2.g, c2);
    if (mgPerVoice()) { /* shared MG phase, per-voice delay / fade-in */
      E.clkC = cents, E.ampMod = ONE24, E.mg1C[0] = E.mg1C[1] = 0;
      for (int i = 0; i < E.nv; i++) {
        mg_t *a = &E.vmg2[i], *b = &E.vmg1[i];
        gateStep(a, 1);
        if (m1) {
          gateStep(b, 1);
        }
        E.vClkC[i] = m24(a->g, c2);
        for (int c = 0; c < 2; c++) {
          int d = c ? E.vc.mg1dco2 : E.vc.mg1dco1;
          E.vPmC[i][c] = (!m1 || !d) ? 0 : m24(m24(b->g, P8_MGDC[clampi(d, 0, 15)]), E.mg1.lp);
        }
        E.vAmp[i] = m1 ? ONE24 - m24(m24(b->g, 15099494 / 15 * E.vc.mg1amp / 2), ONE24 - E.mg1.lp) : ONE24;
      }
    }
  }
  const int nch = E.p.dbl ? 2 : 1;
  for (int c = 0; c < nch; c++) {
    E.lvCur[c] += m30(P8_LV[clampi(E.p.level[c], 0, 31)] - E.lvCur[c], P8_A_LVL);
  }
  { /* the square law's reference: lvTab[16] / max(level, lvTab[4]) */
    int32_t mx = E.p.dbl && E.lvCur[1] > E.lvCur[0] ? E.lvCur[1] : E.lvCur[0];
    if (mx < P8_LV[4]) {
      mx = P8_LV[4];
    }
    E.lvScale = (int32_t)(((uint32_t)P8_LV[16] << 7) / (uint32_t)(mx >> 9));
  }
  {                                /* chorus compander: wet falls by CH_EXP dB per dB below CH_TH of the input envelope */
    int32_t env = E.chEnv, l2 = 0; /* log2(env) Q8, env Q24 */
    if (env <= 0) {
      l2 = -30 * 256;
    } else {
      int e = 0;
      while ((env >> e) >= 2) {
        e++;
      }
      /* env in [2^e, 2^(e+1)): mantissa by linear approximation (good to 0.09 octave) */
      int32_t mant = e >= 8 ? (env >> (e - 8)) - 256 : (env << (8 - e)) - 256;
      l2 = (e - 24) * 256 + mant;
    }
    if (l2 < P8_CH_TH_L2) {
      int32_t x = (int32_t)(((int64_t)(l2 - P8_CH_TH_L2) * P8_CH_EXP) >> 16); /* log2 of the gain, Q8 (< 0) */
      int oct = x >> 8;
      int32_t f = x & 255;
      int32_t g = (int32_t)(P8_EXP2[f] >> 6); /* Q24 */
      E.chG = oct > -24 ? g >> -oct : 0;
    } else {
      E.chG = ONE24;
    }
  }
}

/* ---------------------------------------------------------------- the CPU's DEG timer: which slots fire now */
static uint32_t degFires(void) { /* the slots whose time falls in this sample (one at most: they are ~15 apart) */
  static int32_t slot_o[17];
  static int init;
  if (!init) {
    for (int s = 0; s < 16; s++) {
      slot_o[s] = s * P8_DEG_TICK_Q8 / 16;
    }
    slot_o[16] = P8_DEG_TICK_Q8; /* (a stop: above any phase) */
    init = 1;
  }
  const int32_t p0 = E.degPh;
  int s = E.degNx - 1;
  if (s < 0) {
    for (s = 0; slot_o[s] <= p0; s++) {
    }
  }
  E.degPh += 256;
  const int wrap = E.degPh >= P8_DEG_TICK_Q8;
  if (wrap) {
    E.degPh -= P8_DEG_TICK_Q8;
  }
  const int32_t p1 = E.degPh;
  uint32_t m = 0;
  if (wrap) { /* the slots after p0, then those up to p1 in the next tick */
    for (; s < 16; s++) {
      m |= 1u << s;
    }
    for (s = 0; slot_o[s] <= p1; s++) {
      m |= 1u << s;
    }
  } else {
    for (; slot_o[s] <= p1; s++) {
      m |= 1u << s;
    }
  }
  E.degNx = s + 1;
  return m;
}
static int degSlot(int k) { return k < 5 ? k : k + 1; } /* voice channel k -> timer slot (DEG3: slot 9) */

static int degVoice(int i, uint32_t fires, int nch) { /* a voice's CPU key events, envelope ticks, CV smoothing: its gate */
  voice_t *v = &E.voices[i];
  int firedOn = 0;
  if (v->onT >= 0 && --v->onT < 0) {
    firedOn = 1;
    v->onT = -1;
    v->held = 1;
    for (int c = 0; c < nch; c++) {
      dc_on(&v->eg[c], &E.degTab[E.p.dbl ? c : 0]);
    }
  }
  if (v->offT >= 0) {
    if (--v->offT < 0) {
      if (v->onT < 0 && !firedOn) {
        v->offT = -1;
        v->held = 0;
        for (int c = 0; c < nch; c++) {
          dc_off(&v->eg[c], &E.degTab[E.p.dbl ? c : 0]);
        }
      } else {
        v->offT = 0;
      }
    }
  }
  int live = v->held;
  for (int c = 0; c < nch; c++) {
    degch_t *g = &v->eg[c];
    if (fires >> degSlot(E.p.dbl ? i + 4 * c : i) & 1) {
      dc_tick(g, &E.degTab[E.p.dbl ? c : 0]);
    }
    dc_smooth(g);
    live |= g->U != 255 || g->lp > 3277;
  }
  v->gate = live || v->onT >= 0;
  return v->gate;
}
/* a voice with no key event due, no envelope stage counting and its CV settled at rest: degVoice() would change
 * nothing and it is silent, so a run of it is its DCOs' phases alone */
/* PARA: the chain rests too once its voices have been silent and its output under 1/4 of a 16-bit step for 0.25 s
 * (a ringing or self-oscillating filter keeps it running). -DP8_PARA_REST=0: it runs always */
#ifndef P8_PARA_REST
#define P8_PARA_REST 1
#endif
#define P8_REST_Q 128 /* Q24: 1/4 of a 16-bit step */
#ifndef P8_HELD_FAST
#define P8_HELD_FAST 1
#endif
/* a held channel's footage terms at level lv and phase ph: the edge bits, the naive part's sum per line */
static void footSums(const voice_t *v, int c, int32_t lv, uint32_t ph, uint32_t *mask, int32_t *sum) {
  const int32_t ped = m24(P8_PED, ONE24);
  const int wave = E.p.wave[c] == 1;
  uint32_t m = 0;
  for (int l = 0; l < NLINE; l++) {
    sum[l] = 0;
  }
  for (int f = 0; f < 4; f++) {
    const int32_t gf = v->g[c][f];
    if (!gf) {
      continue;
    }
    const int32_t amp = m24(gf, lv);
    const int s = v->sh[c][f] < v->smax[c] ? v->sh[c][f] : v->smax[c], line = f < 2 ? wave * 2 + f : L_REST;
    m |= 1u << (31 - s);
    sum[line] += ((ph << s) < 0x80000000u ? amp : 0) + m24(amp, ped);
  }
  *mask = m;
}
static int voiceAsleep(const voice_t *v, int nch) {
  if (v->onT >= 0 || v->offT >= 0 || v->held || v->gate || v->gTone || v->gPed) {
    return 0;
  }
  for (int c = 0; c < nch; c++) {
    const degch_t *g = &v->eg[c];
    if (g->type || g->U != 255 || g->U != g->sU || g->lp > 3277) {
      return 0;
    }
  }
  return 1;
}
static void degChain(chain_t *C, int f9) { /* a chain's DEG3 */
  int firedE3On = 0;
  if (C->e3onT >= 0 && --C->e3onT < 0) {
    firedE3On = 1;
    C->e3onT = -1;
    dc_on(&C->e3ch, &E.degTab[2]);
  }
  if (C->e3offT >= 0) {
    if (--C->e3offT < 0) {
      if (C->e3onT < 0 && !firedE3On) {
        C->e3offT = -1;
        dc_off(&C->e3ch, &E.degTab[2]);
      } else {
        C->e3offT = 0;
      }
    }
  }
  if (f9) {
    dc_tick(&C->e3ch, &E.degTab[2]);
  }
  dc_smooth(&C->e3ch);
  C->e3 = (int32_t)(((int64_t)C->e3ch.lp * 66052) >> 16); /* noise VCA: smoothed DAC / 254, Q24 */
  C->e3v = ((255 - C->e3ch.U) * 66052) >> 8;              /* VCF CV: no DAC smoothing, Q16 */
}

/* ---------------------------------------------------------------- edges */
static inline void addStep(exc_t *x, int pos, int32_t amp, uint32_t fq, int line) { /* BLEP at frac fq (Q16) past the edge */
  const int base = (int)(fq >> 10), fr = (int)(fq & 1023);
  int32_t *acc = x->acc[line];
  for (int k = -P8_BLEP_Z + 1; k < P8_BLEP_Z; k++) {
    const int u = (k + P8_BLEP_Z) * P8_BLEP_OVS + base;
    const int32_t r = P8_BLEP[u] + (((P8_BLEP[u + 1] - P8_BLEP[u]) * fr) >> 10);
    acc[(pos + P8_BLEP_Z + k) & 31] += (int32_t)(((int64_t)amp * r) >> 15);
  }
}
static inline void edge(exc_t *x, int n, int pos, int32_t s, uint32_t fq, int line, int grp, int ch, int f, int wave, int n16) {
  addStep(x, pos, s, fq, line);
  x->gStep[n][grp] += s;
  x->gQ[n][grp] += (s >> 12) * P8_DIP_W[wave][f];
  if (absi(s) > x->gMax[n][grp]) {
    x->gMax[n][grp] = absi(s);
    x->gT[n][grp] = (int32_t)fq;
    x->gCh[n][grp] = (uint8_t)ch;
    x->gN[n][grp] = (int16_t)n16;
    x->gW[n][grp] = (uint8_t)wave;
  }
  if (s > 0) {
    x->gUp[n][grp]++;
  } else {
    x->gDown[n][grp]++;
  }
}
/* sample n's group steps of both cores' voices into the chain's, as one pass over the voices in order makes them:
 * the sums add, and the largest step is the first of the largest (core 0's voices come first) */
static void mergeSteps(chain_t *C, int n) {
  const exc_t *a = &X[0][C - E.chains], *b = &X[1][C - E.chains];
  for (int g = 0; g < 2; g++) {
    C->gStep[g] = a->gStep[n][g] + b->gStep[n][g];
    C->gQ[g] = a->gQ[n][g] + b->gQ[n][g];
    C->gUp[g] = a->gUp[n][g] + b->gUp[n][g];
    C->gDown[g] = a->gDown[n][g] + b->gDown[n][g];
    const exc_t *w = b->gMax[n][g] > a->gMax[n][g] ? b : a;
    C->gStepMax[g] = w->gMax[n][g];
    if (C->gStepMax[g] > 0) {
      C->gStepT[g] = w->gT[n][g], C->gStepCh[g] = w->gCh[n][g], C->gStepN[g] = w->gN[n][g], C->gStepW[g] = w->gW[n][g];
    }
  }
}

/* large-step dips: a rising group step above ~0.36-0.40 FS dips the output ~10 mFS for ~1 ms */
static int32_t dipSum(chain_t *C) {
  int32_t x = 0;
  for (int g = 0; g < 2; g++) {
    const int32_t a = C->gQ[g], lo = P8_DIP_TH[g][C->gStepCh[g]] - P8_DIP_THW;
    if (C->gStep[g] > 0 && a > lo && C->gDown[g] == 0 && C->gUp[g] >= (C->gStepW[g] ? 1 : 3)) {
      int32_t u = a - lo >= 2 * P8_DIP_THW ? ONE16 : ((a - lo) << 8) / ((2 * P8_DIP_THW) >> 8);
      int32_t w = m16(m16(u, u), 3 * ONE16 - 2 * u); /* smoothstep, Q16 */
      if (C->ndip == NDIP) {
        for (int i = 1; i < NDIP; i++) {
          C->dips[i - 1] = C->dips[i];
        }
        C->ndip--;
      }
      dip_t *d = &C->dips[C->ndip++];
      d->amp = m16(P8_DIPAMP[C->gStepN[g]], w);
      d->ts = P8_DIPTS[C->gStepN[g]];
      d->t = -(int32_t)(((int64_t)(P8_BLEP_Z * ONE16 - C->gStepT[g]) * P8_DIP_STEP) >> 16) + P8_DIP_LAG;
      if (d->t > 0) {
        d->t = 0;
      }
    }
  }
  int n = 0;
  for (int i = 0; i < C->ndip; i++) {
    dip_t *d = &C->dips[i];
    d->t += P8_DIP_STEP;
    const int idx = d->t >> 8;
    if (idx >= P8_DIP_N - 1) {
      continue; /* done: dropped */
    }
    if (d->t >= 0) {
      const int fr = d->t & 255;
      int32_t ts = idx >= P8_DIP_TZ ? d->ts : idx == P8_DIP_TZ - 1 ? 4096 + (((d->ts - 4096) * fr) >> 8)
                                                                   : 4096;
      int32_t k = P8_DIPK[idx] + (((P8_DIPK[idx + 1] - P8_DIPK[idx]) * fr) >> 8); /* Q14 */
      x += (int32_t)(((int64_t)d->amp * ts * k) >> 26);
    }
    C->dips[n++] = *d;
  }
  C->ndip = n;
  return x;
}

/* ---------------------------------------------------------------- VCF: NJM2069, four OTA-C stages, resonance
 * feedback, bounded current law I ~ d / sqrt(1 + (drive d)^2), zero-delay feedback solved twice */
static int32_t vcf(chain_t *C, int32_t x) {
  C->cutCur += m30(C->cutTgt - C->cutCur, P8_A_CUT);
  C->kCur += m30(E.resonanceTarget - C->kCur, P8_A_CUT);
  const int32_t k = C->kCur > 0 ? C->kCur : 0;
  int32_t cut = C->cutCur, feedback = k;
  { /* same-session 96 kHz sweep: a small shift and feedback reduction near cutoff 72 at high resonance */
    const int32_t off = (cut - 72 * ONE16) >> 3;
    if (off > -ONE16 && off < ONE16) {
      const int32_t window = ONE16 - m16(off, off);
      const int32_t amount = m16(m16(window, k >> 8), 21962); /* / 2.984 */
      const int32_t corr = m16(amount, amount);
      feedback = k - m16(k, m16(corr, 371));
      cut -= m16(corr, 5853); /* fc x (1 - 0.00485 corr) as cutoff steps */
    }
  }
  int32_t ci = (cut >> 13) - P8_CUT_LO * 8, cf = (cut >> 5) & 255;
  if (ci < 0) {
    ci = 0, cf = 0;
  } else if (ci >= P8_CUT_N - 1) {
    ci = P8_CUT_N - 1, cf = 0;
  }
  const int32_t G = P8_VCFG[ci] + (int32_t)(((int64_t)(P8_VCFG[ci + 1] - P8_VCFG[ci]) * cf) >> 8);
  const int32_t gain = P8_VCFGAIN[ci] + (((P8_VCFGAIN[ci + 1] - P8_VCFGAIN[ci]) * cf) >> 8);
  const int32_t G16 = G >> 14, one_G16 = ONE16 - G16;
#if P8_VCF_ONEPASS /* one solve a sample, with the stages' current-limited gains from the last sample */
  int32_t *vs = C->vs, *co = C->co, output;
  if (!co[0]) {
    co[0] = co[1] = co[2] = co[3] = G;
  }
  {
    int64_t stateSum = 0;
    int32_t cascade = ONE30;
    for (int i = 3; i >= 0; --i) {
      stateSum += (int64_t)m30(cascade, ONE30 - co[i]) * vs[i];
      cascade = m30(cascade, co[i]);
    }
    const int32_t num = (int32_t)(((int64_t)cascade * x + stateSum) >> 30);
    const uint32_t den = (uint32_t)ONE16 + (uint32_t)(((int64_t)feedback * cascade) >> 38);
    const uint32_t rec = 0xFFFFFFFFu / den;
    const int32_t last = (int32_t)(((int64_t)num * rec) >> 16);
    output = x - m24(feedback, last);
    for (int i = 0; i < 4; ++i) {
      const int32_t change = m30(output - vs[i], co[i]);
      const int32_t voltage = vs[i] + change;
      const int32_t d = m16(output - voltage, P8_OTA_DRIVE);
      int32_t comp;
      const int32_t ad = absi(d);
      if (ad >= 8 * ONE24) {
        comp = ad >> 8;
      } else {
        const int32_t y = m24(d, d) >> 14;
        const int yi = y >> 8, yf = y & 255;
        comp = P8_SQRT1P[yi] + (((P8_SQRT1P[yi + 1] - P8_SQRT1P[yi]) * yf) >> 8);
      }
      const uint32_t dn = (uint32_t)G16 + (uint32_t)(((int64_t)one_G16 * comp) >> 16);
      co[i] = (int32_t)(((uint32_t)G16 << 15) / (dn ? dn : 1)) << 15;
      vs[i] = sat(voltage + change, 64 * ONE24);
      output = voltage;
    }
  }
#else
  int32_t *vs = C->vs, co[4] = {G, G, G, G}, output = 0;
  if (C->lG != G || C->lF != feedback) { /* the first pass's weights: the same while G and the feedback hold */
    int32_t cascade = ONE30;
    for (int i = 3; i >= 0; --i) {
      C->lW[i] = m30(cascade, ONE30 - G);
      cascade = m30(cascade, G);
    }
    C->lCas = cascade;
    C->lRec = 0xFFFFFFFFu / ((uint32_t)ONE16 + (uint32_t)(((int64_t)feedback * cascade) >> 38));
    C->lG = G, C->lF = feedback;
  }
  for (int pass = 0; pass < 2; ++pass) {
    int64_t stateSum = 0;
    int32_t cascade;
    uint32_t rec;
    if (pass == 0) {
      for (int i = 3; i >= 0; --i) {
        stateSum += (int64_t)C->lW[i] * vs[i];
      }
      cascade = C->lCas, rec = C->lRec;
    } else {
      cascade = ONE30;
      for (int i = 3; i >= 0; --i) {
        stateSum += (int64_t)m30(cascade, ONE30 - co[i]) * vs[i];
        cascade = m30(cascade, co[i]);
      }
      rec = 0xFFFFFFFFu / ((uint32_t)ONE16 + (uint32_t)(((int64_t)feedback * cascade) >> 38)); /* Q16 (den 1..4) */
    }
    const int32_t num = (int32_t)(((int64_t)cascade * x + stateSum) >> 30);
    const int32_t last = (int32_t)(((int64_t)num * rec) >> 16);
    output = x - m24(feedback, last);
    for (int i = 0; i < 4; ++i) {
      const int32_t change = m30(output - vs[i], co[i]);
      const int32_t voltage = vs[i] + change;
      if (pass == 0) {
        const int32_t d = m16(output - voltage, P8_OTA_DRIVE); /* Q24 */
        int32_t comp;                                          /* sqrt(1 + d^2), Q16 */
        const int32_t ad = absi(d);
        if (ad >= 8 * ONE24) {
          comp = ad >> 8;
        } else {
          const int32_t y = m24(d, d) >> 14; /* y = d^2 in 1/1024: table step 1/4 */
          const int yi = y >> 8, yf = y & 255;
          comp = P8_SQRT1P[yi] + (((P8_SQRT1P[yi + 1] - P8_SQRT1P[yi]) * yf) >> 8);
        }
        const uint32_t dn = (uint32_t)G16 + (uint32_t)(((int64_t)one_G16 * comp) >> 16);
        co[i] = (int32_t)(((uint32_t)G16 << 15) / (dn ? dn : 1)) << 15;
      } else {
        vs[i] = sat(voltage + change, 64 * ONE24);
      }
      output = voltage;
    }
  }
#endif
  return m24(output, gain);
}

/* ---------------------------------------------------------------- chorus: one BBD line, compander */
static void chorusTick(int32_t *y, int32_t yR, int32_t *outR) {
  const int n = 512;
  const int32_t ym = E.stereo ? (*y >> 1) + (yR >> 1) : *y;
  E.chBuf[E.chPos] = bq1_tick(&E.chLp3, P8_CHLP3, bq1_tick(&E.chLp2, P8_CHLP2, bq_tick(&E.chLp1, P8_CHLP1, bq_tick(&E.chHp, P8_CHHP, ym))));
  E.chPh += P8_CH_INC;
  const int32_t p = (int32_t)(E.chPh >> 8);
  const int32_t tri = p < ONE24 / 4 ? 4 * p : p < 3 * (ONE24 / 4) ? 2 * ONE24 - 4 * p
                                                                  : 4 * p - 4 * ONE24;
  const int32_t d = P8_CH_DLY + m24(P8_CH_DEPTH, tri); /* samples Q16 */
  int32_t rp = (E.chPos << 16) - d;
  if (rp < 0) {
    rp += n << 16;
  }
  const int i0 = rp >> 16;
  const int32_t fr = (rp & 0xFFFF) << 8; /* Q24 */
  const int32_t ym1 = E.chBuf[(i0 - 1 + n) & (n - 1)], y0 = E.chBuf[i0 & (n - 1)], y1 = E.chBuf[(i0 + 1) & (n - 1)], y2 = E.chBuf[(i0 + 2) & (n - 1)];
  /* cubic interpolation */
  int32_t t3 = m24(fr, 3 * (y0 - y1) + y2 - ym1);
  int32_t t2 = m24(fr, 2 * ym1 - 5 * y0 + 4 * y1 - y2 + t3);
  int32_t wet = y0 + (m24(fr, y1 - ym1 + t2) >> 1);
  E.chPos = (E.chPos + 1) & (n - 1);
  {
    const int32_t a = absi(ym);
    E.chEnv += m30(a - E.chEnv, a > E.chEnv ? P8_CH_ATT : P8_CH_REL);
  }
  wet = m24(m24(m24(wet, P8_CH_WET), E.chG), E.chMix >> 6);
  *outR = yR + m24(P8_CH_R, wet);
  *y += wet;
}

/* ---------------------------------------------------------------- one block */
#if P8_PROF
uint32_t p8_prof[P8_PR_N];
#define PROF_T(t) const uint32_t t = ticks()
#define PROF_ADD(k, a, b) p8_prof[k] += (b) - (a)
#else
#define PROF_T(t)
#define PROF_ADD(k, a, b)
#endif
/* ---------------------------------------------------------------- render, on one core or two
 * A block goes in runs of up to P8_CR samples, from one control() to the next. In each run, first the voices (their
 * DEGs and DCO edges, into the excitation: two cores, half the voices each), then on core 0 the chains' DEG3s,
 * rests and noise in their order (one random sequence, as before), then the chains (two cores, half the chains
 * each), then on core 0 the mix and the chorus. The same arithmetic as one pass a sample: the same output */
static struct {
  int len, apos, nch, pv, v1, c1; /* this run: samples, E.apos at its start, DCO channels, MG per voice, splits */
  int ctl;                        /* control() ran at its start: the voices' and chains' parts are to do */
  uint32_t fires[P8_CR];
  uint32_t snd[2];                     /* each core's voices' gates */
  uint8_t aud[2][P8_CR];               /* the chains a core's voices sounded in, a sample */
  uint8_t run[P8_CR];                  /* the chains that run (not at rest), a sample */
  int32_t nz[P8_CR][8];                /* the noise, a sample and chain */
  int32_t e3[P8_CR][8], e3v[P8_CR][8]; /* each chain's DEG3, a sample (run with the voices, core by chain) */
  int32_t xs[8][P8_CR];                /* each chain's output */
  int32_t lineQ[2];
  int32_t *fxL, *fxR; /* core 1, first in its chains: the effects of the run before (0: none) */
  int fxN;
  uint32_t fxT, cT; /* ticks: the effects, core 0's chains */
  int32_t cf, cc;   /* smoothed ticks a run: the effects, a chain (the split only: the sound does not depend on it) */
#if P8_PROF
  uint32_t vcfT;
#endif
} RN;
uint32_t p8_fx_ticks; /* the effects' time this block (p8_render_fx) */

static int32_t degLv(const voice_t *v, int c) { /* the channel's level: DEG (with the held leak), DCO level, unison */
  int32_t ea = deg_amp(v->eg[c].lp);
  if (v->held && ea < P8_DEG_LEAK) {
    ea = P8_DEG_LEAK;
  }
  return m24(m24(E.lvCur[c], v->ug), ea);
}
static void runVoices(uint32_t k) { /* core k's voices, the whole run */
  const int i0 = k ? RN.v1 : 0, i1 = k ? E.nv : RN.v1, nch = RN.nch;
  uint32_t snd = 0, awake = 0;
  if (RN.ctl) { /* control()'s parts for this core's voices and chains */
    for (int i = i0; i < i1; i++) {
      controlVoice(i);
    }
    for (int j = k ? RN.c1 : 0; j < (k ? E.nChains : RN.c1); j++) {
      E.chains[j].cutTgt = cutTarget(j);
    }
  }
  for (int i = i0; i < i1; i++) {
    voice_t *v = &E.voices[i];
    if (voiceAsleep(v, nch)) {
      for (int c = 0; c < nch && v->key >= 0; c++) {
        v->ph[c] += v->inc[c] * (uint32_t)RN.len;
      }
    } else {
      awake |= 1u << i;
    }
  }
  /* sounding voices (gate and pedestal open, no key event due): footage f has an edge in a sample exactly when bit
   * 31 - shift of the phase flips, and between edges the naive part is per-line sums that change only with the level
   * (integer sums: the same, added in another order) */
  uint32_t fmask[8][2];
  int32_t fsum[8][2][NLINE], flv[8][2];
  uint8_t fok[8][2] = {{0}}, fdirty[8][2]; /* fok 2: the envelope settled for the run (its level holds) */
  for (int i = i0; i < i1; i++) {
    const voice_t *v = &E.voices[i];
    if (!P8_HELD_FAST || !(awake >> i & 1) || v->key < 0 || !v->gate || v->onT >= 0 || v->offT >= 0) {
      continue;
    }
    for (int c = 0; c < nch; c++) {
      const degch_t *g = &v->eg[c];
      fok[i][c] = !g->type && g->U == g->sU ? 2 : 1, flv[i][c] = INT32_MIN, fdirty[i][c] = 1; /* (sums on the first sample) */
    }
  }
  for (int n = 0; n < RN.len; n++) {
    const int pos = (RN.apos + n) & 31;
    uint32_t aud = 0;
    for (int j = 0; j < E.nChains; j++) {
      exc_t *x = &X[k][j];
      x->gQ[n][0] = x->gQ[n][1] = x->gStep[n][0] = x->gStep[n][1] = x->gMax[n][0] = x->gMax[n][1] = 0;
      x->gUp[n][0] = x->gUp[n][1] = x->gDown[n][0] = x->gDown[n][1] = 0;
    }
#if P8_PROF >= 2
    const uint32_t td0 = k ? 0 : ticks();
#endif
    for (int i = i0; i < i1; i++) {
      if (!(awake >> i & 1)) {
        continue;
      }
      if (degVoice(i, RN.fires[n], nch)) {
        snd |= 1u << i;
      } else {
        snd &= ~(1u << i);
      }
    }
#if P8_PROF >= 2
    if (!k) {
      p8_prof[P8_PR_DEG] += ticks() - td0;
    }
#endif
    for (int i = i0; i < i1; i++) {
      voice_t *v = &E.voices[i];
      if (v->key < 0 || !(awake >> i & 1)) {
        continue;
      }
      const int ci = chainOf(i);
      exc_t *x = &X[k][ci];
      const int32_t pedBefore = v->gPed;
      if (v->gate) {
        v->gTone = v->gPed = ONE24;
      } else if (v->gTone | v->gPed) {
        v->gTone = m30(v->gTone, P8_A_OFF);
        v->gPed = m30(v->gPed, P8_A_OFF);
      }
      const int audible = v->gTone > 0 || v->gPed > 0;
      if (audible) {
        aud |= 1u << ci;
      }
      for (int c = 0; c < nch; c++) {
        const uint32_t ph0 = v->ph[c], inc = v->inc[c];
        v->ph[c] = ph0 + inc;
        if (!audible) {
          continue;
        }
        if (fok[i][c] && (v->gTone != ONE24 || pedBefore != ONE24)) { /* (the gate shut, or opened: the full pass) */
          fok[i][c] = 0;
        }
        if (fok[i][c]) {
          if (fok[i][c] == 1 || fdirty[i][c]) {
            const int32_t lv = degLv(v, c);
            if (lv != flv[i][c] || fdirty[i][c]) {
              flv[i][c] = lv, fdirty[i][c] = 0;
              footSums(v, c, lv, ph0 + inc, &fmask[i][c], fsum[i][c]);
            }
          }
          if (!((ph0 ^ (ph0 + inc)) & fmask[i][c])) { /* no edge: the naive part alone */
            int32_t *const a = &x->acc[0][(pos + P8_BLEP_Z) & 31];
            for (int l = 0; l < NLINE; l++) {
              a[l * 32] += fsum[i][c][l];
            }
            continue;
          }
          fdirty[i][c] = 1; /* (an edge: this sample the full pass below, new sums the next) */
        }
        const int32_t lv = degLv(v, c);
        const int32_t pedDelta = v->gPed - pedBefore;
        const int32_t ped = m24(P8_PED, v->gPed), pedOn = pedDelta > 1677 ? m24(P8_PED, pedDelta) : 0;
        const int wave = E.p.wave[c] == 1, grp = E.p.dbl ? c : (v->idx < 4 ? 0 : 1), toneOn = v->gTone == ONE24;
        for (int f = 0; f < 4; f++) {
          const int32_t gf = v->g[c][f];
          if (!gf) {
            continue;
          }
          const int32_t amp = m24(gf, lv), se = toneOn ? amp : m24(amp, v->gTone); /* (x 1.0: the same) */
          const int s = v->sh[c][f] < v->smax[c] ? v->sh[c][f] : v->smax[c], line = f < 2 ? wave * 2 + f : L_REST;
          const uint32_t a0 = ph0 << s, ai = inc << s, a1 = a0 + ai;
          const uint32_t d = inc >> v->ksh[c];
          if (a1 < a0) { /* rising: the footage counter wraps */
            uint32_t fq = ((a1 >> (v->ksh[c] + s)) << 16) / d;
            edge(x, n, pos, se, fq > 65535 ? 65535 : fq, line, grp, v->idx & 3, f, wave, v->n16[c]);
          }
          const uint32_t b0 = a0 ^ 0x80000000u, b1 = b0 + ai;
          if (b1 < b0) { /* falling: half way */
            uint32_t fq = ((b1 >> (v->ksh[c] + s)) << 16) / d;
            edge(x, n, pos, -se, fq > 65535 ? 65535 : fq, line, grp, v->idx & 3, f, wave, v->n16[c]);
          }
          /* the naive part, Z on (an audible voice: its chain runs this sample) */
          x->acc[line][(pos + P8_BLEP_Z) & 31] += (a1 < 0x80000000u ? se : 0) + m24(amp, ped);
          if (pedDelta > 1677) { /* pedestal switch-on edge */
            addStep(x, pos, m24(amp, pedOn), 0, line);
          }
        }
      }
    }
    RN.aud[k][n] = (uint8_t)aud;
    const int f9 = RN.fires[n] >> 9 & 1;
    for (int j = k ? RN.c1 : 0; j < (k ? E.nChains : RN.c1); j++) { /* the DEG3s of the chains this core runs */
      chain_t *C = &E.chains[j];
      degChain(C, f9);
      RN.e3[n][j] = C->e3, RN.e3v[n][j] = C->e3v;
    }
  }
  RN.snd[k] = snd;
}

static void runChains(uint32_t k) { /* core k's chains, the whole run */
  const int j0 = k ? RN.c1 : 0, j1 = k ? E.nChains : RN.c1;
  const uint32_t t0 = ticks();
  if (k && RN.fxL) {
    p8fx_process(RN.fxL, RN.fxR, RN.fxN);
    RN.fxT = ticks() - t0;
  }
  for (int j = j0; j < j1; j++) {
    chain_t *C = &E.chains[j];
    exc_t *xa = &X[0][j], *xb = &X[1][j];
    const int32_t chainAmp = RN.pv ? E.vAmp[j] : E.ampMod;
    for (int n = 0; n < RN.len; n++) {
      if (!(RN.run[n] >> j & 1)) {
        RN.xs[j][n] = 0;
        continue;
      }
      const int pos = (RN.apos + n) & 31;
#if P8_PROF >= 2
      const uint32_t tl0 = k ? 0 : ticks();
#endif
      int32_t x = 0;
      for (int l = 0; l < NLINE; l++) { /* footage lines: naive part delayed by Z + residuals, own HP */
        const int32_t xf = xa->acc[l][pos] + xb->acc[l][pos];
        xa->acc[l][pos] = xb->acc[l][pos] = 0;
        if (l < L_REST) {
          if (!xf && !C->footHp[l].x1 && !C->footHp[l].y1) {
            continue; /* a line at rest (the other wave's): out 0, its state as it is */
          }
          const int32_t yf = bq1_tick(&C->footHp[l], P8_FOOTHP[l], xf);
          x += yf + m24(RN.lineQ[l >> 1], m24(yf, yf));
        } else {
          x += xf;
        }
      }
      x += m24(P8_CUBIC, m24(m24(x, x), x));
#if P8_PROF >= 2
      const uint32_t tl1 = k ? 0 : ticks();
      if (!k) {
        p8_prof[P8_PR_LINES] += tl1 - tl0;
      }
#endif
      x += RN.nz[n][j];
      x = bq_tick(&C->sec[0], P8_HP2, x);
      x = bq1_tick(&C->sec[1], P8_HP1, x);
      mergeSteps(C, n);
      x += dipSum(C); /* dips (fitted at cutoff 99) go through the VCF too */
      /* MG1 tremolo after AC coupling: the unipolar DCO / pedestal DC is not modulated */
      if (chainAmp != ONE24) {
        x = m24(x, chainAmp);
      }
#if P8_PROF
      const uint32_t tf0 = k ? 0 : ticks();
#endif
#if P8_PROF >= 2
      if (!k) {
        p8_prof[P8_PR_HP] += tf0 - tl1;
      }
#endif
      x = bq_tick(&C->rlp, P8_RLP, vcf(C, x));
      if ((uint32_t)(x + P8_REST_Q) > 2u * P8_REST_Q) {
        C->loud = 1;
      }
#if P8_PROF
      if (!k) {
        RN.vcfT += ticks() - tf0;
      }
#endif
      RN.xs[j][n] = x;
    }
  }
  if (!k) {
    RN.cT = ticks() - t0;
  }
}

#if defined(FOMA_SECOND_CORE) && FOMA_SECOND_CORE
static int twoCores(void (*fn)(uint32_t)) { /* fn(1) on the second core while this one does fn(0) */
  if (!core2_run(fn, 1)) {
    return 0;
  }
  fn(0);
  if (core2_wait() < 0) {
    fn(1); /* (it stopped for good: a misread, a fault) */
  }
  return 1;
}
#else
static int twoCores(void (*fn)(uint32_t)) {
  (void)fn;
  return 0;
}
#endif
static void both(void (*fn)(uint32_t), int split) { /* split: core 1 has work */
  if (!split || !twoCores(fn)) {
    fn(0), fn(1);
  }
}

static void render(int32_t *L, int32_t *R, int frames, int fx) {
  RN.fxL = 0;
  p8_fx_ticks = 0;
  RN.nch = E.p.dbl ? 2 : 1;
  RN.pv = mgPerVoice();
#if P8_PROF
  for (int k = 0; k < P8_PR_N; k++) {
    p8_prof[k] = 0;
  }
  RN.vcfT = 0;
#endif
  const int rests = E.vc.type && E.nChains > 1, paraRest = P8_PARA_REST && !E.vc.type;
  for (int j = 0; paraRest && j < E.nChains; j++) {
    chain_t *C = &E.chains[j];
    C->idle = C->loud ? 0 : C->idle, C->loud = 0;
  }
  for (int n0 = 0; n0 < frames;) {
    PROF_T(tv);
    RN.ctl = (E.nInt & (P8_CR - 1)) == 0;
    if (RN.ctl) {
      control();
    }
    PROF_T(tk);
    PROF_ADD(P8_PR_CTRL, tv, tk);
    const int len = (int)(P8_CR - (E.nInt & (P8_CR - 1))) < frames - n0 ? (int)(P8_CR - (E.nInt & (P8_CR - 1))) : frames - n0;
    E.nInt += (uint32_t)len;
    RN.len = len, RN.apos = E.apos;
    RN.lineQ[0] = m16(P8_LINEQ[0], E.lvScale), RN.lineQ[1] = m16(P8_LINEQ[1], E.lvScale);
    for (int n = 0; n < len; n++) {
      RN.fires[n] = degFires();
    }
    /* the voices: core 1 the upper half (voices only write their own state and their core's excitation) */
    RN.v1 = E.nv / 2;
    RN.c1 = (E.nChains + 1) / 2;
    both(runVoices, RN.v1 < E.nv);
    E.sounding = RN.snd[0] | RN.snd[1];
    PROF_T(tc);
    PROF_ADD(P8_PR_VOICE, tv, tc);
    /* the chains' rests and noise, in the order of one pass a sample */
    const int32_t nsc = E.vc.type ? (E.vc.mode == 2 ? P8_RSQRT[uniN()] : ONE24) : P8_RSQRT[E.nChains];
    const int32_t noiseA = m24(nsc, P8_NOISE_A), noiseLv = E.p.noiseLv * ONE24 / 15;
#if P8_PROF >= 2
    const uint32_t tp0 = ticks();
#endif
    for (int n = 0; n < len; n++) {
      const uint32_t aud = RN.aud[0][n] | RN.aud[1][n];
      uint32_t run = 0;
      for (int j = 0; j < E.nChains; j++) {
        chain_t *C = &E.chains[j];
        C->e3 = RN.e3[n][j], C->e3v = RN.e3v[n][j]; /* (as of this sample: a rest reads them) */
        RN.nz[n][j] = 0;
        if (aud >> j & 1 || (paraRest && E.p.noiseLv > 0 && C->e3 > 0)) { /* (PARA: noise into it, under DEG3) */
          C->idle = 0;
        }
        if (rests || paraRest) { /* a chain silent for 0.25 s rests (its tails are long gone; PARA: and under P8_REST_Q) */
          if (C->idle > 11025) {
            continue;
          }
          if (++C->idle > 11025) {
            clear_chain_state(j);
            continue;
          }
        }
        run |= 1u << j;
        if (E.p.noiseLv > 0 && C->e3 > 0) {
          RN.nz[n][j] = m24(m24(noiseA, m24(C->e3, noiseLv)), gauss24());
        }
      }
      RN.run[n] = (uint8_t)run;
    }
#if P8_PROF >= 2
    p8_prof[P8_PR_PRE] += ticks() - tp0;
#endif
    /* the chains: core 1 the upper ones, and the effects of the run before; core 0 enough chains to match */
    int nrun = 0;
    uint32_t any = 0;
    for (int n = 0; n < len; n++) {
      any |= RN.run[n];
    }
    for (int j = 0; j < E.nChains; j++) {
      nrun += any >> j & 1;
    }
    int k1 = nrun / 2;
    if (RN.fxL && RN.cc > 0) {
      k1 = (int)(((int64_t)nrun * RN.cc - RN.cf + RN.cc) / (2 * RN.cc)); /* (rounded) */
      k1 = k1 < 0 ? 0 : k1 > nrun ? nrun
                                  : k1;
    }
    int c0 = nrun - k1;
    RN.c1 = 0;
    while (RN.c1 < E.nChains && c0 > 0) {
      c0 -= any >> RN.c1++ & 1;
    }
    both(runChains, RN.c1 < E.nChains || RN.fxL);
    if (RN.fxL) {
      p8_fx_ticks += RN.fxT;
      RN.cf += ((int32_t)RN.fxT - RN.cf) >> 3;
    }
    if (nrun - k1 > 0) {
      RN.cc += ((int32_t)(RN.cT / (uint32_t)(nrun - k1)) - RN.cc) >> 3;
    }
    PROF_T(th);
    for (int n = 0; n < len; n++) {
      int32_t sL = 0, sR = 0;
      for (int j = 0; j < E.nChains; j++) {
        if (RN.run[n] >> j & 1) {
          const chain_t *C = &E.chains[j];
          sL += m24(C->gl, RN.xs[j][n]);
          sR += m24(C->gr, RN.xs[j][n]);
        }
      }
      if (!E.stereo) {
        sR = sL;
      }
      E.chMix += m30((E.p.chorus ? ONE30 : 0) - E.chMix, P8_CH_ATT);
      if (E.chMix > 1074) {
        E.chActive = 1;
        chorusTick(&sL, sR, &sR);
      } else {
        E.chMix = 0;
        if (E.chActive) {
          E.chActive = 0;
          for (int i = 0; i < 512; i++) {
            E.chBuf[i] = 0;
          }
          E.chPos = 0, E.chEnv = 0;
          bq_clear(&E.chHp), bq_clear(&E.chLp1), bq_clear(&E.chLp2), bq_clear(&E.chLp3);
        }
      }
      L[n0 + n] = sL;
      R[n0 + n] = sR;
    }
    if (fx) {
      RN.fxL = L + n0, RN.fxR = R + n0, RN.fxN = len;
    }
    E.apos = (E.apos + len) & 31;
    n0 += len;
    PROF_T(te);
    PROF_ADD(P8_PR_CHAIN, tc, th);
    PROF_ADD(P8_PR_CHORUS, th, te);
  }
#if P8_PROF
  p8_prof[P8_PR_CHAIN] -= RN.vcfT;
  p8_prof[P8_PR_VCF] = RN.vcfT;
#endif
  if (RN.fxL) { /* the last run's effects */
    const uint32_t t = ticks();
    p8fx_process(RN.fxL, RN.fxR, RN.fxN);
    p8_fx_ticks += ticks() - t;
    RN.fxL = 0;
  }
}
void p8_render(int32_t *L, int32_t *R, int frames) { render(L, R, frames, 0); }
/* p8_render, then p8fx_process(L, R, frames): the same output, each run's effects alongside the next run's chains */
void p8_render_fx(int32_t *L, int32_t *R, int frames) { render(L, R, frames, 1); }

uint32_t p8_voices_sounding(void) { return E.sounding; }
int p8_voice_key(int i) { return E.voices[i & 7].key; }

void p8_init(uint32_t seed) {
  rng = seed ? seed : 1;
  for (int i = 0; i < 8; i++) {
    voice_t *v = &E.voices[i];
    v->idx = i, v->key = -1, v->ckey = -2;
    v->ph[0] = v->ph[1] = urand32();
    v->ug = ONE24;
    v->eg[0] = v->eg[1] = DEGCH0;
    v->onT = v->offT = -1;
  }
  for (int j = 0; j < 8; j++) {
    E.chains[j].lastKey = 60;
    E.chains[j].e3ch = DEGCH0;
    E.chains[j].e3onT = E.chains[j].e3offT = -1;
  }
  E.tempo = 12000;
  E.ver = 1;
  E.nv = 8;
  E.nChains = 1;
  E.ampMod = ONE24;
  E.chG = ONE24;
  for (int i = 0; i < 8; i++) {
    E.vAmp[i] = ONE24;
  }
  E.mg1.g = E.mg2.g = ONE24;
  E.vc.unin = 8, E.vc.udet = 3, E.vc.uwid = 5, E.vc.mg1freq = 6;
  p8_prog_t p = {0};
  p.cutoff = 99, p.egTrig = 1;
  for (int e = 0; e < 3; e++) {
    const int8_t d[6] = {0, 31, 31, 31, 31, 0};
    for (int k = 0; k < 6; k++) {
      p.deg[e][k] = d[k];
    }
  }
  p.oct[0] = p.oct[1] = 1, p.level[0] = p.level[1] = 31, p.feet[0][1] = p.feet[1][1] = 1;
  E.p = p;
  for (int e = 0; e < 3; ++e) {
    E.degTab[e] = deg_tab(E.p.deg[e]);
  }
  E.resonanceTarget = P8_VCFK[0];
  layout();
  p8_set_a4(4400);
  p8_set_prog(&p, 1, 1);
  clear_signal_state();
}

/* ---------------------------------------------------------------- a patch's values -> Prog, VoiceCfg */
void p8_patch_prog(const p8_patch_t *pt, p8_prog_t *p, p8_vcfg_t *vc) {
  const int8_t *v = pt->v;
  p->cutoff = v[P8_P_CUTOFF], p->res = v[P8_P_RES], p->chorus = v[P8_P_CHORUS];
  for (int c = 0; c < 2; c++) {
    const int b = c ? P8_P_DCO2_OCT : P8_P_DCO1_OCT;
    p->oct[c] = v[b], p->wave[c] = v[b + 1];
    for (int f = 0; f < 4; f++) {
      p->feet[c][f] = v[b + 2 + f];
    }
    p->level[c] = v[b + 6];
  }
  p->dbl = v[P8_P_DOUBLE], p->interval = v[P8_P_INTERVAL], p->detune = v[P8_P_DETUNE], p->noiseLv = v[P8_P_NOISE];
  p->kbd = v[P8_P_KBD], p->egPol = v[P8_P_EG_POL], p->egInt = v[P8_P_EG_INT], p->egTrig = v[P8_P_EG_TRIG];
  p->mgFreq = v[P8_P_MG_FREQ], p->mgDelay = v[P8_P_MG_DELAY], p->mgDco = v[P8_P_MG_DCO], p->mgVcf = v[P8_P_MG_VCF];
  for (int e = 0; e < 3; e++) {
    for (int k = 0; k < 6; k++) {
      p->deg[e][k] = v[P8_P_DEG1 + 6 * e + k];
    }
  }
  vc->mode = v[P8_P_V_MODE], vc->type = v[P8_P_V_VCF], vc->spread = v[P8_P_V_SPREAD], vc->drift = v[P8_P_V_DRIFT];
  vc->porta = v[P8_P_V_PORTA], vc->unin = v[P8_P_V_UNIN], vc->udet = v[P8_P_V_UDET], vc->uwid = v[P8_P_V_UWID];
  vc->mgsync = v[P8_P_V_MGSYNC], vc->mg2wave = 0, vc->mg1sync = v[P8_P_V_MG1SYNC], vc->mg1wave = v[P8_P_V_MG1WAVE];
  vc->mg1freq = v[P8_P_V_MG1FREQ], vc->mg1delay = v[P8_P_V_MG1DELAY], vc->mg1dco1 = v[P8_P_V_MG1DCO1];
  vc->mg1dco2 = v[P8_P_V_MG1DCO2], vc->mg1vcf = v[P8_P_V_MG1VCF], vc->mg1amp = v[P8_P_V_MG1AMP];
}
