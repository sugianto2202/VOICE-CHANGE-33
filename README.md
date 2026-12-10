# Voice Changer for OBS Studio

A real-time voice changer audio filter for **OBS Studio 33
(Windows x64)**. Add it as a Filter on your microphone — no extra app,
no virtual audio driver, no background process.

Full documentation in Indonesian: [`README_ID.md`](README_ID.md).

> ⚠️ **No Windows `.dll` is included in this repo yet.** The DLL is
> produced by building — easiest way: push this repo to GitHub and
> download the Windows x64 artifact from the **Actions** tab
> (see `README_ID.md`, "Cara mendapatkan DLL").
>
> **OBS 33 only:** this project is now built against the OBS 33.0.3
> SDK (Visual Studio 2026 + Windows SDK 26100). The old DLL built
> against OBS 31.1.1 did not show up in OBS 33.0.1 — delete it and
> install the new OBS 33 build in
> `C:\ProgramData\obs-studio\plugins\obs-voice-changer\`
> (DLL directly next to `data/`, no `bin\64bit` anymore).
> The legacy `%APPDATA%\obs-studio\plugins\...\bin\64bit\` location
> still loads in OBS 33 but is flagged Legacy and stops loading
> in OBS 34. CI builds Windows x64 only (see `README_ID.md`).

## Engine v2: WSOLA (replaces the delay-line)

The v1 delay-line pitch shifter (2 grains + Hann, 20 ms window)
sounded robotic on human speech no matter the preset (+9/+6, +3/+3,
+1/−4 all failed): fixed-position grain cuts every 20 ms created
periodic discontinuities — a strong subharmonic at F0/2 (measured
0.24 at +9, 0.06 at +3) and a metallic/grainy character, made worse
by AM robot modulation and dry+wet mixing.

The v2 engine is **WSOLA (Waveform Similarity Overlap-Add)**:
pitch × r = time-stretch × r (same pitch) then resample r× faster
(pitch × r, duration back to normal). Each grain is positioned by
cross-correlation against the natural continuation of the previous
grain, then overlap-added with a Hann window — so grain joins follow
the waveform phase. No phase blurring (unlike a phase vocoder), no
arbitrary cuts (unlike the delay-line). Formants shift with pitch
(tape-like), which is what makes a voice sound small/cute. No AM,
no echo.

Measured on this Linux VM (see `README_ID.md` for the full table):
sine 440 Hz → Cute Droid **523 Hz** (was ~488 Hz), Chipmunk
**698 Hz** (was ~653 Hz); speech-like 180 Hz → Cute Droid
**214 Hz** (old engine measured 119 Hz — autocorrelation locked
onto the subharmonic); subharmonic ratio **0.001–0.002** (was
0.06–0.24); no added tremolo. Latency ~61 ms (measured by noise
cross-correlation), CPU ~1.8% of one core (stereo 48 kHz).

Signalsmith Stretch (STFT phase vocoder) and PSOLA were evaluated
and deliberately **not** used: the phase vocoder causes metallic
ringing on speech and needs a 120 ms block + C++ dependencies;
PSOLA needs robust pitch detection. No third-party DSP library is
vendored here — pure C, no FFT, no AI. This is still DSP, not an
AI voice conversion like CapCut's, so it will not be 1:1 identical
— but it is far closer and far more natural than the delay-line.

## Presets (only 3)

- **Cute Droid**, CapCut-style (+3 pitch, +3 formant, no AM) —
  cute, squeaky, natural. Measured from the user's own CapCut
  video: original ~180 Hz → CapCut ~210 Hz = +3 semitones.
- **Chipmunk / Anak Kecil** (+8 pitch, +4 formant).
- **Custom (manual)**: Pitch −12…+12 semitones, Formant −12…+12
  (spectral tilt — not true spectral formant shifting, see
  `README_ID.md`), Mix 0–100%, Gain −12…+12 dB, Grain 40/60/80 ms.

Old presets (Normal, Suara Berat, Robot, Alien, Deep Voice) and the
Robot / Cute Droid AM / Echo toggles were removed in v2. Slider
changes apply immediately, no OBS restart needed. Pitch 0 +
Formant 0 is a clean passthrough.

## Build

Windows (Visual Studio 2026 + Windows SDK 26100 + CMake + Git):

```powershell
cmake --preset windows-x64
cmake --build --preset windows-x64 --config RelWithDebInfo
```

Or push to GitHub — `.github/workflows/build.yml` builds Windows x64
only and uploads the artifact. DSP-only test (no OBS needed):

```bash
gcc -std=c17 -Wall -Wextra -O2 -I src src/dsp.c tests/test_dsp.c -lm -o /tmp/test_dsp
/tmp/test_dsp   # 140 checks, 0 failures on this VM
```

## License

GPLv2 (see `LICENSE`). Based on the official
[obs-plugintemplate](https://github.com/obsproject/obs-plugintemplate).
