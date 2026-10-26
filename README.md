# QindaHear

Native Linux microphone sound amplifier for listening to speech and surroundings.
Selects the Razer Seiren Mini when present and prefers an available headphone output.
Monitoring always starts stopped. The initial listening gain is conservative; choose
headphones, start listening and raise Listening volume gradually.

## Controls

- Microphone amplification from −12 to +36 dB; output volume and a permanent digital
  sample-peak ceiling from −30 to −1 dBFS, including during original comparison.
- RNNoise speech noise reduction with dry/wet strength, rumble/high-frequency filters,
  and 50/60 Hz hum notches with two harmonics. RNNoise can remove environmental
  sounds as well as noise; use Natural surroundings or disable it to preserve those.
- Ten-band shared EQ and separate ten-band left/right ear EQ, plus ear gain trims.
- Compressor threshold, ratio, attack, release, makeup; optional automatic gain
  that does not increase in silence; optional soft noise gate.
- Four factory presets, named custom presets, validated JSON import/export, saved
  device choices and settings. Presets do not change devices or mute state.
- Live output spectrum, input/output peak meters, speech activity, compression,
  automatic-gain amount, stream gap/queue counters and approximate path latency.
- 20/40/80 ms requested output buffers, pinned devices, bounded queues and a startup
  fade. Removed/suspended devices stop monitoring rather than switching to speakers.

Ctrl+Space starts/stops, M mutes, B compares the original signal and Escape stops.
Original comparison retains output volume, ear trims, peak ceiling and the fixed
processing delay. It bypasses the rest of the processing.

All processing is local. No audio recording, uploads, network service or autostart.
The app does not modify system default devices, microphone hardware gain or system
volume. A digital ceiling does not establish headphone sound pressure or guarantee
a particular listening level. Bluetooth output can add significant latency; wired
headphones are preferable when immediate monitoring matters.

## Build and checks

Dependencies: Qt 6 Widgets, libpulse (including PipeWire's PulseAudio server), RNNoise,
FFTW3 single precision. Install software only through Portage. The configured system
MAKEOPTS must be preserved. For a direct development build, read it using
`portageq envvar MAKEOPTS` and pass the equivalent job/load limits to Ninja.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
# Use the actual configured limits; this machine currently reports -j24 -l24.
ninja -C build -j24 -l24
ctest --test-dir build --output-on-failure
```

The DSP regression covers gain, shared/per-ear EQ, frequency filters, compression,
gate, hum notch, automatic-gain bounds/silence, finite samples under extreme gain,
the permanent output ceiling, mute, original comparison and actual neural noise
reduction. The offscreen UI check exercises factory presets and rejects malformed
settings. `qindahear --devices` lists exact device names. `qindahear --probe INPUT
OUTPUT` opens both selected devices for three seconds with output **muted**, checks
that capture frames are processed and closes them. It does not write settings.

## Signal path

48 kHz mono float capture → high/low pass and optional hum notches → RNNoise with
10 ms dry-path alignment → input/automatic gain → shared EQ → gate → compressor →
makeup/output gain → independent ear EQ and trims → linked stereo peak limiter →
mute → stereo playback. Audio is handled on a dedicated thread using libpulse's
asynchronous stream API; the GUI never handles audio buffers. The audio ring is
bounded to 60 ms and retains recent audio after a stall. Each run recreates all
processor state. Latency includes server timing, queue length and a conservative
20 ms processing/packet allowance; it is an estimate rather than acoustic measurement.

Configuration: `~/.config/Qinda/QindaHear.conf`. No automatic listening on launch.

License: GPL-3.0-or-later.
