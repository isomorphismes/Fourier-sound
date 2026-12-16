# Fourier Voice 14, GPU build

The source under test is e8e6bad2dda8939ea0377fbf72866040630a2f57.
It descends from PR 32 and the v13 wide zoom work. Only the GPU variant
is v14. The separate CPU comparison build is still v13.

## Using the display

The app opens at 1/4×. Tap the meter to toggle the blue magnitude view.
Tap a point to center it at twice the scale. Drag to pan or pinch about
the midpoint. The top controls select 1/32×, halve the scale, reset,
double the scale and pause or resume the microphone. A double tap resets.
Long press the field for at least 600 ms and release to switch between
stabilized and original coefficients. Pause first to compare the same
input. The rings during quiet input are spaced by 0.125 in the complex
plane, providing a scale even with no signal.

## What changes

A 1024-sample window at 48 kHz spans 21.33 ms. The app takes the newest
window at display time. A sinusoid generally starts each window at a
different phase. Hue follows phase even when the magnitude is tiny.
Lightness depends on the fractional part of log10 magnitude, so a factor
of ten in amplitude can give exactly the same color. At small radii a
weak low-order term can overwhelm much stronger higher powers.

The GPU retains the complete Hann FFT. Live bars show the original
magnitudes for bins 1 through 23, with an independent broadband peak.
A second buffer holds the display polynomial. Its first phase reference
is the strongest displayed bin. Thereafter a single rotation aligns the
new spectrum to the previous display by complex correlation. This leaves
relative phases unchanged during rotation. A taper attenuates weak
terms, then each new high-confidence window contributes 32 percent to
the displayed coefficients. This averaging can blur attacks. It cannot
freeze an arbitrary harmonic waveform with one rotation.

The strongest displayed bin must carry at least 3 percent of positive
non-Nyquist power and clear an absolute magnitude of 0.00025. Visibility
ramps to full at 8 percent and 0.001. A dominant first bin suppresses
the view. Confidence fades toward quiet over several frames. Raw mode
bypasses these choices. A low voice, a breathy sound or a weak partial
may be suppressed. A pitched fan or a whistle can pass. Actual wind and
automatic gain on the phone were not measured. No microphone gain,
audio preset or input samples are changed.

## Repeating the measurements

Use the gpu-reference-test make target with VOICE_SINGING_F32 pointing
to mono 48000 Hz little-endian float PCM. For the recorded example use
Karissa Hobbs, Let's Go Fishin' (CC BY-NC-SA 4.0), from
[librosa/data](https://github.com/librosa/data/tree/d151e0470d92f6bd3c8822e0f255e4376bdf6184/audio),
Karissa_Hobbs_-_Lets_Go_Fishin.hq.ogg, SHA-256
85901bde0bc5f2cad28acb83487ccf99bd6908d7359f1a449fd799d8bebb3319.
Decode with FFmpeg using -ac 1 -ar 48000 -f f32le. The test reads
30–40 seconds, including accompaniment. No audio is redistributed.

Local host run with ICK operators transliterated for GCC and Mesa
llvmpipe GLES 3.2. Each entry is mean absolute byte change per RGB
channel in the central 128 rows over consecutive windows at a 1600
sample hop. Motion measures visual change, not accuracy or voice quality.

| Input | Original | Stabilized |
|---|---:|---:|
| Silence | 0 | 0 |
| Uniform noise, amplitude 0.003 then 0.3 | 38.127 | 0 |
| 45 Hz rumble | 60.281 | 0 |
| 187.5 Hz | 43.586 | 0 |
| 220 Hz | 49.263 | 0.056 |
| 220 Hz plus uniform noise | 49.110 | 1.013 |
| Fixed phase, amplitude alternating 0.01 and 0.3 | 5.538 | 2.716 |
| Song, 300 windows | 38.865 | 24.744 |

The comparison requires byte-identical FFT readback and meter pixels
between modes. A separate check requires return to quiet within 12
silent frames. Removing the two radius divisions while retaining the
zoom label failed the field-only pixel check. Removing onInputEvent
registration failed the simulated looper check. Host tests cannot
establish physical input routing, GPU driver support or installation.
