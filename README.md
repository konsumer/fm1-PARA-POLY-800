# PARA-POLY-800

Firmware for the M-VAVE FM-1, made with [foma](https://github.com/konsumer/foma).

Try it in the browser, and install it on the FM-1 from Chrome or Edge: <https://konsumer.github.io/fm1-PARA-POLY-800/>

[PARA/POLY-800](https://github.com/mtzvfilm/PARA-POLY-800) by mtzvfilm, an 8-voice synth modelled on measurements of a
Korg Poly-800, on the FM-1: its engine (DCOs with the MSM5232's dividers and footages, the CPU envelopes DEG1-3, the
NJM2069 VCF, MG, noise, chorus) and the EX extensions (mono / unison, portamento, spread and drift,
a second MG, delay, reverb), with its two factory banks.

## Playing it

Every page has six controls: **KNOB1-4** and, on the left, **SELECT** and **ALGORITHM** (the screen shows which is
which). A section button jumps to its page; pressed again, to that section's next page.

| Button | Page         | KNOB1                      | KNOB2                | KNOB3     | KNOB4          | SELECT      | ALGORITHM   |
| ------ | ------------ | -------------------------- | -------------------- | --------- | -------------- | ----------- | ----------- |
| HOME   | PANEL        | cutoff                     | res                  | EG int    | MG→DCO         | chorus      | voice mode  |
| SEL    | DCO1, DCO2   | 16'                        | 8'                   | 4'        | 2'             | octave      | wave        |
|        | MIX          | DCO1 lvl                   | DCO2 lvl             | noise     | whole / double | interval    | detune      |
| EDIT   | VCF          | cutoff                     | res                  | EG int    | kbd track      | EG polarity | trigger     |
| ENV    | DEG1-3       | attack                     | decay                | break     | slope          | sustain     | release     |
| LFO    | MG           | freq                       | delay                | DCO       | VCF            | sync        |             |
|        | MG1, MG1 DEP | freq, DCO1                 | delay, DCO2          | wave, VCF | sync, amp      |             |             |
| GLO    | VOICE        | mode                       | filter (para / poly) | porta     | spread         | drift       | preset gain |
|        | UNISON       | voices                     | detune               | width     |                | master tune | tempo       |
| FX     | DELAY        | off / tape / BBD / digital | time                 | feedback  | tone           | mix         | chorus      |
|        | REVERB       | off / plate / hall / cloud | size                 | pre-delay | damping        | mix         | shimmer     |

- **PRESETS**: A11-A88 (PARA/POLY-800's bank), B11-B88 (the EX bank), U11-U88 (yours). **SAVE**, PRESETS to pick a
  U slot, **SAVE** again to store; any other button cancels.
- **OCT- / OCT+**: the keyboard's octave. **ARP**: hold (a sustain pedal).
- **MIDI in** (USB, TRS), as the original: notes on any channel, pitch bend (the Poly-800's measured curve), CC1
  (joystick: MG→DCO), CC64 sustain, CC120 all sound off, CC123 all notes off. A MIDI clock drives synced MGs; without
  one they follow the tempo on the UNISON page. The keys go out over USB MIDI.
- The VOICE page shows the CPU load of the sound over the last half second, mean / worst block (8 voices with
  unison, chorus, delay and reverb is the heaviest case). Over 100 % the sound breaks up. The sound runs on both of the
  chip's cores (foma's `second_core`): the voices, then the chains, half on each; an FM-1 whose second core misreads
  falls back to one.

## The port

The FM-1 has no FPU, so the engine is fixed point. `tools/p800/gen_tables.py` runs the original's formulas and measured
constants once and writes `src/p800_tables.h`; `tools/p800/gen_presets.py` writes the factory banks. Against the
original engine, a held note of every factory sound is within a few tenths of a dB in level and spectrum (sounds
with S&H or strong drift differ by their random sequence). What differs, for the chip:

- 44.1 kHz instead of 2x oversampling (band-limited edges at their exact sub-sample time, 8 zero crossings)
- pitch, MGs and levels every 16 samples; the sub-microsecond edge timing (16' lead, duty) is left out
- delay and reverb at half rate on 16-bit lines, the delay up to 1 s (the original 2 s; no factory sound uses more
  than 0.72 s)
- the VCF's second solve a sample uses the last sample's stage gains (`-DP8_VCF_ONEPASS=0`: two solves): within
  0.27 dB of two solves in 99.9 % of frames and third-octave bands, where the engine matches the Poly-800 within 0.6 dB
- one VCF for all the voices, as on the Poly-800: the EX's POLY filter (a VCF a voice) is left out, and its sounds
  play through the one filter. Eight NJM2069 models at once are more than the FM-1 can run (128 % to 207 % on the
  factory sounds that use it). `-DP8_POLY_VCF=1` brings it back, with DOUBLE at 4 voices as on the Poly-800
- a silent filter (its voices quiet and its output under 1/4 of a 16-bit step for 0.25 s) rests until a voice sounds
  again (`-DP8_PARA_REST=0`: it runs always)

On the FM-1 every factory sound plays an 8-note chord under 100 % (the worst 92 %, the mean 62 %, idle 13 %). Sounding
voices skip their footages between edges and settled voices sleep (the same output, bit for bit); the engine is built
at `-O2` (firmware.json).

## Develop

Only Docker is needed:

```sh
./fm1 dev          # http://localhost:8000: the emulator, the installer, the rescue; rebuilds when you save
./fm1 build        # build/para-poly-800-VERSION.fwsc
```

To see where the time goes, build with `"cflags": {"src/*.c": ["-DP8_PROF=1"]}` in firmware.json: the VOICE page
then shows each part's share of the time, as the first core sees it (V voices (DEGs, DCO edges), N footage lines,
HP, noise and dips, F its VCFs, C mix and chorus, K control (MGs, cutoffs), X delay and reverb). `-DP8_PROF=2` adds
the first core's DEGs (D), lines (L), HP and dips (H) and the noise pass (P). `tools/bench.py` builds a test
firmware that plays every preset and reports the load over USB MIDI.

The firmware is in `src/`; what it can call is in [platform/fm1.h](platform/fm1.h). Name, version and package
identity: [firmware.json](firmware.json). The rules of the chip (no floats, keep `audio()` short, ...) are in
[foma's README](https://github.com/konsumer/foma#the-rules-of-the-chip).

Every push to `main` publishes the emulator and the installer to GitHub Pages (Settings → Pages → Source: GitHub
Actions); a tag (`v0.2`) also makes a release with the `.fwsc`.

Installing firmware is at your own risk. If the FM-1 does not start, hold OCT- while switching it on (the USB rescue),
then install from the page.

## License

GPL-3.0-only. Credits and third-party parts: [LICENSING.md](LICENSING.md).
