/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 mtzvfilm (PRO8 / PARA/POLY-800EX delay and reverb); fixed-point port for the FM-1.
 *
 * engine/p800_fx.h of PARA/POLY-800: a stereo delay (tape, BBD, digital) and a reverb (plate, hall, cloud: Dattorro's
 * figure-of-eight tank, J. Dattorro, "Effect Design Part 1", JAES 1997, with a high-pass in the tank and a shimmer).
 * For the FM-1's memory both run at half rate (22.05 kHz) on 16-bit lines, and the delay reaches 1 s (the original
 * 2 s; no factory sound goes past 0.72 s). Taps read with linear interpolation (the original: cubic). */
#include "fm1.h"
#include "p800.h"
#include "p800_tables.h"

#define ONE24 (1 << 24)
#define ONE30 (1 << 30)

static inline int32_t m30(int32_t a, int32_t b) { return (int32_t)(((int64_t)a * b) >> 30); }
static inline int32_t m24(int32_t a, int32_t b) { return (int32_t)(((int64_t)a * b) >> 24); }
static inline int32_t m16(int32_t a, int32_t b) { return (int32_t)(((int64_t)a * b) >> 16); }
static inline int clampi(int x, int lo, int hi) { return x < lo ? lo : x > hi ? hi
                                                                              : x; }
static inline int32_t sin24(uint32_t ph) { return sine(ph) << 9; }

/* ---------------------------------------------------------------- lines: 16-bit, Q14 (+-2 full scale) */
typedef struct {
  int16_t *b;
  int n, w, filled;
} line_t;

static void line_init(line_t *l, int16_t **pool, int n) {
  l->b = *pool;
  l->n = n;
  *pool += n;
  l->w = l->filled = 0;
}
static void line_clear(line_t *l) { l->w = l->filled = 0; }
static inline void line_push(line_t *l, int32_t x) { /* x Q24 */
  int32_t s = x >> 10;
  l->b[l->w] = (int16_t)(s > 32767 ? 32767 : s < -32768 ? -32768
                                                        : s);
  if (++l->w == l->n) {
    l->w = 0;
  }
  if (l->filled < l->n) {
    l->filled++;
  }
}
static inline int32_t line_read(const line_t *l, int i) { /* i: index (may be < 0) */
  if (i < 0) {
    i += l->n;
  }
  int dist = l->w - i - 1;
  if (dist < 0) {
    dist += l->n;
  }
  return dist + 1 <= l->filled ? (int32_t)l->b[i] << 10 : 0;
}
static inline int32_t line_at(const line_t *l, int i) {                /* i in [0, n) */
  return l->filled == l->n ? (int32_t)l->b[i] << 10 : line_read(l, i); /* (full: every distance holds a sample) */
}
static inline int32_t line_tap(const line_t *l, int32_t d) { /* d samples back, Q8 (>= 2) */
  d = clampi(d, 2 << 8, (l->n - 3) << 8);
  int32_t p = (l->w << 8) - d;
  if (p < 0) {
    p += l->n << 8;
  }
  const int i = p >> 8, f = p & 255;
  const int32_t y1 = line_at(l, i), y2 = line_at(l, i + 1 == l->n ? 0 : i + 1);
  return y1 + (int32_t)(((int64_t)(y2 - y1) * f) >> 8);
}

/* ---------------------------------------------------------------- the memory */
#define RV_K26 (P8_RV_K * 26 / 10) /* room for size scaling up to 2.6, Q16 */
#define RV_LEN(base, pad) ((int)(((int64_t)(base)*RV_K26) >> 16) + (pad))
#define DL_N (P8_DL_MAX + P8_FS2 / 50 + 64)
#define RV_N (RV_LEN(142, 8) + RV_LEN(107, 8) + RV_LEN(379, 8) + RV_LEN(277, 8) + RV_LEN(672, 256) + RV_LEN(908, 256) +   \
              RV_LEN(4453, 8) + RV_LEN(4217, 8) + RV_LEN(1800, 8) + RV_LEN(2656, 8) + RV_LEN(3720, 8) + RV_LEN(3163, 8) + \
              P8_FS2 / 4 + 8 + P8_FS2 / 5)
