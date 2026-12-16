# Fourier-sound

**Writing the simplest programs:** read microphone samples and turn them into graphics with the fewest executable bytes and runtime dependencies possible. Investigate the phone's **hardware abstraction layer (HAL)** and work toward a genuinely **libc-free** path. This is a research target, **not** a current implementation claim. [Minimal microphone/HAL experiment](docs/minimal-microphone-hal.md).

Voice- and sensor-driven visual mathematics on phones. The working design is **phyphox-like acquisition with Wegert-style complex-function output**: expose phone hardware through small replaceable interfaces, decompose the sample stream, construct a complex object, and draw it. Android AAudio is the present microphone backend, not direct vendor HAL access.

## First reference experiment

Owen Maresh / diproton: [q-series visualization](https://www.youtube.com/watch?v=NcqSDIGU02I)

Maresh drives a complex q-series visualization from his voice through an FFT. See [docs/diproton-q-series.md](docs/diproton-q-series.md).

## Do not identify Fourier analysis with FFT

The FFT is one efficient algorithm for a finite Fourier transform. It should not define the mathematics or the software boundary.

Terence Tao's short article [Fourier Transform](https://www.math.ucla.edu/~tao/preprints/fourier.pdf), written for *The Princeton Companion to Mathematics*, begins with even/odd decomposition and then generalizes the same idea to rotational harmonics for the cyclic group of roots of unity. That is the right conceptual starting point for this project: a transform decomposes an object according to symmetry; FFT is one implementation for one particular decomposition.

See [docs/harmonic-decomposition.md](docs/harmonic-decomposition.md).

## Pipeline

```text
phone hardware
    ↓
acquisition source / output sink
    ↓
framing and normalization
    ↓
decomposition / transform
    ↓
mathematical construction
    ↓
complex field / geometry
    ↓
Wegert-style renderer
```

Each boundary must remain replaceable.

Examples:

- input: microphone, accelerometer, later other phone sensors;
- output: speaker, later other actuators;
- decomposition: direct DFT, FFT, even/odd decomposition, cyclic-character decompositions, wavelets or other experiments;
- mathematical construction: Maresh-style lacunary q-series, dynamical systems such as Fatou/Julia constructions, or other maps;
- rendering: phase/domain coloring following Elias Wegert.

## Hardware depth

Hardware support should allow several depths side by side:

1. generic Android native interface;
2. lower-level Linux/PCM or kernel-facing interface;
3. SoC/device-specific paths.

The application should depend on the small generic acquisition/sink contract, not directly on Android APIs. Deeper implementations can replace the backend without changing the mathematics. The reusable Android/native boundary belongs alongside the work in [isomorphisms/android-NDK](https://github.com/isomorphisms/android-NDK).

See [docs/architecture.md](docs/architecture.md).

## Native microphone → Fourier → graphics

The current `android/voice_main.c` connects the **live** Android AAudio
microphone interface to a bounded PCM buffer, framed samples, Fourier
coefficients, a complex-field construction, and Wegert-style coloring on the
native window. The separate `android/native_main.c` remains the simpler
microphone acceptance program. Both are native-only Android applications
without application DEX; neither is presently libc-free.

Fourier Voice v13 opens at 1/4×. The ring shows the full rectangle
at 1/32×, with real coordinates from −14.08 to 14.08 and imaginary
coordinates from −28.16 to 28.16. Drag to pan or pinch to zoom.
Tap a point to center it and double the magnification. Near an edge
the view stops at the edge of that rectangle. Use − and + for factors
of two through 32×. Tap the number or double-tap the field for 1×.

Tap the bottom meter to switch from green (original complex coefficients)
to blue (strong magnitudes). Blue plots real, positive magnitudes at least
8% of the windowed RMS and at least 0.0005 in normalized FFT units.
This deliberately discards phase and weak bins. It is a separate polynomial.
The bars always measure the original sound. Tap again to restore green.
Both views work while paused.

Pause stops the microphone and holds the 1,024 samples behind the last
picture. The plot and both meters use that frame while you navigate.
Play starts fresh capture. Leaving the app clears the hold.

The polynomial has zero constant term. Near the origin a term such as
`c₁z` often dominates. Scaling the coordinates by a positive number leaves
that term's phase unchanged. Around the unit circle, several powers
can contribute at once. Far outside, even a faint high-frequency bin
can dominate through its high power of z. A louder copy of the same
samples scales the polynomial and preserves its phase colors.

Florence Nightingale's 1890 recording supplies a deterministic **offline** movie
example, not proof of microphone or HAL access. The goal is real, physically
accepted microphone → pixels, then smaller executable code and a studied HAL
boundary. Do not infer on-device acceptance from the source build or movie.

Run `make test ICK=/path/to/ick` for host checks. See the [smallest-program experiment](docs/minimal-microphone-hal.md),
[audio implementation](docs/audio-input.md), [Android display path](docs/android-rendering.md),
and [physical acceptance](docs/acceptance.md).

## References

- [phyphox audio spectrum](https://phyphox.org/experiment/audio-spectrum/) — microphone blocks analyzed with a Fourier transform.
- [phyphox hardware input format](https://phyphox.org/docs/file-format/input/) — sensors and microphone represented as input sources.
- [phyphox supported sensors](https://phyphox.org/sensors/) — microphone and sensors as inputs; speaker as an output.
- [phyphox Android source](https://github.com/phyphox/phyphox-android).
- Terence Tao, [Fourier Transform](https://www.math.ucla.edu/~tao/preprints/fourier.pdf).
- Elias Wegert, [Phase Plots of Complex Functions: a Journey in Illustration](https://arxiv.org/abs/1007.2295).
