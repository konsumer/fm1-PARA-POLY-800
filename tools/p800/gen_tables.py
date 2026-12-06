#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate src/p800_tables.h: every table and constant of the PARA/POLY-800 engine, in fixed point.

The FM-1 has no FPU, so nothing of the engine's math can run there in floating point. The original engine
(mtzvfilm/PARA-POLY-800, engine/p800_dco.h and p800_fx.h) builds its tables from formulas at construction;
here the same formulas run once, on the computer, and come out as integer tables at 44.1 kHz.

  python3 tools/p800/gen_tables.py      (writes src/p800_tables.h)
"""

import math
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FS = 44100.0  # the FM-1's rate; the engine runs at it (the original runs at 2x the host rate)
FS2 = FS / 2  # delay and reverb run at half rate (memory)
CR = 16  # control rate: pitch, MGs, levels every 16 samples
PI = math.pi
Q30 = 1 << 30
Q24 = 1 << 24
Q16 = 1 << 16
Q15 = 1 << 15

# ---------------------------------------------------------------- measured constants (p800_dco.h)
DIV_A = 301.0
KEY_LO, KEY_HI = 36, 84
EPS_LOW = 0.07
OFF_TAU = 0.000108
BEND_TAU = 0.015
CUBIC = -0.0108
GAIN_SQ = [[-21.792, -21.359, -21.194, -21.033], [-21.426, -21.036, -20.797, -20.638]]
GAIN_SAW = [[-14.152, -19.693, -25.567, -31.318], [-13.370, -18.920, -24.698, -30.596]]
CH_DEV = [
  [[+0.054, +0.104, +0.144, +0.043], [+0.026, -0.007, +0.088, +0.130], [-0.039, +0.022, -0.113, -0.079], [-0.041, -0.118, -0.119, -0.094]],
  [[-0.045, +0.048, -0.069, -0.051], [-0.020, -0.063, -0.020, -0.029], [+0.014, -0.038, -0.003, +0.013], [+0.052, +0.053, +0.092, +0.068]],
]
BUS_SQ = [[0, 0, -0.017, -0.084, -0.094], [0, 0, -0.018, -0.089, -0.093], [0, 0, -0.021, -0.092, -0.096], [0, 0, -0.025, -0.094, -0.100]]
BUS_SAW = [[0, 0, -0.025, -0.034, -0.044], [0, 0, -0.040, -0.089, -0.117], [0, 0, -0.058, -0.137, -0.173], [0, 0, -0.077, -0.207, -0.250]]
LV_S, LV_L0, LV_K, LV_C, LV_FLOOR = 0.03977, 4.22031, 0.62402, 0.05816, 0.00216
BEND_K = [-64, -48, -32, -24, -16, -12, -8, -4, -2, 0, 2, 4, 8, 12, 16, 24, 32, 48, 63]
BEND_C = [-699.8, -528.3, -357.9, -274.9, -192.2, -151.1, -108.7, -58.3, -23.8, 1.1, 31.4, 63.8, 124.4, 180.8, 234.3, 332.9, 424.7, 602.3, 756.8]
DIP_AMP, DIP_AMP_F0, DIP_AMP_EXP, DIP_DT = 0.0110, 65.0, -0.186, 4e-6
DIP_W = [[0.6, 1.0, 1.0, 1.0], [1.15, 0.65, 0.65, 0.65]]
DIP_TH = [[0.391, 0.358, 0.324, 0.322], [0.339, 0.339, 0.340, 0.343]]
DIP_TH_W = 0.006
DIP_TZ = 46
DIP_TAIL_F0, DIP_TAIL_EXP = 130.0, 0.657
# fmt: off
DIP_K = [0.0000, -0.4055, -0.4055, -0.4055, -0.4510, -0.5123, -0.5752, -0.6402, -0.7078, -0.7773, -0.8473, -0.9160, -0.9807, -1.0390, -1.0884, -1.1272, -1.1544, -1.1698, -1.1745, -1.1702, -1.1594, -1.1448, -1.1293, -1.1153, -1.1046, -1.0981, -1.0957, -1.0963, -1.0980, -1.0979, -1.0933, -1.0811, -1.0585, -1.0236, -0.9753, -0.9134, -0.8386, -0.7529, -0.6586, -0.5590, -0.4572, -0.3564, -0.2597, -0.1694, -0.0874, -0.0148, 0.0480, 0.1010, 0.1450, 0.1807, 0.2092, 0.2315, 0.2487, 0.2616, 0.2708, 0.2769, 0.2803, 0.2814, 0.2804, 0.2776, 0.2736, 0.2686, 0.2633, 0.2580, 0.2531, 0.2490, 0.2457, 0.2434, 0.2420, 0.2412, 0.2407, 0.2403, 0.2398, 0.2390, 0.2379, 0.2366, 0.2353, 0.2344, 0.2341, 0.2347, 0.2364, 0.2393, 0.2431, 0.2476, 0.2522, 0.2564, 0.2595, 0.2609, 0.2601, 0.2568, 0.2510, 0.2428, 0.2326, 0.2210, 0.2088, 0.1967, 0.1855, 0.1759, 0.1684, 0.1633, 0.1607, 0.1605, 0.1623, 0.1657, 0.1702, 0.1752, 0.1803, 0.1851, 0.1891, 0.1923, 0.1944, 0.1955, 0.1954, 0.1943, 0.1920, 0.1886, 0.1841, 0.1783, 0.1712, 0.1630, 0.1536, 0.1434, 0.1325, 0.1215, 0.1107, 0.1007, 0.0920, 0.0852, 0.0806, 0.0785, 0.0790, 0.0821, 0.0876, 0.0951, 0.1042, 0.1144, 0.1251, 0.1359, 0.1463, 0.1559, 0.1644, 0.1714, 0.1770, 0.1809, 0.1830, 0.1833, 0.1819, 0.1786, 0.1736, 0.1670, 0.1590, 0.1497, 0.1397, 0.1292, 0.1187, 0.1089, 0.1001, 0.0929, 0.0875, 0.0843, 0.0834, 0.0846, 0.0878, 0.0926, 0.0986, 0.1052, 0.1121, 0.1187, 0.1247, 0.1299, 0.1341, 0.1374, 0.1398, 0.1414, 0.1425, 0.1432, 0.1436, 0.1437, 0.1436, 0.1431, 0.1422, 0.1406, 0.1383, 0.1352, 0.1313, 0.1266, 0.1213, 0.1156, 0.1099, 0.1044, 0.0995, 0.0954, 0.0923, 0.0903, 0.0895, 0.0898, 0.0911, 0.0932, 0.0959, 0.0990, 0.1023, 0.1036, 0.1046, 0.1053, 0.1054, 0.1049, 0.1037, 0.1017, 0.0987, 0.0948, 0.0899, 0.0842, 0.0776, 0.0706, 0.0633, 0.0561, 0.0494, 0.0435, 0.0387, 0.0350, 0.0325, 0.0312, 0.0308, 0.0308, 0.0311, 0.0311, 0.0306, 0.0294, 0.0275, 0.0248, 0.0217, 0.0186, 0.0159, 0.0140, 0.0132, 0.0139, 0.0160, 0.0193, 0.0237, 0.0284, 0.0330, 0.0367, 0.0390, 0.0395, 0.0379, 0.0343, 0.0288, 0.0219, 0.0143, 0.0068, 0.0000]
# fmt: on
VCF_L = [6.8573565, 7.7269255, 0.4697015, -0.4015591, 10.0011533, 13.6151742]
VCF_G = [0.2408599, 50.2214971, 0.5004423]
VCF_K = [0.2305686, 2.0589824, 0.0500008]
VCF_FC_SCALE = 1.012
VCF_OTA_DRIVE = 0.45
P_RLPF, P_RLPQ = 60700.0, 0.3520
P_HP2F, P_HP2Q, P_HP1F = 10.7900, 0.4323, 21.6533
LINE_Q = [0.025, 0.012]
FOOT_HP = [[8.1938, 2.3809, 0.0, 0.0], [7.64, 1.70, 0.0, 0.0]]
DEG_TICK, DEG_TAU, DEG_LON, DEG_LOFF, DEG_LEAK_DB = 5.29e-3, 4.3e-3, 9.5e-3, 7.0e-3, -87.7
DEG_G = [10.61, 2.0776, -0.2355, -0.06594]
MG_UNIT, MG_LP, MG_DELAY = 0.36912, 13.05, 0.0853
MG_N = [1, 2, 3, 4, 6, 8, 11, 14, 17, 21, 25, 30, 36, 43, 52, 62]
MG_DC = [0.0, 12.5, 26.0, 38.3, 52.2, 63.9, 76.2, 86.9, 99.9, 110.0, 120.8, 130.7, 142.1, 152.4, 162.1, 171.6]
MG_VCF_LP = 20.0
EG3_UP, EG3_DN, MG_VCF_STEP = [7.9362, 0.9339], [-7.9857, 3.3561], 7.5
VCF_CMIN = -18.5
NOISE_A = 0.25678
CH_DLY, CH_DEPTH, CH_RATE, CH_WET, CH_R = 3.65e-3, 2.25e-3, 0.60, 0.803, -0.863
CH_HP, CH_HP_Q, CH_LP, CH_LP1 = 41.0, 0.56, 4300.0, 4000.0
CH_TH, CH_EXP = -26.0, 0.11
MG_SYNC_BEATS = [16, 8, 4, 2, 4.0 / 3, 1.5, 1, 2.0 / 3, 0.75, 0.5, 1.0 / 3, 0.375, 0.25, 1.0 / 6, 0.125, 1.0 / 12]


# ---------------------------------------------------------------- formulas (as in p800_dco.h)
def divider(pc):
  return int(math.floor(DIV_A * 2.0 ** ((9 - pc) / 12.0) + 0.5))


def note_freq_8ft(note, a4):
  pc = note % 12
  octv = (note - pc) // 12 - 5
  return a4 * DIV_A / divider(pc) * 2.0**octv


def detune_factor(k):
  return 1.0 if k == 0 else 1.0 - 2.0 ** (k - 1) / 256.0


def level_lin(L):
  return LV_S * LV_K * math.log1p(math.exp((L - LV_L0) / LV_K)) * (1 - LV_C * (L / 31) * (L / 31))


def level_gain(L):
  g = level_lin(L) / level_lin(31)
  return math.sqrt(g * g + LV_FLOOR * LV_FLOOR)


def bend_cents(msb, depth=1.0):
  m = msb - 64
  if m <= BEND_K[0]:
    return depth * BEND_C[0]
  for i in range(1, len(BEND_K)):
    if m <= BEND_K[i]:
      return depth * (BEND_C[i - 1] + (BEND_C[i] - BEND_C[i - 1]) * (m - BEND_K[i - 1]) / (BEND_K[i] - BEND_K[i - 1]))
  return depth * BEND_C[-1]


def bessel_i0(x):
  s = t = 1.0
  for k in range(1, 50):
    t *= (x / (2 * k)) * (x / (2 * k))
    s += t
  return s


def deg_amp(E):
  x = (E - DEG_G[0]) / (254.0 - DEG_G[0])
  if x <= 0:
    return 0.0
  return x ** DEG_G[1] * math.exp(DEG_G[2] * (E / 254.0 - 1)) * 10.0 ** (DEG_G[3] / 20)


def mg_rate(v):
  return MG_UNIT * MG_N[v]


def eg3_k(ei, pol):
  if ei <= 0:
    return 0.0
  return max(0.0, EG3_UP[0] * ei + EG3_UP[1]) if pol else -max(0.0, -(EG3_DN[0] * ei + EG3_DN[1]))


def vcf_fc(c):
  x = c / 99.0
  l2 = VCF_L[0] + x * (VCF_L[1] + x * (VCF_L[2] + x * VCF_L[3]))
  fe, fm = 2.0**l2, math.exp(VCF_L[4])
  return VCF_FC_SCALE * fe / (1 + (fe / fm) ** VCF_L[5]) ** (1 / VCF_L[5])


def vcf_k(res):
  w = VCF_K[2]
  return VCF_K[0] * w * math.log1p(math.exp((res - VCF_K[1]) / w))


def spread_pat(k):
  x = k * 0.6180339887498949 + 0.3141592653589793
  x -= math.floor(x)
  return math.sqrt(3.0) * (2 * x - 1)


def biquad(b, a, fs, f0):
  """Biquad::set: analog b(s)/a(s), bilinear, prewarped at f0 -> b0 b1 b2 a1 a2. A first-order b(s)/a(s) (b[0] = a[0]
  = 0) comes out first order (b2 = a2 = 0): the same response without the pole and zero at z = -1 that cancel"""
  w0 = 2 * PI * min(f0, 0.45 * fs)
  k = w0 / math.tan(w0 / (2 * fs))
  if b[0] == 0 and a[0] == 0:
    A0 = a[1] * k + a[2]
    return [(b[1] * k + b[2]) / A0, (b[2] - b[1] * k) / A0, 0.0, (a[2] - a[1] * k) / A0, 0.0]
  B0 = b[0] * k * k + b[1] * k + b[2]
  B1 = 2 * b[2] - 2 * b[0] * k * k
  B2 = b[0] * k * k - b[1] * k + b[2]
  A0 = a[0] * k * k + a[1] * k + a[2]
  A1 = 2 * a[2] - 2 * a[0] * k * k
  A2 = a[0] * k * k - a[1] * k + a[2]
  return [B0 / A0, B1 / A0, B2 / A0, A1 / A0, A2 / A0]


# ---------------------------------------------------------------- output
out = []


def q(x, scale):
  return int(math.floor(x * scale + 0.5))


def const(name, value, comment=""):
  out.append(f"#define {name} {value}{'  /* ' + comment + ' */' if comment else ''}")


def table(ctype, name, values, comment="", per=12):
  if comment:
    out.append(f"/* {comment} */")
  shape = []
  v = values
  while isinstance(v, list):
    shape.append(len(v))
    v = v[0]

  def body(v, ind):
    if not isinstance(v[0], list):
      return ",".join(("\n" + ind if i % per == 0 else " ") + str(x) for i, x in enumerate(v)) + "\n" + ind[:-2]
    return ",".join("\n" + ind + "{" + body(r, ind + "  ") + "}" for r in v) + "\n" + ind[:-2]

  dims = "".join(f"[{n}]" for n in shape)
  out.append(f"static const {ctype} {name}{dims} = {{{body(values, '  ')}}};")


def coefs(name, c, comment):
  """biquad coefficients, Q30 (b0 b1 b2 a1 a2)"""
  table("int32_t", name, [q(x, Q30) for x in c], comment, per=5)


out.append("/* SPDX-License-Identifier: GPL-3.0-or-later */")
out.append("/* Generated by tools/p800/gen_tables.py from the formulas and measured constants of PARA/POLY-800's engine")
out.append(" * (mtzvfilm/PARA-POLY-800, engine/p800_dco.h, p800_fx.h). Do not edit: change the generator. */")
out.append("#ifndef P800_TABLES_H")
out.append("#define P800_TABLES_H")
out.append("#include <stdint.h>")
out.append("")
const("P8_FS", int(FS))
const("P8_CR", CR, "control rate: every 16 samples")

# ---- pitch
table(
  "uint32_t",
  "P8_INC16",
  [q(note_freq_8ft(k, 440.0) / 2 / FS * 2**32, 1) for k in range(128)],
  "16' phase step per sample (2^32 = a cycle), DCO octave MID, A4 = 440 Hz: MSM5232 dividers",
  per=6,
)
table("int16_t", "P8_A4C", [q(1200 * math.log2((4150 + i) / 10 / 440.0), 16) for i in range(501)], "master tune 415.0..465.0 Hz -> cents x 16")
table("uint32_t", "P8_EXP2", [q(2.0 ** (i / 256), Q30) for i in range(257)], "2^(i/256), Q30")
table("int32_t", "P8_DETC", [q(1200 * math.log2(detune_factor(k)), 256) for k in range(4)], "DCO2 detune (pulse removal) as cents, Q8")
table("int32_t", "P8_BENDC", [q(bend_cents(m), 256) for m in range(128)], "pitch bend MSB -> cents (measured curve), Q8")
const("P8_TOP_INC", q(440.0 * 2.0 ** ((108 - 69) / 12.0) * 1.0005 / FS * 2**32, 1), "C8 (x 1.0005): footages above it fold an octave")
table("int32_t", "P8_SPREAD", [q(spread_pat(k), Q16) for k in range(16)], "voice spread pattern, rms 1, Q16")

# ---- level, envelopes
table("int32_t", "P8_LV", [q(level_gain(L), Q24) for L in range(32)], "DCO level law, Q24")
table("int32_t", "P8_DEGAMP", [q(deg_amp(min(E, 255)), Q24) for E in range(257)], "VCA law of the DEG (E = 255 - U), Q24")
const("P8_DEG_LEAK", q(10 ** (DEG_LEAK_DB / 20), Q24), "the tone leaking while a key is held, Q24")
const("P8_DEG_TICK_Q8", q(DEG_TICK * FS, 256), "the DEG tick, samples Q8")
const("P8_DEG_LON", q(DEG_LON * FS, 1), "note-on reaches the CPU, samples")
const("P8_DEG_LOFF", q(DEG_LOFF * FS, 1), "note-off reaches the CPU, samples")
const("P8_DEG_TICKS", q(DEG_TICK * FS, 1), "one tick, whole samples")
const("P8_A_DEG", q(1 - math.exp(-1.0 / (DEG_TAU * FS)), Q30), "DEG DAC smoothing (4.3 ms), Q30")
const("P8_A_OFF", q(math.exp(-1.0 / (OFF_TAU * FS)), Q30), "gate close, Q30")
const("P8_A_LVL", q(1 - math.exp(-CR / (0.005 * FS)), Q30), "level smoothing (5 ms) per control step, Q30")
const("P8_A_BEND", q(1 - math.exp(-CR / (BEND_TAU * FS)), Q30), "bend CV smoothing per control step, Q30")
const("P8_PED", q(EPS_LOW / (1 - EPS_LOW), Q24), "note-on pedestal, Q24")
const("P8_CUBIC", q(CUBIC, Q24), "after the level control, Q24")
table(
  "int32_t",
  "P8_FGAIN",
  [
    [
      [
        [
          [q((2 * 10 ** (((GAIN_SAW if w else GAIN_SQ)[g][f] + CH_DEV[g][ch][f] + (BUS_SAW if w else BUS_SQ)[f][n]) / 20)), Q24) for n in range(5)]
          for f in range(4)
        ]
        for ch in range(4)
      ]
      for g in range(2)
    ]
    for w in range(2)
  ],
  "footage gain (unipolar swing) [wave][group][channel][footage][footages on], Q24",
  per=5,
)
table("int32_t", "P8_LINEQ", [q(LINE_Q[0], Q24), q(LINE_Q[1], Q24)], "square law of the high-passed footage lines [square, saw], Q24")

# ---- BLEP
Z, OVS = 8, 64
N = 2 * Z * OVS + 1
beta, i0b = 9.0, bessel_i0(9.0)
h = []
for i in range(N):
  t = (i - Z * OVS) / OVS
  x = t / Z
  w = bessel_i0(beta * math.sqrt(max(0.0, 1 - x * x))) / i0b if abs(x) <= 1 else 0
  h.append((1.0 if i == Z * OVS else math.sin(PI * t) / (PI * t)) * w)
tot = sum(h)
s = 0.0
r = []
for i in range(N):
  s += h[i]
  r.append((s - 0.5 * h[i]) / tot - (1.0 if i >= Z * OVS else 0.0))
r.append(0.0)
const("P8_BLEP_Z", Z, "band-limited step: zero crossings each side")
const("P8_BLEP_OVS", OVS, "table points per sample")
table("int16_t", "P8_BLEP", [q(v, Q15) for v in r], "BLEP residual (Kaiser-windowed sinc at Nyquist), Q15")

# ---- fixed path, footage lines
w2 = 2 * PI
lines = [(0, 0), (0, 1), (1, 0), (1, 1)]  # [wave][footage] lines with their own high-pass
foot = []
for wv, f in lines:
  fc = FOOT_HP[wv][f]
  foot.append([q(x, Q30) for x in biquad([0, 1, 0], [0, 1, w2 * fc], FS, max(fc, 1.0))])
table("int32_t", "P8_FOOTHP", foot, "footage line high-pass (square 16', 8', saw 16', 8'), first order, Q30", per=5)
coefs("P8_HP2", biquad([1, 0, 0], [1, w2 * P_HP2F / P_HP2Q, w2 * w2 * P_HP2F * P_HP2F], FS, P_HP2F), "fixed path HP2 (10.8 Hz, Q .43), Q30")
coefs("P8_HP1", biquad([0, 1, 0], [0, 1, w2 * P_HP1F], FS, P_HP1F), "fixed path HP1 (21.7 Hz), Q30")
rlp_pre = P_RLPF if P_RLPF <= 0.45 * FS else 0.35 * FS
coefs("P8_RLP", biquad([0, 0, w2 * w2 * P_RLPF * P_RLPF], [1, w2 * P_RLPF / P_RLPQ, w2 * w2 * P_RLPF * P_RLPF], FS, rlp_pre), "top end after the VCF, Q30")

# ---- dips
table("int16_t", "P8_DIPK", [q(v, 1 << 14) for v in DIP_K] + [0], "large-step dip kernel, 4 us grid, Q14")
const("P8_DIP_N", len(DIP_K))
const("P8_DIP_TZ", DIP_TZ)
const("P8_DIP_STEP", q(1.0 / FS / DIP_DT, 256), "kernel grid steps per sample, Q8")
const("P8_DIP_LAG", q(32e-6 / DIP_DT, 256), "VCF group delay at cutoff 99, grid Q8")
table("int32_t", "P8_DIP_TH", [[q(v, Q24) for v in row] for row in DIP_TH], "dip threshold zone centre [group][channel], Q24", per=4)
table("int32_t", "P8_DIP_W", [[q(v, 4096) for v in row] for row in DIP_W], "dip trigger weights [wave][footage], Q12", per=4)
const("P8_DIP_THW", q(DIP_TH_W, Q24), "half width of the switch zone, Q24")


def f16_of(n):
  return 440.0 * 2.0 ** ((n - 69) / 12.0)


table("int32_t", "P8_DIPAMP", [q(DIP_AMP * (max(f16_of(n), 1.0) / DIP_AMP_F0) ** DIP_AMP_EXP, Q24) for n in range(128)], "dip amplitude by the 16' note, Q24")
table(
  "int32_t", "P8_DIPTS", [q((min(max(f16_of(n), 1.0), 518.0) / DIP_TAIL_F0) ** DIP_TAIL_EXP, 4096) for n in range(128)], "dip tail scale by the 16' note, Q12"
)

# ---- VCF
CUT_LO, CUT_STEPS = -19, 8
CUT_N = (141 - CUT_LO) * CUT_STEPS + 1
const("P8_CUT_LO", CUT_LO, "VCF tables start at this cutoff")
const("P8_CUT_N", CUT_N, "VCF table size (1/8 cutoff steps)")
g_tab, gain_tab = [], []
for i in range(CUT_N + 1):
  c = CUT_LO + min(i, CUT_N - 1) / CUT_STEPS
  fc = min(vcf_fc(c), 0.45 * FS)
  g = math.tan(PI * fc / FS)
  g_tab.append(q(g / (1 + g), Q30))
  gain_tab.append(q(10 ** (-VCF_G[0] / (1 + math.exp((c - VCF_G[1]) / VCF_G[2])) / 20), Q24))
table("int32_t", "P8_VCFG", g_tab, "OTA stage coefficient g / (1 + g), g = tan(pi fc / fs), by cutoff (1/8 steps), Q30", per=8)
table("int32_t", "P8_VCFGAIN", gain_tab, "passband gain by cutoff, Q24", per=8)
table("int32_t", "P8_VCFK", [q(vcf_k(r), Q24) for r in range(16)], "resonance feedback k, Q24")
table("int32_t", "P8_EG3K", [[q(eg3_k(e, p), Q16) for e in range(16)] for p in range(2)], "DEG3 -> cutoff steps at E3 = 1 [polarity][intensity], Q16", per=8)
const("P8_VCF_CMIN", q(VCF_CMIN, Q16), "lower limit of the summed cutoff, Q16")
const("P8_MG_VCF_STEP", q(MG_VCF_STEP, Q16), "cutoff steps per MG depth unit, Q16")
const("P8_OTA_DRIVE", q(VCF_OTA_DRIVE, Q16), "OTA differential input scale, Q16")
const("P8_A_CUT", q(1 - math.exp(-1.0 / (0.004 * FS)), Q30), "cutoff / resonance smoothing (4 ms), Q30")
table("int32_t", "P8_SQRT1P", [q(math.sqrt(1 + i / 4.0), Q16) for i in range(258)], "sqrt(1 + y), y = i / 4, Q16")
const("P8_NOISE_A", q(NOISE_A * math.sqrt(0.5), Q24), "noise source, Q24 (x sqrt(1/2): the original makes it at 2x rate, its decimator keeps half the power)")

# ---- MG
table("uint32_t", "P8_MGINC", [q(mg_rate(v) / FS * 2**32, 1) for v in range(16)], "MG phase step per sample")
table("int32_t", "P8_MGDC", [q(c, 256) for c in MG_DC], "MG -> DCO peak cents, Q8")
table("int32_t", "P8_MGBEATS", [q(b, Q16) for b in MG_SYNC_BEATS], "synced MG: beats a cycle, Q16")
const("P8_A_MGP", q(1 - math.exp(-2 * PI * MG_LP * CR / FS), Q30), "MG pitch path smoothing (13 Hz) per control step, Q30")
const("P8_A_MGV", q(1 - math.exp(-2 * PI * MG_VCF_LP * CR / FS), Q30), "MG VCF path smoothing (20 Hz) per control step, Q30")
const("P8_MG_DELAY", q(MG_DELAY * FS, 1), "MG delay per step, samples")

# ---- voice extensions
table("int32_t", "P8_PORTA", [Q30] + [q(math.exp(-CR / (FS * 0.008 * 1.65 ** (v - 1))), Q30) for v in range(1, 11)], "portamento decay per control step, Q30")
T = 256 / FS
ac, av = math.exp(-T / 60.0), math.exp(-T / 8.0)
const("P8_DRIFT_AC", q(ac, Q30))
const("P8_DRIFT_SC", q(math.sqrt(1 - ac * ac), Q30))
const("P8_DRIFT_AV", q(av, Q30))
const("P8_DRIFT_SV", q(math.sqrt(1 - av * av), Q30))
table("int32_t", "P8_RSQRT", [Q24] + [q(1 / math.sqrt(n), Q24) for n in range(1, 9)], "1 / sqrt(n), Q24")
table("int16_t", "P8_COS", [q(math.cos(i / 256 * PI / 2), Q15 - 1) for i in range(257)], "cos over a quarter turn, Q15")

# ---- chorus (host rate)
const("P8_CH_DLY", q(CH_DLY * FS, Q16), "chorus delay, samples Q16")
const("P8_CH_DEPTH", q(CH_DEPTH * FS, Q16), "chorus sweep, samples Q16")
const("P8_CH_INC", q(CH_RATE / FS * 2**32, 1), "chorus triangle phase step")
const("P8_CH_WET", q(CH_WET, Q24))
const("P8_CH_R", q(CH_R, Q24))
const("P8_CH_ATT", q(1 - math.exp(-1 / (0.005 * FS)), Q30))
const("P8_CH_REL", q(1 - math.exp(-1 / (0.060 * FS)), Q30))
const("P8_CH_TH_L2", q(CH_TH / 20 * math.log2(10), 256), "compander threshold, log2 Q8")
const("P8_CH_EXP", q(CH_EXP, Q16), "compander slope, Q16")
wh = w2 * CH_HP
coefs("P8_CHHP", biquad([1, 0, 0], [1, wh / CH_HP_Q, wh * wh], FS, CH_HP), "chorus wet high-pass, Q30")
coefs("P8_CHLP1", biquad([0, 0, w2 * w2 * CH_LP * CH_LP], [1, w2 * CH_LP, w2 * w2 * CH_LP * CH_LP], FS, CH_LP), "chorus BBD low-pass 2nd order, Q30")
coefs("P8_CHLP2", biquad([0, 0, w2 * CH_LP], [0, 1, w2 * CH_LP], FS, CH_LP), "chorus BBD low-pass 1st order, Q30")
coefs("P8_CHLP3", biquad([0, 0, w2 * CH_LP1], [0, 1, w2 * CH_LP1], FS, CH_LP1), "chorus low-pass 1st order 4 kHz, Q30")

# ---- output and FX (p800_fx.h, para_core.cpp), delay and reverb at half rate
table("int16_t", "P8_TANH", [q(math.tanh(i / 64.0), Q15 - 1) for i in range(258)], "tanh(x), x = i / 64 (0..4), Q15")
const("P8_FS2", int(FS2), "delay and reverb rate")
const("P8_DL_MAX", int(1.0 * FS2), "longest delay: 1 s (the original: 2 s)")
table("int32_t", "P8_DLT", [q(min(0.01 * 200.0 ** (v / 99), 1.0) * FS2, 256) for v in range(100)], "delay time 0..99 -> samples at half rate, Q8")
tone = []
for t in range(3):
  row = []
  for v in range(100):
    u = v / 99
    raw = 1500 * 6.0**u if t == 0 else 900 * 5.0**u if t == 1 else 2500 * 7.0**u
    row.append(q(1 - math.exp(-2 * PI * min(raw, 0.45 * FS2) / FS2), Q30))
  tone.append(row)
table("int32_t", "P8_DLTONE", tone, "delay tone one-pole [tape, bbd, digital][0..99], Q30", per=10)
const("P8_FX_A", q(1 - math.exp(-1 / (0.008 * FS2)), Q30), "FX control smoothing (8 ms), Q30")
const("P8_FX_HP", q(1 - math.exp(-2 * PI * 120.0 / FS2), Q30), "delay feedback high-pass (120 Hz), Q30")
const("P8_DL_GLIDE0", q(1 - math.exp(-4.0 / FS2), Q30))
const("P8_DL_GLIDE1", q(1 - math.exp(-20.0 / FS2), Q30))
const("P8_WOW_TAPE", q(0.55 / FS2 * 2**32, 1))
const("P8_WOW_BBD", q(0.3 / FS2 * 2**32, 1))
const("P8_FLUTTER", q(5.8 / FS2 * 2**32, 1))
const("P8_RV_INHP", q(1 - math.exp(-2 * PI * min(140.0, 0.45 * FS2) / FS2), Q30))
const("P8_RV_INLP", q(1 - math.exp(-2 * PI * min(9500.0, 0.45 * FS2) / FS2), Q30))
const("P8_RV_TANKHP", q(1 - math.exp(-2 * PI * min(110.0, 0.45 * FS2) / FS2), Q30))
const("P8_RV_K", q(FS2 / 29761.0, Q16), "reverb: paper delay lengths -> samples at half rate, Q16")
table("int32_t", "P8_DBGAIN", [q(10 ** ((d - 240) / 200), Q24) for d in range(301)], "preset gain -24.0..+6.0 dB (0.1 dB steps) -> Q24", per=8)
const("P8_A_GAIN", q(1 - math.exp(-1 / (0.005 * FS)), Q30), "output gain smoothing (5 ms), Q30")

out.append("")
out.append("#endif")
(ROOT / "src" / "p800_tables.h").write_text("\n".join(out) + "\n")
print("wrote src/p800_tables.h")
