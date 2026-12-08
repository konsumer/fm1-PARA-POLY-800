/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PARA/POLY-800 for the FM-1: mtzvfilm's PARA/POLY-800 (a Korg Poly-800 modelled on measurements of a real unit, plus
 * its EX extensions) on the M-VAVE FM-1.
 *
 * Controls (every page has six controls: KNOB1-4 on the right, SELECT and ALGORITHM on the left):
 *   HOME    PANEL       cutoff, resonance, EG intensity, MG -> DCO | chorus, voice mode
 *   SEL     DCO1 DCO2   footages 16' 8' 4' 2' (turn right: on) | octave, waveform
 *           MIX         DCO1 / DCO2 level, noise, WHOLE / DOUBLE | interval, detune
 *   EDIT    VCF         cutoff, resonance, EG intensity, keyboard tracking | EG polarity, trigger
 *   ENV     DEG1-3      attack, decay, break point, slope | sustain, release
 *   LFO     MG          frequency, delay, DCO depth, VCF depth | sync
 *           MG1 MG1 DEP the EX's second MG: frequency, delay, wave, sync; DCO1, DCO2, VCF, amplitude depths
 *   GLO     VOICE       mode, filter (PARA / POLY), portamento, spread | drift, preset gain
 *           UNISON      voices, detune, width | master tune, tempo (synced MGs, without a MIDI clock)
 *   FX      DELAY       type (off, tape, BBD, digital), time, feedback, tone | mix, chorus
 *           REVERB      type (off, plate, hall, cloud), size, pre-delay, damping | mix, shimmer
 *   A section button jumps to its page; pressed again, to the section's next page.
 *   PRESETS  the programs: A11-A88 (PARA/POLY-800), B11-B88 (EX), U11-U88 (yours). SAVE: PRESETS picks a U slot,
 *            SAVE again stores the sound there, any other button cancels.
 *   OCT- OCT+  the keyboard's octave. ARP: hold (as a sustain pedal).
 * MIDI in (USB, TRS), as the original: notes (any channel), pitch bend, CC1 (joystick: MG -> DCO), CC64 (sustain),
 * CC120 (all sound off), CC123 (all notes off); the MIDI clock drives synced MGs. The keys are sent out over USB. */
#include "fm1.h"
#include "p800.h"
#include "p800_presets.h"
#include "p800_tables.h"

/* ---------------------------------------------------------------- parameters (the original's, same ids / ranges) */
static const char *const SWITCH[] = {"OFF", "ON"};
static const char *const OCTAVE[] = {"LOW", "MID", "HIGH"};
static const char *const WAVE[] = {"SQU", "SAW"};
static const char *const DCOMODE[] = {"WHOLE", "DOUBLE"};
static const char *const TRACK[] = {"OFF", "HALF", "FULL"};
static const char *const POLARITY[] = {"DOWN", "UP"};
static const char *const TRIGGER[] = {"SINGLE", "MULTI"};
static const char *const VMODE[] = {"POLY", "MONO", "UNISON"};
static const char *const VFILTER[] = {"PARA", "POLY"};
static const char *const LFOWAVE[] = {"TRI", "SQU", "SAW", "SINE", "S/H"};
static const char *const DLTYPE[] = {"OFF", "TAPE", "BBD", "DIGI"};
static const char *const RVTYPE[] = {"OFF", "PLATE", "HALL", "CLOUD"};

typedef struct {
  uint8_t id; /* the original's parameter number (the Poly-800's for the unit's own) */
  const char *name;
  int8_t min, max, def;
  const char *const *labels;
} param_t;

static const param_t PARAMS[P8_NV] = {
    {41, "CUTOFF", 0, 99, 99, 0},
    {42, "RES", 0, 15, 0, 0},
    {48, "CHORUS", 0, 1, 0, SWITCH},
    {11, "OCTAVE", 0, 2, 1, OCTAVE},
    {12, "WAVE", 0, 1, 0, WAVE},
    {13, "16'", 0, 1, 0, SWITCH},
    {14, "8'", 0, 1, 1, SWITCH},
    {15, "4'", 0, 1, 0, SWITCH},
    {16, "2'", 0, 1, 0, SWITCH},
    {17, "DCO1 LV", 0, 31, 31, 0},
    {21, "OCTAVE", 0, 2, 1, OCTAVE},
    {22, "WAVE", 0, 1, 0, WAVE},
    {23, "16'", 0, 1, 0, SWITCH},
    {24, "8'", 0, 1, 1, SWITCH},
    {25, "4'", 0, 1, 0, SWITCH},
    {26, "2'", 0, 1, 0, SWITCH},
    {27, "DCO2 LV", 0, 31, 31, 0},
    {18, "DCO", 0, 1, 0, DCOMODE},
    {31, "INTERVAL", 0, 12, 0, 0},
    {32, "DETUNE", 0, 3, 0, 0},
    {33, "NOISE", 0, 15, 0, 0},
    {43, "KBD TRK", 0, 2, 0, TRACK},
    {44, "EG POL", 0, 1, 0, POLARITY},
    {45, "EG INT", 0, 15, 0, 0},
    {46, "TRIGGER", 0, 1, 1, TRIGGER},
    {81, "FREQ", 0, 15, 0, 0},
    {82, "DELAY", 0, 15, 0, 0},
    {83, "DCO", 0, 15, 0, 0},
    {84, "VCF", 0, 15, 0, 0},
    {51, "ATTACK", 0, 31, 0, 0},
    {52, "DECAY", 0, 31, 31, 0},
    {53, "BREAK", 0, 31, 31, 0},
    {54, "SLOPE", 0, 31, 31, 0},
    {55, "SUSTAIN", 0, 31, 31, 0},
    {56, "RELEASE", 0, 31, 0, 0},
    {61, "ATTACK", 0, 31, 0, 0},
    {62, "DECAY", 0, 31, 31, 0},
    {63, "BREAK", 0, 31, 31, 0},
    {64, "SLOPE", 0, 31, 31, 0},
    {65, "SUSTAIN", 0, 31, 31, 0},
    {66, "RELEASE", 0, 31, 0, 0},
    {71, "ATTACK", 0, 31, 0, 0},
    {72, "DECAY", 0, 31, 31, 0},
    {73, "BREAK", 0, 31, 31, 0},
    {74, "SLOPE", 0, 31, 31, 0},
    {75, "SUSTAIN", 0, 31, 31, 0},
    {76, "RELEASE", 0, 31, 0, 0},
    {100, "DELAY", 0, 1, 0, SWITCH},
    {101, "TYPE", 0, 2, 0, 0},
    {102, "TIME", 0, 99, 39, 0},
    {103, "FDBK", 0, 99, 35, 0},
    {104, "TONE", 0, 99, 50, 0},
    {105, "MIX", 0, 99, 25, 0},
    {110, "REVERB", 0, 1, 0, SWITCH},
    {111, "TYPE", 0, 2, 1, 0},
    {112, "SIZE", 0, 99, 55, 0},
    {113, "PRE-DLY", 0, 99, 15, 0},
    {114, "DAMP", 0, 99, 40, 0},
    {115, "MIX", 0, 99, 25, 0},
    {116, "SHIMMER", 0, 99, 0, 0},
    {120, "MODE", 0, 2, 0, VMODE},
    {121, "FILTER", 0, 1, 0, VFILTER},
    {122, "SPREAD", 0, 10, 0, 0},
    {123, "DRIFT", 0, 10, 1, 0},
    {124, "PORTA", 0, 10, 0, 0},
    {125, "VOICES", 2, 8, 8, 0},
    {126, "DETUNE", 0, 10, 3, 0},
    {127, "WIDTH", 0, 10, 5, 0},
    {128, "SYNC", 0, 1, 0, SWITCH},
    {129, "SYNC", 0, 1, 0, SWITCH},
    {130, "WAVE", 0, 4, 0, LFOWAVE},
    {131, "FREQ", 0, 15, 6, 0},
    {132, "DELAY", 0, 15, 0, 0},
    {133, "DCO1", 0, 15, 0, 0},
    {134, "DCO2", 0, 15, 0, 0},
    {135, "VCF", 0, 15, 0, 0},
    {136, "AMP", 0, 15, 0, 0},
};
/* controls that are not one patch value */
enum { V_NONE = 0xFF,
       V_DELAY = 0xF0, /* delay on + type: OFF TAPE BBD DIGI */
       V_REVERB,       /* reverb on + type */
       V_GAIN,         /* preset gain, dB */
       V_TUNE,         /* master tune (global) */
       V_TEMPO };      /* tempo for synced MGs without a MIDI clock (global) */

