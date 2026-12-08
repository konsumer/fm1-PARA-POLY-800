/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PARA/POLY-800 on the FM-1: the engine of mtzvfilm's PARA/POLY-800 (a Korg Poly-800 modelled on measurements of a
 * real unit), ported to fixed point. p800.c is engine/p800_dco.h, p800_fx.c engine/p800_fx.h; the names follow the
 * original's. All p8_* calls belong to audio() (main.c queues what loop() asks for). */
#ifndef P800_H
#define P800_H
#include <stdint.h>

/* ---- a patch: the values of the original's parameters, in this order (tools/p800/gen_presets.py's KEYS) */
enum {
  P8_P_CUTOFF,
  P8_P_RES,
  P8_P_CHORUS,
  P8_P_DCO1_OCT,
  P8_P_DCO1_WAVE,
  P8_P_DCO1_16,
  P8_P_DCO1_8,
  P8_P_DCO1_4,
  P8_P_DCO1_2,
  P8_P_DCO1_LEVEL,
  P8_P_DCO2_OCT,
  P8_P_DCO2_WAVE,
  P8_P_DCO2_16,
  P8_P_DCO2_8,
  P8_P_DCO2_4,
  P8_P_DCO2_2,
  P8_P_DCO2_LEVEL,
  P8_P_DOUBLE,
  P8_P_INTERVAL,
  P8_P_DETUNE,
  P8_P_NOISE,
  P8_P_KBD,
  P8_P_EG_POL,
  P8_P_EG_INT,
  P8_P_EG_TRIG,
  P8_P_MG_FREQ,
  P8_P_MG_DELAY,
  P8_P_MG_DCO,
  P8_P_MG_VCF,
  P8_P_DEG1, /* attack decay break slope sustain release */
  P8_P_DEG2 = P8_P_DEG1 + 6,
  P8_P_DEG3 = P8_P_DEG2 + 6,
  P8_P_DL_ON = P8_P_DEG3 + 6,
  P8_P_DL_TYPE,
  P8_P_DL_TIME,
  P8_P_DL_FB,
  P8_P_DL_TONE,
  P8_P_DL_MIX,
  P8_P_RV_ON,
  P8_P_RV_TYPE,
  P8_P_RV_SIZE,
  P8_P_RV_PRE,
  P8_P_RV_DAMP,
  P8_P_RV_MIX,
  P8_P_RV_SHIM,
  P8_P_V_MODE,
  P8_P_V_VCF,
  P8_P_V_SPREAD,
  P8_P_V_DRIFT,
  P8_P_V_PORTA,
  P8_P_V_UNIN,
  P8_P_V_UDET,
  P8_P_V_UWID,
  P8_P_V_MGSYNC,
  P8_P_V_MG1SYNC,
  P8_P_V_MG1WAVE,
  P8_P_V_MG1FREQ,
  P8_P_V_MG1DELAY,
  P8_P_V_MG1DCO1,
  P8_P_V_MG1DCO2,
  P8_P_V_MG1VCF,
  P8_P_V_MG1AMP,
  P8_NV
};
#define P8_FX_FIRST P8_P_DL_ON
/* The EX's POLY filter (a VCF a voice) is not on the Poly-800, and 8 of them are past what the FM-1 can run (128 % to
 * 207 % on the factory sounds): its sounds play through the Poly-800's one filter. -DP8_POLY_VCF=1: the POLY filter */
#ifndef P8_POLY_VCF
#define P8_POLY_VCF 0
#endif
#define P8_FX_N 13

typedef struct {
  int8_t v[P8_NV];
  int16_t gain; /* preset gain, dB x 10 (-960..60) */
  char name[17];
} p8_patch_t;

/* ---- the engine's program (DCO part) and voice settings, as the original's Prog and VoiceCfg */
typedef struct {
  int8_t dbl, interval, detune, cutoff, res, kbd;
  int8_t deg[3][6]; /* A D B Sl S R */
  int8_t mgFreq, mgDelay, mgDco, mgVcf, egInt, egPol, egTrig, noiseLv, chorus;
  int8_t oct[2], wave[2], level[2];
  int8_t feet[2][4]; /* 16' 8' 4' 2' */
} p8_prog_t;

typedef struct {
  int8_t mode, type, spread, drift, unin, udet, uwid, porta, mgsync, mg2wave;
  int8_t mg1sync, mg1wave, mg1freq, mg1delay, mg1dco1, mg1dco2, mg1vcf, mg1amp;
} p8_vcfg_t;

void p8_patch_prog(const p8_patch_t *pt, p8_prog_t *p, p8_vcfg_t *vc); /* a patch's program and voice settings */

/* ---- engine (p800.c) */
void p8_init(uint32_t seed);
void p8_set_prog(const p8_prog_t *np, int snap, int programChange);
void p8_set_vcfg(const p8_vcfg_t *c);
void p8_note_on(int key);
void p8_note_off(int key);
void p8_choke(int key);
void p8_set_bend(int msb);
void p8_set_mod(int cc);
void p8_set_a4(int a4x10);    /* 4150..4650 */
void p8_set_tempo(int bpm100); /* synced MGs */
void p8_clock_tick(uint32_t ticks); /* MIDI clock ticks since start: synced MGs follow */
void p8_all_off(void);
void p8_all_sound_off(void);
void p8_reset(void);
int p8_fold_key(int n);
void p8_render(int32_t *L, int32_t *R, int n); /* n <= 256, Q24 (1 << 24 = full scale) */
void p8_render_fx(int32_t *L, int32_t *R, int n); /* and p8fx_process(L, R, n), overlapped: the same */
extern uint32_t p8_fx_ticks;                       /* p8_render_fx: the effects' ticks() (either core) */
uint32_t p8_voices_sounding(void);             /* bit i: voice i's gate is open (any thread: for the screen) */
int p8_voice_key(int i);
#if P8_PROF /* firmware.json "cflags" -DP8_PROF=1: where audio()'s time goes, in ticks() */
enum { P8_PR_VOICE, /* DEGs, MGs, DCO edges */
       P8_PR_CHAIN, /* footage lines, HP, noise, dips */
       P8_PR_VCF,
       P8_PR_CHORUS,
       P8_PR_CTRL, /* control(), in V */
#if P8_PROF >= 2 /* core 0's share only, -DP8_PROF=2 */
       P8_PR_DEG,   /* voices' DEGs (in V) */
       P8_PR_LINES, /* footage lines, EQ, cubic (in N) */
       P8_PR_HP,    /* noise, HP, dips, MG amp (in N) */
       P8_PR_PRE,   /* DEG3s, rests, noise draw (in N) */
#endif
#if P8_PROF >= 2
#define P8_PR_LABELS "V N F C K D L H P"
#else
#define P8_PR_LABELS "V N F C K"
#endif
       P8_PR_N };
extern uint32_t p8_prof[P8_PR_N]; /* this block's, added up */
#endif

/* ---- delay and reverb (p800_fx.c): the original's FX, at half rate */
void p8fx_init(void);
void p8fx_set(int index, int value); /* index 0..12 as P8_P_DL_ON.., value as the parameter (0..99, types, on) */
void p8fx_reset(void);
void p8fx_process(int32_t *L, int32_t *R, int n); /* Q24 */

#endif