static int16_t mem[2 * DL_N + RV_N] POOL;

/* ---------------------------------------------------------------- reverb tank */
static const int16_t ID[4] = {142, 107, 379, 277}, AP1[2] = {672, 908}, DL1[2] = {4453, 4217}, AP2[2] = {1800, 2656}, DL2[2] = {3720, 3163};
static const int32_t IG[4] = {12582912, 12582912, 10485760, 10485760}; /* .75 .75 .625 .625, Q24 */
static struct {
  line_t pre, id[4], ap1[2], dl1[2], ap2[2], dl2[2], sh;
  int32_t bw, dmp[2], hp[2], hpIn;
  uint32_t mph, gph;
  int32_t f, dd[26]; /* the delays D() for this f (f -1: none yet) */
} T;
/* the tank's delays: ID 0-3, AP1 4-5, DL1 6-7, AP2 8-9, DL2 10-11, the output taps 12-25 */
static const int16_t TAPS[26] = {142, 107, 379, 277, 672, 908, 4453, 4217, 1800, 2656, 3720, 3163, 266, 2974, 1913, 1996, 1990, 187, 1066, 353, 3627, 1228, 2673, 2111, 335, 121};

static void tank_reset(void) {
  line_clear(&T.pre), line_clear(&T.sh);
  for (int i = 0; i < 4; i++) {
    line_clear(&T.id[i]);
  }
  for (int i = 0; i < 2; i++) {
    line_clear(&T.ap1[i]), line_clear(&T.dl1[i]), line_clear(&T.ap2[i]), line_clear(&T.dl2[i]);
    T.dmp[i] = T.hp[i] = 0;
  }
  T.bw = T.hpIn = 0;
  T.f = -1;
  T.mph = T.gph = 0;
}
static int32_t apf(line_t *l, int32_t d, int32_t x, int32_t g) {
  const int32_t v = line_tap(l, d), u = x + m24(g, v);
  line_push(l, u);
  return v - m24(g, u);
}
/* in: mono Q24; preN samples Q8; f = rate / 29761 x scale, Q16; decay, damp Q24; modD Q8 samples; modInc phase step */
static void tank_process(int32_t in, int32_t preN, int32_t f, int32_t decay, int32_t damp, int32_t modD, uint32_t modInc, int32_t shim, int32_t *outL, int32_t *outR) {
#define D(base) ((int32_t)(((int64_t)(base)*f) >> 8))
  if (f != T.f) {
    T.f = f;
    for (int i = 0; i < 26; i++) {
      T.dd[i] = D(TAPS[i]);
    }
  }
  const int32_t *dd = T.dd;
  line_push(&T.pre, in);
  const int32_t x0 = preN <= 256 ? in : line_tap(&T.pre, preN > 768 ? preN : 768);
  int32_t x = preN < 768 ? in + m24(x0 - in, clampi((preN - 256) << 15, 0, ONE24)) : x0;
  T.hpIn += m30(x - T.hpIn, P8_RV_INHP); /* input high-pass 140 Hz */
  x -= T.hpIn;
  T.bw += m30(x - T.bw, P8_RV_INLP); /* input band-limit */
  x = T.bw;
  for (int i = 0; i < 4; i++) {
    x = apf(&T.id[i], dd[i], x, IG[i]);
  }
  T.mph += modInc;
  const int32_t m0 = m24(modD, sin24(T.mph)), m1 = m24(modD, sin24(T.mph + 0x40000000u));
  int32_t d2 = decay + 2516582; /* + 0.15, within 0.25 .. 0.5 */
  d2 = clampi(d2, ONE24 / 4, ONE24 / 2);
  const int32_t fbL = line_tap(&T.dl2[1], dd[11]), fbR = line_tap(&T.dl2[0], dd[10]);
  int32_t sv = 0;
  line_push(&T.sh, (fbL >> 1) + (fbR >> 1));
  T.gph += 0xFFFFFFFFu / (P8_FS2 / 10);
  if (shim > 0) { /* octave up from the tank (two crossfaded grains at double speed), fed back into both halves */
    const int32_t G8 = (P8_FS2 / 10) << 8;
    const uint32_t ph0 = T.gph, ph1 = T.gph + 0x80000000u;
    const int32_t g0 = m24(line_tap(&T.sh, G8 - (int32_t)(((int64_t)G8 * (ph0 >> 8)) >> 24) + 512), sin24(ph0 >> 1));
    const int32_t g1 = m24(line_tap(&T.sh, G8 - (int32_t)(((int64_t)G8 * (ph1 >> 8)) >> 24) + 512), sin24(ph1 >> 1));
    sv = m24(m24(shim, 5872026), g0 + g1); /* x 0.35 */
  }
  const int32_t in2[2] = {x + m24(decay, fbL + sv), x + m24(decay, fbR + sv)};
  for (int t = 0; t < 2; t++) {
    int32_t v = apf(&T.ap1[t], dd[4 + t] + (t ? m1 : m0) + 512, in2[t], -11744051); /* -0.7 */
    line_push(&T.dl1[t], v);
    v = line_tap(&T.dl1[t], dd[6 + t]);
    T.dmp[t] += m24(ONE24 - damp, v - T.dmp[t]); /* damping (high frequencies decay faster) */
    v = T.dmp[t];
    T.hp[t] += m30(v - T.hp[t], P8_RV_TANKHP); /* bass decays faster (no mud) */
    v -= T.hp[t];
    v = apf(&T.ap2[t], dd[8 + t], m24(decay, v), d2);
    line_push(&T.dl2[t], v);
  }
  const int32_t l = line_tap(&T.dl1[1], dd[12]) + line_tap(&T.dl1[1], dd[13]) - line_tap(&T.ap2[1], dd[14]) + line_tap(&T.dl2[1], dd[15]) -
                    line_tap(&T.dl1[0], dd[16]) - line_tap(&T.ap2[0], dd[17]) - line_tap(&T.dl2[0], dd[18]);
  const int32_t r = line_tap(&T.dl1[0], dd[19]) + line_tap(&T.dl1[0], dd[20]) - line_tap(&T.ap2[0], dd[21]) + line_tap(&T.dl2[0], dd[22]) -
                    line_tap(&T.dl1[1], dd[23]) - line_tap(&T.ap2[1], dd[24]) - line_tap(&T.dl2[1], dd[25]);
  *outL = m24(l, 10066330); /* x 0.6 */
  *outR = m24(r, 10066330);
#undef D
}