/* ---------------------------------------------------------------- pages */
enum { SEC_HOME,
       SEC_DCO,
       SEC_VCF,
       SEC_ENV,
       SEC_LFO,
       SEC_VOICE,
       SEC_FX,
       SEC_N };
typedef struct {
  uint8_t sec;
  const char *title;
  uint8_t c[6]; /* KNOB1-4, SELECT, ALGORITHM */
} page_t;
static const page_t PAGES[] = {
    {SEC_HOME, "PANEL", {P8_P_CUTOFF, P8_P_RES, P8_P_EG_INT, P8_P_MG_DCO, P8_P_CHORUS, P8_P_V_MODE}},
    {SEC_DCO, "DCO1", {P8_P_DCO1_16, P8_P_DCO1_8, P8_P_DCO1_4, P8_P_DCO1_2, P8_P_DCO1_OCT, P8_P_DCO1_WAVE}},
    {SEC_DCO, "DCO2", {P8_P_DCO2_16, P8_P_DCO2_8, P8_P_DCO2_4, P8_P_DCO2_2, P8_P_DCO2_OCT, P8_P_DCO2_WAVE}},
    {SEC_DCO, "MIX", {P8_P_DCO1_LEVEL, P8_P_DCO2_LEVEL, P8_P_NOISE, P8_P_DOUBLE, P8_P_INTERVAL, P8_P_DETUNE}},
    {SEC_VCF, "VCF", {P8_P_CUTOFF, P8_P_RES, P8_P_EG_INT, P8_P_KBD, P8_P_EG_POL, P8_P_EG_TRIG}},
    {SEC_ENV, "DEG1", {P8_P_DEG1, P8_P_DEG1 + 1, P8_P_DEG1 + 2, P8_P_DEG1 + 3, P8_P_DEG1 + 4, P8_P_DEG1 + 5}},
    {SEC_ENV, "DEG2", {P8_P_DEG2, P8_P_DEG2 + 1, P8_P_DEG2 + 2, P8_P_DEG2 + 3, P8_P_DEG2 + 4, P8_P_DEG2 + 5}},
    {SEC_ENV, "DEG3", {P8_P_DEG3, P8_P_DEG3 + 1, P8_P_DEG3 + 2, P8_P_DEG3 + 3, P8_P_DEG3 + 4, P8_P_DEG3 + 5}},
    {SEC_LFO, "MG", {P8_P_MG_FREQ, P8_P_MG_DELAY, P8_P_MG_DCO, P8_P_MG_VCF, P8_P_V_MGSYNC, V_NONE}},
    {SEC_LFO, "MG1", {P8_P_V_MG1FREQ, P8_P_V_MG1DELAY, P8_P_V_MG1WAVE, P8_P_V_MG1SYNC, V_NONE, V_NONE}},
    {SEC_LFO, "MG1 DEP", {P8_P_V_MG1DCO1, P8_P_V_MG1DCO2, P8_P_V_MG1VCF, P8_P_V_MG1AMP, V_NONE, V_NONE}},
#if P8_POLY_VCF
    {SEC_VOICE, "VOICE", {P8_P_V_MODE, P8_P_V_VCF, P8_P_V_PORTA, P8_P_V_SPREAD, P8_P_V_DRIFT, V_GAIN}},
#else
    {SEC_VOICE, "VOICE", {P8_P_V_MODE, V_NONE, P8_P_V_PORTA, P8_P_V_SPREAD, P8_P_V_DRIFT, V_GAIN}},
#endif
    {SEC_VOICE, "UNISON", {P8_P_V_UNIN, P8_P_V_UDET, P8_P_V_UWID, V_NONE, V_TUNE, V_TEMPO}},
    {SEC_FX, "DELAY", {V_DELAY, P8_P_DL_TIME, P8_P_DL_FB, P8_P_DL_TONE, P8_P_DL_MIX, P8_P_CHORUS}},
    {SEC_FX, "REVERB", {V_REVERB, P8_P_RV_SIZE, P8_P_RV_PRE, P8_P_RV_DAMP, P8_P_RV_MIX, P8_P_RV_SHIM}},
};
#define NPAGES ((int)(sizeof PAGES / sizeof *PAGES))
static const char *const SEC_NAME[SEC_N] = {"HOME", "DCO", "VCF", "ENV", "LFO", "VOICE", "FX"};
static const uint8_t SEC_BTN[SEC_N] = {BTN_HOME, BTN_SEL, BTN_EDIT, BTN_ENV, BTN_LFO, BTN_GLO, BTN_FX};

