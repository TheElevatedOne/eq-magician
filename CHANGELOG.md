# Changelog

## Unreleased

* New: `eqmctl stepped`, a stepped-sine distortion measurement. It plays one tone per step, finds the delay from a
  chirp at the start and reports THD, THD+N, noise and the harmonics for each tone, as a table or CSV. Steps go
  over frequency (`--start --end --ppo`) or over level at one frequency (`--level-sweep --freq --from-level --step`).
* New: shell completions for `eqmctl` and `eq-magician` (bash, zsh, fish), installed with the program.
* Tests: the PipeWire and PulseAudio stream code now runs in `ctest`, through a null sink in a private PipeWire
  that knows no hardware (`tests/private-pipewire.sh`, `tests/loopback-test.sh`). Both backends return a sweep at
  the played level, flat within 0.05 dB.

## 0.1.0

First release.

* Log sweep measurements with repetitions, multi-input capture, and loopback or acoustic timing reference.
* Frequency and phase response with fractional-octave, psychoacoustic, variable and ERB smoothing; IR windows
  with an optional frequency dependent window; minimum and excess phase; group delay.
* Harmonic distortion (H2–H9, THD), impulse, step and ETC views, RT60 (EDT, T20, T30, Topt, C50, C80, D50,
  centre time) in octave and third-octave bands, spectrogram and waterfall.
* EQ: target curves with bass boost, tilt, roll-offs and house curves, automatic parametric EQ, editable filters,
  export to Equalizer APO, CamillaDSP, EasyEffects, PipeWire filter-chain, miniDSP, GraphicEQ and generic text.
* SPL meter with A/C/Z weighting and SPL calibration, signal generator, RTA with THD and THD+N readout.
* Alignment tool, trace arithmetic, vector/dB/RMS averages, room simulator with room modes.
* Audio through native PipeWire, PulseAudio or PortAudio, plus a simulated room for tests and demos.
* Headphones window in the style of squig.link:
  * browse squig.link / CrinGraph databases (online or a local folder) and overlay headphones and IEMs
  * targets from the site or a file, with tilt, bass and treble adjustment
  * normalisation at a frequency or by level; raw, compensated and baseline views
  * L, R, average or both channels, with a channel imbalance warning
  * AutoEQ to the target and EQ export
* `eqmctl` command line tool for all of the above, including `hp-list`, `hp-show`, `hp-autoeq` and `hp-import`.
* `eq-magician --self-test DIR` clicks through the GUI offscreen with the simulated audio backend (run by `ctest`).