/* ---------------------------------------------------------------- FX */
enum { DelayOn,
       DelayType,
       DelayTime,
       DelayFeedback,
       DelayTone,
       DelayMix,
       ReverbOn,
       ReverbType,
       ReverbSize,
       ReverbPredelay,
       ReverbDamping,
       ReverbMix,
       ReverbShimmer,
       FX_N };

static struct {
  int p[FX_N];
  int32_t norm[FX_N];   /* norm_of(p) */
  int32_t smooth[FX_N]; /* Q24 */
  line_t dlL, dlR;
  int32_t toneL, toneR, toneOutL, hpL, hpR; /* one-pole states Q24 */
  int32_t toneTarget, toneA;                /* Q30 */
  int activeDelay, activeReverb, lastDelay, lastReverb;
  int32_t delayGate, reverbGate, delayTarget, delayCurrent; /* Q24, Q24, Q8 samples */
  uint32_t wowPhase, flutterPhase;
  int half;                    /* half-rate phase */
  int32_t inL, inR;            /* the pair's input (sum) */
  int32_t dlPrev[2], dlNow[2]; /* the delay's wet, last two half-rate outputs */
  int32_t rvPrev[2], rvNow[2]; /* the reverb's wet */
  int32_t rvIn, rvDry, rvWet;  /* reverb input (sum of the pair), dry and wet gains Q24 */
  int32_t rvMix;               /* the mix rvDry / rvWet are for (-1: none) */
} F;