/* ---------------------------------------------------------------- state, kept in flash */
#define MAGIC 0x50383031u /* "P801" */
static struct {
  uint32_t magic;
  int16_t a4;    /* master tune, Hz x 10 */
  int16_t tempo; /* BPM */
  int8_t octave;
  uint8_t prog; /* bank x 64 + slot (bank 2: yours) */
  uint8_t edited;
  uint8_t pad;
  p8_patch_t edit; /* the sound now */
  p8_patch_t user[64];
} S;

static int page, secPage[SEC_N] = {0, 1, 4, 5, 8, 11, 13};
static int saving = -1; /* SAVE: the U slot it goes to, -1 not saving */
static int browse = -1; /* PRESETS turned: the program shown, loaded once it rests */
static uint32_t browseAt, dirtyAt;
static int dirty;

static void init_patch(p8_patch_t *pt) {
  for (int i = 0; i < P8_NV; i++) {
    pt->v[i] = PARAMS[i].def;
  }
  pt->gain = 0;
  const char *n = "INIT PROGRAM";
  int i = 0;
  for (; n[i]; i++) {
    pt->name[i] = n[i];
  }
  pt->name[i] = 0;
}
static const p8_patch_t *program_patch(int prog) {
  return prog < 128 ? &P8_FACTORY[prog >> 6][prog & 63] : &S.user[prog & 63];
}
static void prog_label(char *s, int prog) { /* "A11" */
  s[0] = "ABU"[prog >> 6];
  s[1] = (char)('1' + ((prog & 63) >> 3));
  s[2] = (char)('1' + (prog & 7));
  s[3] = 0;
}

/* ---------------------------------------------------------------- loop() -> audio(): events */
enum { EV_NOTE_ON = 1,
       EV_NOTE_OFF,
       EV_BEND,
       EV_MOD,
       EV_ALL_OFF,
       EV_ALL_SOUND_OFF,
       EV_SET,   /* a = slot, b = value */
       EV_GAIN,  /* b = dB x 10 */
       EV_LOAD,  /* the patch in `pending` */
       EV_A4,    /* b = Hz x 10 */
       EV_TEMPO, /* b = BPM */
};
static volatile uint32_t evq[256];
static volatile uint8_t evHead, evTail; /* loop() writes head, audio() tail */
static p8_patch_t pending;
static volatile uint8_t pendingBusy; /* loop() set it, audio() clears it once it has the patch */

static void ev(int type, int a, int b) {
  if ((uint8_t)(evHead + 1) == evTail) {
    return; /* full: dropped (audio() is not running?) */
  }
  evq[evHead] = (uint32_t)type << 24 | (uint32_t)(a & 0xFF) << 16 | (uint32_t)(b & 0xFFFF);
  evHead = (uint8_t)(evHead + 1);
}

/* ---------------------------------------------------------------- audio() side */
static p8_patch_t apatch; /* the sound audio() plays */
static int32_t gainTarget = 1 << 24, gainCur = 1 << 24;
static int32_t bufL[256], bufR[256];
/* audio()'s share of the time, % x 10, since loop() last took it (cpuTake): the mean and the worst block */
static volatile uint32_t cpuSum, cpuN, cpuPeak, cpuTake;
#if P8_PROF
enum { PR_FX = P8_PR_N,
       PR_N };
static volatile uint32_t profSum[PR_N], profFrames; /* ticks() per section, frames, since cpuTake */
#endif
static volatile uint8_t beat;

static int32_t db_gain(int db10) { /* 10^(dB / 20), Q24, -24..+6 dB (the original: at most +6) */
  return P8_DBGAIN[(db10 < -240 ? -240 : db10 > 60 ? 60
                                                   : db10) +
                   240];
}

static void apply_patch_value(int slot) {
  p8_prog_t p;
  p8_vcfg_t vc;
  p8_patch_prog(&apatch, &p, &vc);
  if (slot >= P8_FX_FIRST && slot < P8_FX_FIRST + P8_FX_N) {
    p8fx_set(slot - P8_FX_FIRST, apatch.v[slot]);
  } else if (slot >= P8_P_V_MODE) {
    p8_set_vcfg(&vc);
  } else {
    p8_set_prog(&p, 0, 0);
  }
}
static void apply_events(void) {
  while (evTail != evHead) {
    const uint32_t e = evq[evTail];
    evTail = (uint8_t)(evTail + 1);
    const int a = (int)(e >> 16 & 0xFF), b = (int)(int16_t)(e & 0xFFFF);
    switch (e >> 24) {
      case EV_NOTE_ON:
        p8_note_on(a);
        break;
      case EV_NOTE_OFF:
        p8_note_off(a);
        break;
      case EV_BEND:
        p8_set_bend(a);
        break;
      case EV_MOD:
        p8_set_mod(a);
        break;
      case EV_ALL_OFF:
        p8_all_off();
        break;
      case EV_ALL_SOUND_OFF:
        p8_all_sound_off();
        p8fx_reset();
        break;
      case EV_SET:
        if (a < P8_NV) {
          apatch.v[a] = (int8_t)b;
          apply_patch_value(a);
        }
        break;
      case EV_GAIN:
        apatch.gain = (int16_t)b;
        gainTarget = db_gain(b);
        break;
      case EV_LOAD: {
        p8_prog_t p;
        p8_vcfg_t vc;
        apatch = pending;
        pendingBusy = 0;
        p8_patch_prog(&apatch, &p, &vc);
        p8_set_prog(&p, 1, 1); /* as the original's preset load */
        p8_set_vcfg(&vc);
        for (int i = 0; i < P8_FX_N; i++) {
          p8fx_set(i, apatch.v[P8_FX_FIRST + i]);
        }
        gainTarget = db_gain(apatch.gain);
        break;
      }
      case EV_A4:
        p8_set_a4(b);
        break;
      case EV_TEMPO:
        p8_set_tempo(b * 100);
        break;
    }
  }
}