static int32_t norm_of(int v) { return (int32_t)((int64_t)v * ONE24 / 99); } /* 0..99 -> Q24 */
static int32_t normalized(int i) { return F.norm[i]; }
static void update_tone(void) { F.toneTarget = P8_DLTONE[clampi(F.activeDelay, 0, 2)][clampi(F.p[DelayTone], 0, 99)]; }
static int32_t ramp(int i, int32_t target) {
  F.smooth[i] += m30(target - F.smooth[i], P8_FX_A);
  return F.smooth[i];
}
static int ramp_gate(int32_t *gate, int *activeType, int typeIndex, int enabled) {
  if (*gate < ONE24 / 1000) {
    if (*activeType != F.p[typeIndex]) {
      *activeType = F.p[typeIndex];
      *gate = 0;
    }
    if (!enabled) {
      *gate = 0;
    }
  }
  *gate += m30(((enabled && *activeType == F.p[typeIndex]) ? ONE24 : 0) - *gate, P8_FX_A);
  return *gate > 0;
}

void p8fx_set(int index, int value) {
  if (index < 0 || index >= FX_N) {
    return;
  }
  value = (index == DelayOn || index == ReverbOn) ? clampi(value, 0, 1) : (index == DelayType || index == ReverbType) ? clampi(value, 0, 2)
                                                                                                                      : clampi(value, 0, 99);
  if (F.p[index] == value) {
    return;
  }
  F.p[index] = value;
  F.norm[index] = norm_of(value);
  if (index == DelayTime) {
    F.delayTarget = P8_DLT[value];
  }
  if (index == DelayTone) {
    update_tone();
  }
}

void p8fx_reset(void) {
  line_clear(&F.dlL), line_clear(&F.dlR);
  tank_reset();
  F.toneL = F.toneR = F.toneOutL = F.hpL = F.hpR = 0;
  F.wowPhase = F.flutterPhase = 0;
  F.activeDelay = F.lastDelay = F.p[DelayType];
  F.activeReverb = F.lastReverb = F.p[ReverbType];
  F.delayGate = F.p[DelayOn] ? ONE24 : 0;
  F.reverbGate = F.p[ReverbOn] ? ONE24 : 0;
  F.delayCurrent = F.delayTarget = P8_DLT[F.p[DelayTime]];
  update_tone();
  for (int i = 0; i < FX_N; ++i) {
    F.norm[i] = norm_of(F.p[i]);
    F.smooth[i] = normalized(i);
  }
  F.toneA = F.toneTarget;
  for (int c = 0; c < 2; c++) {
    F.dlPrev[c] = F.dlNow[c] = F.rvPrev[c] = F.rvNow[c] = 0;
  }
  F.half = 0, F.inL = F.inR = F.rvIn = 0;
  F.rvMix = -1;
}

void p8fx_init(void) {
  int16_t *pool = mem;
  line_init(&F.dlL, &pool, DL_N);
  line_init(&F.dlR, &pool, DL_N);
  line_init(&T.pre, &pool, P8_FS2 / 4 + 8);
  line_init(&T.sh, &pool, P8_FS2 / 5);
  for (int i = 0; i < 4; i++) {
    line_init(&T.id[i], &pool, RV_LEN(ID[i], 8));
  }
  for (int i = 0; i < 2; i++) {
    line_init(&T.ap1[i], &pool, RV_LEN(AP1[i], 256));
    line_init(&T.dl1[i], &pool, RV_LEN(DL1[i], 8));
    line_init(&T.ap2[i], &pool, RV_LEN(AP2[i], 8));
    line_init(&T.dl2[i], &pool, RV_LEN(DL2[i], 8));
  }
  const int8_t def[FX_N] = {0, 0, 39, 35, 50, 25, 0, 1, 55, 15, 40, 25, 0};
  for (int i = 0; i < FX_N; i++) {
    F.p[i] = def[i];
  }
  F.delayTarget = P8_DLT[F.p[DelayTime]];
  p8fx_reset();
}

static int32_t tanh24(int32_t x) { /* Q24 */
  int32_t a = x < 0 ? -x : x, y;
  if (a >= 4 * ONE24) {
    y = 32767 << 9;
  } else {
    const int i = a >> 18, f = (a >> 10) & 255; /* x 64 */
    y = (P8_TANH[i] + (((P8_TANH[i + 1] - P8_TANH[i]) * f) >> 8)) << 9;
  }
  return x < 0 ? -y : y;
}