static int32_t soft_limit(int32_t x) {         /* the original's output stage: linear to 0.74 FS, a tanh knee to 0.94 */
  const int32_t th = 12415140, span = 3355443; /* 0.74, 0.20 (Q24) */
  const int32_t a = x < 0 ? -x : x;
  if (a <= th) {
    return x;
  }
  const int32_t u = (int32_t)(((int64_t)(a - th) * 320) >> 16); /* (a - th) / span x 64, Q8 */
  const int i = u >> 8, f = u & 255;
  const int32_t t = i >= 256 ? 32767 : P8_TANH[i] + (((P8_TANH[i + 1] - P8_TANH[i]) * f) >> 8);
  const int32_t y = th + ((span >> 8) * t >> 7);
  return x < 0 ? -y : y;
}

void audio(int32_t *out, uint32_t frames) {
  const uint32_t t0 = ticks();
  static uint32_t clk;
  static int running;
  if (cpuTake) { /* loop() has read the meter: start the next half second */
    cpuTake = 0, cpuSum = cpuN = cpuPeak = 0;
#if P8_PROF
    for (int k = 0; k < PR_N; k++) {
      profSum[k] = 0;
    }
    profFrames = 0;
#endif
  }
  apply_events();
#if FOMA_MIDI_CLOCK
  const clock_event_t *cev;
  for (int n = clock_events(&cev), i = 0; i < n; i++) {
    if (cev[i].what == CLOCK_START) {
      running = 1, clk = 0;
      p8_clock_tick(0);
    } else if (cev[i].what == CLOCK_CONTINUE) {
      running = 1;
    } else if (cev[i].what == CLOCK_STOP) {
      running = 0;
    } else if (cev[i].what == CLOCK_TICK) {
      if (running) {
        p8_clock_tick(++clk);
      }
      beat = clk % 24 < 6;
    }
  }
#endif
  for (uint32_t done = 0; done < frames;) {
    uint32_t n = frames - done > 256 ? 256 : frames - done;
    p8_render_fx(bufL, bufR, (int)n); /* the sound, and the effects alongside on the other core */
#if P8_PROF
    for (int k = 0; k < P8_PR_N; k++) {
      profSum[k] += p8_prof[k];
    }
    profSum[PR_FX] += p8_fx_ticks;
    profFrames += n;
#endif
    for (uint32_t i = 0; i < n; i++) {
      gainCur += (int32_t)(((int64_t)(gainTarget - gainCur) * 4858552) >> 30); /* 5 ms */
      const int32_t l = soft_limit((int32_t)(((int64_t)bufL[i] * gainCur) >> 24));
      const int32_t r = soft_limit((int32_t)(((int64_t)bufR[i] * gainCur) >> 24));
      out[2 * (done + i)] += l >> 9;
      out[2 * (done + i) + 1] += r >> 9;
    }
    done += n;
  }
  /* 44.1 kHz: a frame is 544.2 ticks() */
  const uint32_t used = ticks() - t0, avail = frames * 5442 / 10;
  const uint32_t load = avail ? (uint32_t)((uint64_t)used * 1000 / avail) : 0;
  cpuSum += load, cpuN++;
  if (load > cpuPeak) {
    cpuPeak = load;
  }
}

/* ---------------------------------------------------------------- loop() side: notes, as the original's Core */
static uint32_t midiHeld[16][4]; /* per channel, 128 keys */
static uint32_t panelHeld[4];    /* the FM-1's own keys */
static uint32_t susHeld[4];
static int sus;
static int holdBtn;

static int bit(const uint32_t *b, int k) { return b[k >> 5] >> (k & 31) & 1; }
static void setbit(uint32_t *b, int k, int on) {
  if (on) {
    b[k >> 5] |= 1u << (k & 31);
  } else {
    b[k >> 5] &= ~(1u << (k & 31));
  }
}
static int key_still_held(int folded) {
  for (int k = 0; k < 128; k++) {
    if (p8_fold_key(k) != folded) {
      continue;
    }
    if (bit(panelHeld, k)) {
      return 1;
    }
    for (int c = 0; c < 16; c++) {
      if (bit(midiHeld[c], k)) {
        return 1;
      }
    }
  }
  return 0;
}
static void note(int key, int on) {
  if (key < 0 || key >= 128) {
    return;
  }
  key = p8_fold_key(key);
  if (on) {
    setbit(susHeld, key, 0);
    ev(EV_NOTE_ON, key, 0);
    return;
  }
  if (sus) {
    setbit(susHeld, key, 1);
    return;
  }
  ev(EV_NOTE_OFF, key, 0);
}
static void sustain(int on) {
  sus = on;
  if (!sus) {
    for (int key = 0; key < 128; ++key) {
      if (bit(susHeld, key) && !key_still_held(key)) {
        ev(EV_NOTE_OFF, key, 0);
      }
    }
    susHeld[0] = susHeld[1] = susHeld[2] = susHeld[3] = 0;
  }
}
static void all_held_clear(void) {
  sus = 0;
  for (int i = 0; i < 4; i++) {
    susHeld[i] = 0;
    for (int c = 0; c < 16; c++) {
      midiHeld[c][i] = 0;
    }
  }
}
static void midi(uint8_t st, uint8_t d1, uint8_t d2) { /* notes, pitch bend, CC1 (joystick), CC64, CC120 / 123 */
  const int t = st & 0xF0, ch = st & 0x0F;
  d1 &= 0x7F;
  d2 &= 0x7F;
  if (t == 0x90 && d2) {
    setbit(midiHeld[ch], d1, 1);
    note(d1, 1);
    return;
  }
  if (t == 0x80 || t == 0x90) {
    setbit(midiHeld[ch], d1, 0);
    if (!key_still_held(p8_fold_key(d1))) {
      note(d1, 0);
    }
    return;
  }
  if (t == 0xE0) {
    ev(EV_BEND, d2, 0);
  } else if (t == 0xB0 && d1 == 1) {
    ev(EV_MOD, d2, 0);
  } else if (t == 0xB0 && d1 == 64) {
    sustain(d2 >= 64);
  } else if (t == 0xB0 && d1 == 120) {
    all_held_clear();
    ev(EV_ALL_SOUND_OFF, 0, 0);
  } else if (t == 0xB0 && d1 == 123) {
    all_held_clear();
    ev(EV_ALL_OFF, 0, 0);
  }
}

/* ---------------------------------------------------------------- the sound: loading, editing */
static void load_patch(const p8_patch_t *pt, int prog) {
  while (pendingBusy) {
    /* audio() takes the last one within a block */
  }
  pending = *pt;
  pendingBusy = 1;
  ev(EV_LOAD, 0, 0);
  S.edit = *pt;
  S.prog = (uint8_t)prog;
  S.edited = 0;
  dirty = 1;
  dirtyAt = millis();
}
#if P8_BENCH
/* ---------------------------------------------------------------- the bench (firmware.json "cflags":
 * -DP8_BENCH=1 -DP8_PROF=1, run by tools/bench.py): every factory sound with an 8-note chord, then the heavy set-ups,
 * over and over; one line each to the computer:
 *   R name notes mean peak V N F C X    (load in % x 10 of the real-time budget; sections in % x 10 too) */
#include "bench.h"
enum { B_FORCED = 6,
       B_N = 128 + B_FORCED };
#if P8_POLY_VCF
static const char *const B_FORCED_NAME[B_FORCED] = {"idle", "A11-para", "A11-poly", "A11-poly-fx", "A11-poly-fx-ch",
                                                    "A11-uni8-poly-fx-ch"};
#else /* (the POLY filter asked for is the PARA one: A11 WHOLE, 8 voices, in its place) */
static const char *const B_FORCED_NAME[B_FORCED] = {"idle", "A11-para", "A11-whole", "A11-whole-fx", "A11-whole-fx-ch",
                                                    "A11-uni8-fx-ch"};