/* one half-rate step of the delay: input l + r (the pair's mono sum, Q24), wet out */
static void process_delay(int32_t mono, int32_t *wl, int32_t *wr) {
  const int a = F.activeDelay;
  F.delayCurrent += m30(F.delayTarget - F.delayCurrent, a != 0 ? P8_DL_GLIDE1 : P8_DL_GLIDE0);
  int32_t wobble = 0; /* samples Q8 */
  if (a < 2) {
    F.wowPhase += a == 0 ? P8_WOW_TAPE : P8_WOW_BBD;
    wobble = m24(a == 0 ? 6209 : 3951, sin24(F.wowPhase));
    if (a == 0) {
      F.flutterPhase += P8_FLUTTER;
      wobble += m24(1016, sin24(F.flutterPhase));
    }
  }
  int32_t d = F.delayCurrent + wobble;
  d = d < 512 ? 512 : d;
  const int32_t feedback = m24(15938355, ramp(DelayFeedback, normalized(DelayFeedback))); /* 0.95 x */
  const int32_t mix = m24(F.delayGate, ramp(DelayMix, normalized(DelayMix)));
  F.toneA += m30(F.toneTarget - F.toneA, P8_FX_A);
  const int32_t ta = F.toneA;
  int32_t yl = line_tap(&F.dlL, d), yr;
  if (a == 2) {
    yr = line_tap(&F.dlR, d);
    F.toneL += m30(yl - F.toneL, ta), yl = F.toneL;
    F.toneR += m30(yr - F.toneR, ta), yr = F.toneR;
    F.hpL += m30(yl - F.hpL, P8_FX_HP), yl -= F.hpL;
    F.hpR += m30(yr - F.hpR, P8_FX_HP), yr -= F.hpR;
    line_push(&F.dlL, (mono >> 1) + m24(feedback, yr));
    line_push(&F.dlR, m24(feedback, yl));
  } else {
    F.toneR += m30(m24(15938355, line_tap(&F.dlL, d + P8_FS2 * 256 * 11 / 1000)) - F.toneR, ta);
    yr = F.toneR;
    F.toneL += m30(yl - F.toneL, ta);
    int32_t f = F.toneL;
    F.hpL += m30(f - F.hpL, P8_FX_HP), f -= F.hpL;
    const int32_t drive = a == 0 ? 26843546 : 20132659; /* 1.6, 1.2 */
    const int32_t sat = a == 0 ? 10485760 : 13981013;   /* 1 / drive */
    line_push(&F.dlL, (mono >> 1) + m24(feedback, m24(tanh24(m24(drive, f)), sat)));
    F.toneOutL += m30(yl - F.toneOutL, ta);
    yl = F.toneOutL;
  }
  *wl = m24(mix, yl);
  *wr = m24(mix, yr);
}

static void process_reverb(int32_t mono, int32_t *wl, int32_t *wr) {
  const int type = F.activeReverb;
  const int32_t size = ramp(ReverbSize, normalized(ReverbSize));
  const int32_t damp = ramp(ReverbDamping, normalized(ReverbDamping));
  const int32_t mix = m24(F.reverbGate, ramp(ReverbMix, normalized(ReverbMix)));
  const int32_t shim = ramp(ReverbShimmer, type == 2 ? normalized(ReverbShimmer) : 0);
  const int32_t pre = m24(ramp(ReverbPredelay, normalized(ReverbPredelay)), (P8_FS2 / 5) << 8); /* x 0.2 s, Q8 */
  int32_t scale, decay, damping;                                                                /* Q24 */
  if (type == 0) {
    scale = 9227469 + m24(7549747, size), decay = 7549747 + m24(7549747, size), damping = 838861;
  } else if (type == 1) {
    scale = 15099494 + m24(13421773, size), decay = 10066330 + m24(5536481, size), damping = 3355443;
  } else {
    scale = 23488102 + m24(20132659, size), decay = 12582912 + m24(3690988, size), damping = 5033165;
  }
  damping = clampi(damping + m24(10066330, damp), 0, 15435039); /* + 0.6 damp, <= 0.92 */
  const int32_t f = m24(P8_RV_K, scale);                        /* Q16 */
  const int32_t modD = (type == 2 ? 24 : 8) * P8_RV_K >> 8;     /* samples Q8 */
  const uint32_t modInc = type == 2 ? 0xFFFFFFFFu / (P8_FS2 * 2) : 0xFFFFFFFFu / P8_FS2;
  int32_t l, r;
  tank_process(mono, pre, f, decay, damping, modD, modInc, shim, &l, &r);
  /* wet sin(pi/2 mix), dry cos(pi/2 0.6 mix) */
  if (mix != F.rvMix) {
    F.rvMix = mix;
    F.rvWet = sin24((uint32_t)mix << 6);
    F.rvDry = sin24(0x40000000u + ((uint32_t)m24(mix, 10066330) << 6));
  }
  *wl = l, *wr = r;
}