#endif
static void bench_patch(int s, p8_patch_t *pt, char *name, int *notes) {
  if (s < 128) {
    *pt = *program_patch(s);
    prog_label(name, s);
    *notes = 8;
    return;
  }
  const int f = s - 128;
  const char *n = B_FORCED_NAME[f];
  int i = 0;
  for (; n[i]; i++) {
    name[i] = n[i];
  }
  name[i] = 0;
  *pt = P8_FACTORY[0][0];
  *notes = f == 0 ? 0 : 8;
  int8_t *v = pt->v;
  v[P8_P_V_MODE] = f == 5 ? 2 : 0; /* poly, or unison of 8 */
  v[P8_P_V_UNIN] = 8;
  v[P8_P_V_VCF] = f >= 2;
  v[P8_P_DOUBLE] = !P8_POLY_VCF && f >= 2 ? 0 : v[P8_P_DOUBLE];
  v[P8_P_DL_ON] = v[P8_P_RV_ON] = f >= 3;
  v[P8_P_DL_TYPE] = 1, v[P8_P_RV_TYPE] = 1;
  v[P8_P_CHORUS] = f >= 4 ? 1 : v[P8_P_CHORUS];
  if (f == 1) {
    v[P8_P_V_VCF] = 0, v[P8_P_DL_ON] = v[P8_P_RV_ON] = 0;
  }
}
/* A16 A43 A58 A34 A82 B41 A37 A86 (bank x 64 + (row - 1) x 8 + column - 1) */
static const uint8_t B_HEAVY[] = {5, 26, 39, 19, 57, 88, 22, 61};
static void bench_step(void) {
  static const int CHORD[8] = {48, 52, 55, 59, 60, 64, 67, 71};
  static int s = -1, phase, notes;
  static uint32_t at;
  static char name[24];
  const uint32_t now = millis();
  const int forced = s >= 128;
  if (s < 0) { /* a pass begins */
    bench_puts("BEGIN PARA-POLY-800 " P8_PR_LABELS " X\n");
    bench_micro();
    s = P8_BENCH == 2 ? 128 : P8_BENCH == 3 ? B_HEAVY[0]
                                            : 0,
    phase = 4, at = now; /* 2: the set-ups only */
  }
  if (phase == 4) { /* the header out before any sound */
    if (bench_r == bench_w && now - at >= 100u) {
      phase = 0;
    }
  } else if (phase == 0) { /* load the sound, play the chord */
    p8_patch_t pt;
    bench_patch(s, &pt, name, &notes);
    ev(EV_ALL_SOUND_OFF, 0, 0);
    while (pendingBusy) {
    }
    pending = pt;
    pendingBusy = 1;
    ev(EV_LOAD, 0, 0);
    for (int i = 0; i < notes; i++) {
      ev(EV_NOTE_ON, CHORD[i], 0);
    }
    at = now, phase = 1;
  } else if (phase == 1 && now - at >= (forced ? 1000u : 300u)) { /* settled: measure from here */
    cpuTake = 1;
    at = now, phase = 2;
  } else if (phase == 2 && now - at >= (forced ? 3000u : 700u) && !cpuTake && cpuN) {
    bench_puts("R "), bench_puts(name), bench_puts(" "), bench_int(notes), bench_puts(" ");
    bench_int((int32_t)(cpuSum / cpuN)), bench_puts(" "), bench_int((int32_t)cpuPeak);
#if P8_PROF /* the sections (without it: the load alone, no timer reads in the engine) */
    const uint32_t budget = profFrames * 544u;
    for (int k = 0; k < PR_N; k++) {
      bench_puts(" ");
      bench_int(budget ? (int32_t)((uint64_t)profSum[k] * 1000u / budget) : 0);
    }
#endif
    bench_puts("\n");
    ev(EV_ALL_SOUND_OFF, 0, 0);
    at = now, phase = 3;
  } else if (phase == 3 && bench_r == bench_w && now - at >= 100u) {
    /* sent while quiet: an overloaded audio() leaves no time for USB */
#if P8_BENCH == 3 /* 3: the heaviest factory sounds, then the set-ups */
    static int hv;
    s = s >= 128 ? s + 1 : ++hv < (int)(sizeof B_HEAVY / sizeof *B_HEAVY) ? B_HEAVY[hv]
                                                                          : 128;
    if (s == B_N) {
      hv = 0;
#else
    if (++s == B_N) {
#endif
      bench_puts("END\n");
      s = -1;
    }
    phase = 0;
  }
  {
    static int shown = -2;
    if (shown != s) {
      shown = s;
      char t[32] = "BENCH ";
      format_int(t + 6, s < 0 ? 0 : s + 1);
      rect(0, 100, SCREEN_W, 20, BLACK);
      text(10, 100, t, WHITE, FONT_SMALL);
    }
  }
  bench_pump();
}
#endif
static int value_of(int c) {
  switch (c) {
    case V_DELAY:
      return S.edit.v[P8_P_DL_ON] ? 1 + S.edit.v[P8_P_DL_TYPE] : 0;
    case V_REVERB:
      return S.edit.v[P8_P_RV_ON] ? 1 + S.edit.v[P8_P_RV_TYPE] : 0;
    case V_GAIN:
      return S.edit.gain;
    case V_TUNE:
      return S.a4;
    case V_TEMPO:
      return S.tempo;
    default:
      return c < P8_NV ? S.edit.v[c] : 0;
  }
}
static void range_of(int c, int *lo, int *hi) {
  switch (c) {
    case V_DELAY:
    case V_REVERB:
      *lo = 0, *hi = 3;
      return;
    case V_GAIN:
      *lo = -240, *hi = 60;
      return;
    case V_TUNE:
      *lo = 4150, *hi = 4650;
      return;
    case V_TEMPO:
      *lo = 20, *hi = 300;
      return;
    default:
      *lo = PARAMS[c].min, *hi = PARAMS[c].max;
  }
}
static void set_patch_value(int slot, int v) {
  S.edit.v[slot] = (int8_t)v;
  ev(EV_SET, slot, v);
}
static void set_value(int c, int v) {
  switch (c) {
    case V_DELAY:
    case V_REVERB: {
      const int on = c == V_DELAY ? P8_P_DL_ON : P8_P_RV_ON;
      if (v > 0) {
        set_patch_value(on + 1, v - 1);
      }
      set_patch_value(on, v > 0);
      break;
    }
    case V_GAIN:
      S.edit.gain = (int16_t)v;
      ev(EV_GAIN, 0, v);
      break;
    case V_TUNE:
      S.a4 = (int16_t)v;
      ev(EV_A4, 0, v);
      break;
    case V_TEMPO:
      S.tempo = (int16_t)v;
      ev(EV_TEMPO, 0, v);
      break;
    default:
      set_patch_value(c, v);
  }
  if (c != V_TUNE && c != V_TEMPO) {
    S.edited = 1;
  }
  dirty = 1;
  dirtyAt = millis();
}
static void format_value(char *s, int c, int v) {
  const char *const *labels = c == V_DELAY ? DLTYPE : c == V_REVERB ? RVTYPE
                                                  : c < P8_NV       ? PARAMS[c].labels
                                                                    : 0;
  if (c == P8_P_DL_TYPE || c == P8_P_RV_TYPE) {
    labels = c == P8_P_DL_TYPE ? DLTYPE + 1 : RVTYPE + 1;
  }
  if (labels) {
    const char *l = labels[v];
    int i = 0;
    for (; l[i]; i++) {
      s[i] = l[i];
    }
    s[i] = 0;
    return;
  }
  if (c == V_GAIN || c == V_TUNE) { /* one decimal */
    int a = v < 0 ? -v : v, i = 0;
    if (c == V_GAIN) {
      s[i++] = v < 0 ? '-' : '+';
    }
    format_int(s + i, a / 10);
    while (s[i]) {
      i++;
    }
    s[i++] = '.';
    s[i++] = (char)('0' + a % 10);
    s[i] = 0;
    return;
  }
  format_int(s, v);
}

/* ---------------------------------------------------------------- the screen */
#define ACCENT RGB(255, 60, 40) /* the Poly-800's red */
#define DIM RGB(110, 110, 110)
#define DARK RGB(40, 40, 40)
#define PANEL RGB(20, 20, 24)

static int cpu_shown = -1;
static uint32_t voices_shown = ~0u;

static void draw_header(void) {
  char s[8];
  const int prog = browse >= 0 ? browse : saving >= 0 ? 128 + saving
                                                      : S.prog;
  const p8_patch_t *pt = browse >= 0 ? program_patch(browse) : saving >= 0 ? &S.user[saving]
                                                                           : &S.edit;
  rect(0, 0, SCREEN_W, 20, saving >= 0 ? ACCENT : PANEL);
  prog_label(s, prog);
  int x = text(4, 2, s, saving >= 0 ? BLACK : ACCENT, FONT_SMALL);
  if (saving >= 0) {
    x = text(x + 8, 2, "SAVE TO? (SAVE)", BLACK, FONT_SMALL);
    return;
  }
  x = text(x + 8, 2, pt->name, browse >= 0 ? DIM : WHITE, FONT_SMALL);
  if (S.edited && browse < 0) {
    text(SCREEN_W - 12, 2, "*", ACCENT, FONT_SMALL);
  }
}
static void draw_tabs(void) {
  const int sec = PAGES[page].sec;
  rect(0, 22, SCREEN_W, 18, BLACK);
  int x = text(4, 23, SEC_NAME[sec], DIM, FONT_SMALL) + 8;
  for (int p = 0; p < NPAGES; p++) {
    if (PAGES[p].sec != sec) {
      continue;
    }
    const int w = text_width(PAGES[p].title, FONT_SMALL) + 8;
    if (p == page) {
      rect(x, 22, w, 18, ACCENT);
    }
    text(x + 4, 23, PAGES[p].title, p == page ? BLACK : WHITE, FONT_SMALL);
    x += w + 2;
  }
}
static void draw_cell(int i) { /* KNOB1-4: 60 x 74 at y 44; SELECT / ALGORITHM: 120 x 56 at y 122 */
  const int c = PAGES[page].c[i];
  const int x = i < 4 ? i * 60 : (i - 4) * 120, y = i < 4 ? 44 : 122, w = i < 4 ? 60 : 120, h = i < 4 ? 74 : 56;
  rect(x, y, w, h, BLACK);
  if (c == V_NONE) {
    return;
  }
  char v[16];
  const char *name = c == V_DELAY ? "DELAY" : c == V_REVERB ? "REVERB"
                                          : c == V_GAIN     ? "GAIN"
                                          : c == V_TUNE     ? "TUNE"
                                          : c == V_TEMPO    ? "TEMPO"
                                                            : PARAMS[c].name;
  int lo, hi, val = value_of(c);
  range_of(c, &lo, &hi);
  format_value(v, c, val);
  if (i >= 4) { /* the encoder's name, then the parameter's */
    int tx = text(x + 4, y + 2, i == 4 ? "SEL" : "ALG", DARK, FONT_SMALL);
    text(tx + 6, y + 2, name, DIM, FONT_SMALL);
  } else {
    text(x + (w - text_width(name, FONT_SMALL)) / 2, y + 2, name, DIM, FONT_SMALL);
  }
  const int big = text_width(v, FONT_BIG) <= w - 4;
  const int font = big ? FONT_BIG : FONT_SMALL;
  const int vy = y + 20 + (big ? 0 : 8);
  text(x + (w - text_width(v, font)) / 2, vy, v, WHITE, font);
  /* the value as a bar */
  const int bx = x + 6, bw = w - 12, by = y + h - 8;
  rect(bx, by, bw, 3, DARK);
  if (hi > lo) {
    rect(bx, by, (val - lo) * bw / (hi - lo), 3, ACCENT);
  }
}
static int deg_x(int rate, int dist) { /* an envelope stage's width on screen: its time, compressed */
  static const uint8_t T[32] = {1, 2, 2, 3, 3, 4, 4, 5, 6, 6, 7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 18, 20, 22, 24, 26, 30, 34, 38, 42, 46, 52, 60};
  return dist ? T[rate & 31] * (dist + 64) / 320 + 1 : 0;
}
static int deg_lvl(int v) { return v <= 24 ? 8 * v : v < 31 ? 192 + 9 * (v - 24)
                                                            : 254; }
static void draw_visual(void) { /* y 182..239: the envelope (ENV), else the voices */
  rect(0, 182, SCREEN_W, 58, BLACK);
  const page_t *pg = &PAGES[page];
  if (pg->sec == SEC_ENV) {
    const int8_t *d = &S.edit.v[pg->c[0]];
    const int y0 = 236, hgt = 50;
    const int b = deg_lvl(d[2]), s = deg_lvl(d[4]);
    int x = 8, px = x, py = y0;
    const int xs[5] = {deg_x(d[0], 255), deg_x(d[1], 255 - b), deg_x(d[3], b > s ? b - s : s - b), 40, deg_x(d[5], s)};
    const int ys[5] = {255, b, s, s, 0};
    for (int k = 0; k < 5; k++) {
      const int nx = px + xs[k], ny = y0 - ys[k] * hgt / 255;
      line(px, py, nx, ny, k == 3 ? DIM : ACCENT);
      px = nx, py = ny;
    }
    voices_shown = ~0u;
    return;
  }
  /* the voices: a box each, lit while its gate is open, with its key */
  static const char *const NOTE[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
  const uint32_t snd = p8_voices_sounding();
  for (int i = 0; i < 8; i++) {
    const int on = snd >> i & 1, x = 4 + i * 29;
    rect(x, 190, 26, 26, on ? ACCENT : DARK);
    const int k = p8_voice_key(i);
    if (on && k >= 0) {
      text(x + (26 - text_width(NOTE[k % 12], FONT_SMALL)) / 2, 195, NOTE[k % 12], BLACK, FONT_SMALL);
    }
  }
  voices_shown = snd;
  cpu_shown = -1;
}
static void draw_cpu(void) { /* "CPU mean/peak%" over the last half second */
  if (PAGES[page].sec != SEC_VOICE || !cpuN || cpuTake) {
    return;
  }
  const int avg = (int)(cpuSum / cpuN / 10), pk = (int)(cpuPeak / 10);
#if P8_PROF
  int pr[PR_N];
  {
    const uint32_t budget = profFrames * 544u; /* ticks() per frame: 24 MHz / 44.1 kHz */
    for (int k = 0; k < PR_N; k++) {
      pr[k] = budget ? (int)((uint64_t)profSum[k] * 100u / budget) : 0;
    }
  }
#endif
  cpuTake = 1;
  if (avg * 1000 + pk == cpu_shown) {
    return;
  }
  cpu_shown = avg * 1000 + pk;
  char s[24] = "CPU ";
  int i = 4;
  format_int(s + i, avg);
  while (s[i]) {
    i++;
  }
  s[i++] = '/';
  format_int(s + i, pk);
  while (s[i]) {
    i++;
  }
  s[i++] = '%', s[i] = 0;
  rect(150, 222, 90, 16, BLACK);
  text(SCREEN_W - 4 - text_width(s, FONT_SMALL), 222, s, pk > 85 ? ACCENT : DIM, FONT_SMALL);
#if P8_PROF /* voices, chains, VCF, chorus, FX: % of the time */
  {
    static const char L[] = P8_PR_LABELS " X"; /* a letter each, spaced */
    char t[64];
    int n = 0;
    for (int k = 0; k < PR_N; k++) {
      t[n++] = L[2 * k];
      format_int(t + n, pr[k]);
      while (t[n]) {
        n++;
      }
      t[n++] = ' ';
    }
    t[n - 1] = 0;
    rect(0, 222, 150, 16, BLACK);
    text(4, 222, t, DIM, FONT_SMALL);
  }
#endif
}
static void draw_all(void) {
  draw_header();
  draw_tabs();
  for (int i = 0; i < 6; i++) {
    draw_cell(i);
  }
  draw_visual();
  cpu_shown = -1;
  draw_cpu();
}

/* detents turned this pass -> steps: a slow turn is 1 a detent, a fast spin up to 4 */
static int accel(int e, int32_t detents) {
  static uint32_t last[ENC_COUNT];
  uint32_t now = millis(), dt = now - last[e];
  if (!detents) {
    return 0;
  }
  last[e] = now;
  return detents * (dt < 25 ? 4 : dt < 60 ? 2
                                          : 1);
}

/* ---------------------------------------------------------------- setup, loop */
void setup(void) {
  if (settings_load(&S, sizeof S) || S.magic != MAGIC) {
    S.magic = MAGIC;
    S.a4 = 4400, S.tempo = 120, S.octave = 0, S.prog = 0, S.edited = 0;
    S.edit = P8_FACTORY[0][0];
    for (int i = 0; i < 64; i++) {
      init_patch(&S.user[i]);
    }
  }
  if (S.octave < -2 || S.octave > 2) {
    S.octave = 0;
  }
  p8_init(1);
  p8fx_init();
  p8_set_a4(S.a4);
  p8_set_tempo(S.tempo * 100);
  pending = S.edit;
  pendingBusy = 1;
  ev(EV_LOAD, 0, 0);
#if FOMA_MIDI_CLOCK
  clock_follow(MIDI_ANY);
#endif
  led_backlight(1);
  clear(BLACK);
  draw_all();
}

void loop(void) {
#if P8_BENCH
  bench_step();
  return;
#endif
  static uint8_t held[KEY_COUNT];
  uint8_t st, d1, d2;

  /* the keys: the same notes as MIDI on a channel of their own */
  const int base = KEY_FIRST_NOTE + 12 * S.octave;
  for (int k = 0; k < KEY_COUNT; k++) {
    if (key_pressed(k)) {
      held[k] = (uint8_t)(base + k);
      setbit(panelHeld, held[k], 1);
      note(held[k], 1);
      midi_send(0x90, held[k], 100);
    }
    if (key_released(k)) {
      setbit(panelHeld, held[k], 0);
      if (!key_still_held(p8_fold_key(held[k]))) {
        note(held[k], 0);
      }
      midi_send(0x80, held[k], 0);
    }
  }
  while (midi_read(&st, &d1, &d2)) {
    midi(st, d1, d2);
  }
#if FOMA_MIDI_CLOCK
  { /* synced MGs: the clock's tempo when one comes, else ours */
    static uint32_t shown;
    uint32_t bpm = clock_bpm();
    if (bpm && bpm / 100 != shown) {
      shown = bpm / 100;
      ev(EV_TEMPO, 0, (int)shown);
    } else if (!bpm && shown) {
      shown = 0;
      ev(EV_TEMPO, 0, S.tempo);
    }
  }
#endif

  /* buttons */
  int redraw = 0;
  for (int b = 0; b < BTN_COUNT; b++) {
    if (!button_pressed(b)) {
      continue;
    }
    if (saving >= 0 && b != BTN_SAVE) { /* any other button: no saving */
      saving = -1;
      draw_header();
    }
    if (b == BTN_OCT_DOWN || b == BTN_OCT_UP) {
      int o = S.octave + (b == BTN_OCT_UP ? 1 : -1);
      if (o >= -2 && o <= 2) {
        S.octave = (int8_t)o;
        dirty = 1, dirtyAt = millis();
      }
    } else if (b == BTN_ARP) {
      holdBtn = !holdBtn;
      sustain(holdBtn);
    } else if (b == BTN_SAVE) {
      if (saving < 0) {
        browse = -1;
        saving = S.prog >= 128 ? S.prog & 63 : 0;
        draw_header();
      } else {
        S.user[saving] = S.edit;
        S.prog = (uint8_t)(128 + saving);
        S.edited = 0;
        saving = -1;
        dirty = 1, dirtyAt = millis();
        draw_header();
      }
    } else {
      for (int s = 0; s < SEC_N; s++) {
        if (SEC_BTN[s] != b) {
          continue;
        }
        if (PAGES[page].sec == s) { /* again: the section's next page */
          int p = page + 1;
          if (p >= NPAGES || PAGES[p].sec != s) {
            p = page;
            while (p > 0 && PAGES[p - 1].sec == s) {
              p--;
            }
          }
          page = p;
        } else {
          page = secPage[s];
        }
        secPage[s] = page;
        redraw = 1;
      }
    }
  }

  /* PRESETS: browse (saving: the U slot) */
  const int32_t pd = encoder(ENC_PRESETS);
  if (pd) {
    if (saving >= 0) {
      saving = (saving + (int)pd + 64 * 8) & 63;
    } else {
      int b = browse >= 0 ? browse : S.prog;
      browse = (b + (int)pd + 192 * 8) % 192;
      browseAt = millis();
    }
    draw_header();
  }
  if (browse >= 0 && millis() - browseAt > 250) { /* it rests: load it */
    const int b = browse;
    browse = -1;
    load_patch(program_patch(b), b);
    redraw = 1;
  }

  /* the six controls of the page */
  static const uint8_t ENC6[6] = {ENC_KNOB1, ENC_KNOB2, ENC_KNOB3, ENC_KNOB4, ENC_SELECT, ENC_ALGORITHM};
  for (int i = 0; i < 6; i++) {
    const int32_t d = encoder(ENC6[i]);
    const int c = PAGES[page].c[i];
    if (!d || c == V_NONE) {
      continue;
    }
    int lo, hi;
    range_of(c, &lo, &hi);
    const int step = c == V_GAIN ? 5 : 1;
    const int v0 = value_of(c);
    int v = v0 + (hi - lo > 20 ? accel(ENC6[i], d) : (int)d) * step;
    v = v < lo ? lo : v > hi ? hi
                             : v;
    if (v != v0) {
      set_value(c, v);
      draw_cell(i);
      for (int j = 0; j < 6; j++) { /* the same parameter twice on a page (chorus) */
        if (j != i && PAGES[page].c[j] == c) {
          draw_cell(j);
        }
      }
      if (PAGES[page].sec == SEC_ENV) {
        draw_visual();
      }
      draw_header();
    }
  }
  if (redraw) {
    draw_all();
  }

  /* LEDs, voices, CPU */
  for (int s = 0; s < SEC_N; s++) {
    led_button(SEC_BTN[s], PAGES[page].sec == s);
  }
  led_button(BTN_OCT_DOWN, S.octave < 0);
  led_button(BTN_OCT_UP, S.octave > 0);
  led_button(BTN_ARP, holdBtn);
  led_button(BTN_SAVE, saving >= 0);
#if FOMA_MIDI_CLOCK
  led_button(BTN_PLAY, beat && clock_bpm());
#endif
  {
    uint32_t lit = 0;
    const uint32_t snd = p8_voices_sounding();
    for (int i = 0; i < 8; i++) {
      const int k = p8_voice_key(i);
      if ((snd >> i & 1) && k - base >= 0 && k - base < KEY_COUNT) {
        lit |= 1u << (k - base);
      }
    }
    for (int k = 0; k < KEY_COUNT; k++) {
      led_key(k, lit >> k & 1);
    }
    if (PAGES[page].sec != SEC_ENV && snd != voices_shown) {
      static uint32_t at;
      if (millis() - at > 40) {
        at = millis();
        draw_visual();
      }
    }
  }
  {
    static uint32_t at;
    if (millis() - at > 500) {
      at = millis();
      draw_cpu();
    }
  }

  /* save when nothing sounds (a flash erase stalls the sound) */
  if (dirty && !p8_voices_sounding() && millis() - dirtyAt > 3000) {
    settings_save(&S, sizeof S);
    dirty = 0;
  }
}