void p8fx_process(int32_t *L, int32_t *R, int n) {
  if (!F.p[DelayOn] && !F.p[ReverbOn] && F.delayGate == 0 && F.reverbGate == 0) {
    return;
  }
  for (int i = 0; i < n; ++i) {
    int32_t l = L[i], r = R[i];
    F.inL += l >> 1;
    F.inR += r >> 1;
    if (F.half) { /* a half-rate step of the delay (on this pair's input) */
      const int delayOn = F.p[DelayOn] != 0;
      const int before = F.delayGate > 0;
      F.dlPrev[0] = F.dlNow[0], F.dlPrev[1] = F.dlNow[1];
      if (ramp_gate(&F.delayGate, &F.activeDelay, DelayType, delayOn)) {
        if (F.activeDelay != F.lastDelay) {
          if ((F.activeDelay == 2) != (F.lastDelay == 2)) {
            line_clear(&F.dlL), line_clear(&F.dlR);
            F.toneL = F.toneR = F.toneOutL = F.hpL = F.hpR = 0;
          }
          F.lastDelay = F.activeDelay;
          update_tone();
        }
        process_delay(F.inL + F.inR, &F.dlNow[0], &F.dlNow[1]);
      } else {
        if (before) {
          line_clear(&F.dlL), line_clear(&F.dlR);
          F.toneL = F.toneR = F.toneOutL = F.hpL = F.hpR = 0;
        }
        F.dlNow[0] = F.dlNow[1] = 0;
      }
      F.inL = F.inR = 0;
    }
    /* the delay's wet at full rate, linearly between its half-rate outputs (one sample late) */
    l += F.half ? (F.dlPrev[0] >> 1) + (F.dlNow[0] >> 1) : F.dlNow[0];
    r += F.half ? (F.dlPrev[1] >> 1) + (F.dlNow[1] >> 1) : F.dlNow[1];
    F.rvIn += (l >> 2) + (r >> 2); /* the pair's mean of (l + r) / 2 */
    if (F.half) {
      const int reverbOn = F.p[ReverbOn] != 0;
      const int before = F.reverbGate > 0;
      F.rvPrev[0] = F.rvNow[0], F.rvPrev[1] = F.rvNow[1];
      if (ramp_gate(&F.reverbGate, &F.activeReverb, ReverbType, reverbOn)) {
        if (F.activeReverb != F.lastReverb) {
          tank_reset();
          F.lastReverb = F.activeReverb;
        }
        process_reverb(F.rvIn, &F.rvNow[0], &F.rvNow[1]);
      } else {
        if (before) {
          tank_reset();
        }
        F.rvNow[0] = F.rvNow[1] = 0;
        F.rvWet = 0, F.rvDry = ONE24, F.rvMix = -1;
      }
      F.rvIn = 0;
    }
    if (F.reverbGate > 0 || F.rvWet) {
      const int32_t wl = F.half ? (F.rvPrev[0] >> 1) + (F.rvNow[0] >> 1) : F.rvNow[0];
      const int32_t wr = F.half ? (F.rvPrev[1] >> 1) + (F.rvNow[1] >> 1) : F.rvNow[1];
      l = m24(F.rvDry, l) + m24(F.rvWet, wl);
      r = m24(F.rvDry, r) + m24(F.rvWet, wr);
    }
    L[i] = l;
    R[i] = r;
    F.half ^= 1;
  }
}
