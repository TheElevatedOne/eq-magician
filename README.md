# EQ Magician

![Static Badge](https://img.shields.io/badge/CLAUDE-VIBECODED?style=for-the-badge&logo=claude&label=VIBECODED&labelColor=%23333333&color=%23de7356)

<p align="center"><img src="packaging/icons/hicolor/scalable/apps/eq-magician.svg" alt="EQ Magician icon: a frequency response curve over a flat target" width="128"></p>

A native room acoustics measurement, analysis and EQ program for Linux, Windows and macOS, written in C++
with GTK 3. It covers the same job as Room EQ Wizard (REW): measure loudspeakers and rooms with a log sweep,
look at the response, decay and distortion, and generate EQ filters for your EQ software.

EQ Magician is an independent program. It contains no code from REW and is not affiliated with it. All features
are included; nothing is locked behind a licence.

![Main window with the SPL & Phase view of a simulated room measurement](docs/screenshots/main-spl.png)

## List of Contents

- **[Parts](#parts)**
- **[Features](#features)**
- **[Requirements](#requirements)**
- **[Building](#building)**
- **[Quick start](#quick-start)**
  - [GUI](#gui)
  - [Command line](#command-line)
- **[Audio devices](#audio-devices)**
- **[Headphones](#headphones)**
- **[Calibration](#calibration)**
- **[Settings](#settings)**
- **[File formats](#file-formats)**
- **[Testing](#testing)**
- **[Known limitations](#known-limitations)**
- **[License](#license)**

## Parts

| Part | Binary / file | Use it for |
|---|---|---|
| GUI | `eq-magician` | measuring, graphs, EQ, SPL meter, RTA, generator |
| Command line tool | `eqmctl` | scripted measurements, analysis, auto EQ, file conversion ([reference](docs/CLI.md)) |
| Engine | `eqmcore`, `eqmaudio` (static libraries) | the DSP and audio code shared by both |

## Features

- **Measurement**: log sweeps of 64k–4M samples, repeated and averaged, from any output channel. Several input
  channels are recorded at once, each becoming its own measurement. Time zero comes from the IR peak, an
  electrical loopback channel or an acoustic reference chirp.
- **Frequency response**: SPL and phase, fractional-octave smoothing from 1/1 to 1/48, psychoacoustic, variable
  and ERB smoothing. Left/right IR windows with five shapes plus an optional frequency dependent window.
  Minimum phase, excess phase and group delay.
- **Room analysis**: EDT, T20, T30, Topt, C50, C80, D50 and centre time per octave or third-octave band
  (Schroeder integration with Lundeby noise compensation). Also spectrogram and waterfall (CSD) views.
- **Distortion**: H2–H9 and THD separated from the sweep's impulse response. The test suite checks the second
  harmonic level within 0.5 dB.
- **Stepped sine** (`eqmctl stepped`): one steady tone per step, each analysed on its own: THD, THD+N, noise and
  H2-H9 against frequency, or against level at one frequency. For loopback tests of a DAC, an amplifier or an
  interface, where a sweep's harmonics drown in noise. The analysis reads -52.0 dB and -70.0 dB harmonics to
  0.05 dB in the tests and has its own floor under -150 dB.
- **EQ**: a target curve with level, bass boost, tilt, speaker roll-offs and house curve files, plus automatic
  parametric EQ (greedy placement, then Levenberg-Marquardt) with limits for boost, cut, Q and filter count.
  Filters can be edited by hand. Export to Equalizer APO, CamillaDSP, EasyEffects, a PipeWire filter-chain module,
  miniDSP biquads, GraphicEQ (Wavelet) and generic text.
- **Live tools**: SPL meter (A/C/Z, fast/slow, Leq, max, peak) with SPL calibration, signal generator (sine,
  square, white, pink, periodic pink, sweep, tone burst) and RTA (up to 128k FFT, four windows, averaging, peak
  hold, THD and THD+N readout).
- **Headphones**: compare headphones and IEMs from any squig.link site (1437 models on `squig.link` itself) or
  a local CrinGraph-style folder. Use the site's targets or your own, adjust tilt, bass and treble, view the
  curves raw, compensated or relative to a baseline, and AutoEQ to the target.
- **Tools**: alignment tool for subwoofer/speaker integration with automatic delay and polarity, trace arithmetic
  (A+B, A−B, A×B, A/B, |A|/|B|, 1/A, merge), vector/dB/RMS averages, and a room simulator that shows room modes.
- **Audio**: native PipeWire streams with one-to-one channel mapping and sink monitors as inputs, PulseAudio,
  PortAudio for Windows (WASAPI) and macOS (CoreAudio), and a simulated room so you can try it without hardware.
- **Speed**: on a 16-thread desktop a 256k sweep is deconvolved in about 0.1 s. A full frequency response takes
  3 ms, a 30-slice waterfall 2 ms and RT60 in 23 bands 3 ms (`eqmctl bench`). Heavy views are computed on worker
  threads, so the GUI does not freeze.

| | |
|---|---|
| ![RT60 view: decay times per octave band and a table of EDT, T20, T30, clarity](docs/screenshots/main-rt60.png) | ![Distortion view: fundamental, H2–H5 and THD](docs/screenshots/main-distortion.png) |
| ![Spectrogram of a room impulse response](docs/screenshots/main-spectrogram.png) | ![Waterfall (CSD) below 500 Hz](docs/screenshots/main-waterfall.png) |
| ![EQ window with target, automatic filters and predicted response](docs/screenshots/tool-eq.png) | ![RTA showing a 1 kHz tone through the simulated room, with THD readout](docs/screenshots/tool-rta.png) |

![Headphones window: two IEMs from squig.link against the Harman IE 2019 target, with AutoEQ](docs/screenshots/tool-headphones.png)

## Requirements

- A C++17 compiler (GCC 9+, Clang 10+ or MSVC 2019+) and CMake 3.16+
- FFTW 3, libsndfile and nlohmann-json; libcurl (optional) to download squig.link databases
- GTK 3.22+ for the GUI
- Audio, any of:
  - Linux: PipeWire 0.3.40+ (`libpipewire-0.3`) and/or PulseAudio (`libpulse`); works against pipewire-pulse too
  - Windows and macOS: PortAudio v19
- A measurement microphone and an audio interface for real measurements. A USB microphone (UMIK-1/2) works as an
  input device.

## Building

```sh
# Arch:   sudo pacman -S base-devel cmake gtk3 fftw libsndfile nlohmann-json libpipewire libpulse portaudio curl
# Debian: sudo apt install build-essential cmake pkg-config libgtk-3-dev libfftw3-dev libsndfile1-dev \
#                          nlohmann-json3-dev libpipewire-0.3-dev libpulse-dev portaudio19-dev libcurl4-openssl-dev
# Fedora: sudo dnf install gcc-c++ cmake gtk3-devel fftw-devel libsndfile-devel json-devel \
#                          pipewire-devel pulseaudio-libs-devel portaudio-devel libcurl-devel
cmake -S . -B build
cmake --build build -j
ctest --test-dir build        # unit tests and the offscreen GUI self test, no audio hardware needed
sudo cmake --install build    # eq-magician, eqmctl, desktop file and icon
```

CMake reports which audio backends it found (`-- Audio backends: sim;pipewire;pulse;portaudio`). Turn parts off
with `-DEQM_BUILD_GUI=OFF`, `-DEQM_WITH_PIPEWIRE=OFF`, `-DEQM_WITH_PULSE=OFF`, `-DEQM_WITH_PORTAUDIO=OFF` or
`-DEQM_BUILD_TESTS=OFF`. Without libcurl (`-DEQM_WITH_CURL=OFF`) the Headphones window reads local folders only.

On Windows, build with MSYS2 (`mingw-w64-ucrt-x86_64-{gtk3,fftw,libsndfile,nlohmann-json,portaudio,cmake}`). On
macOS, use Homebrew (`brew install gtk+3 fftw libsndfile nlohmann-json portaudio cmake pkg-config`).

## Quick start

### GUI

1. Run `eq-magician`. To look around first, run `eq-magician --demo`: it starts with two measurements from the
   simulated room.
2. Open **Preferences** and pick the audio system, output device, input device and sample rate. Add the
   microphone calibration file if you have one.
3. Open **Measure** (<kbd>Ctrl</kbd>+<kbd>M</kbd>). Pick the output channel and input channel(s), then press
   **Check levels**. Aim for an input peak between −20 and −6 dBFS, then press **Start measuring**.
4. Look at the result in the tabs: **SPL & Phase**, **All SPL**, **Distortion**, **Impulse**, **Step**,
   **Group Delay**, **RT60**, **Spectrogram**, **Waterfall**.
5. Open **EQ** (<kbd>Ctrl</kbd>+<kbd>E</kbd>), set the match range (20–200 Hz for room modes) and press
   **Match response to target**. Then export the filters for your EQ software.
6. Save the session with <kbd>Ctrl</kbd>+<kbd>S</kbd> (`.eqm`).

In every graph, scroll to zoom the frequency or time axis. <kbd>Ctrl</kbd>+scroll zooms the level axis and
<kbd>Shift</kbd>+scroll moves it. Drag to pan, right-drag to zoom into a box, and double-click to reset. Drop
`.eqm`, `.txt` or `.wav` files on the window to open them.

### Command line

```sh
eqmctl devices                                   # list devices of the default backend
eqmctl measure -o room.eqm --timing loopback     # sweep, impulse response, saved in room.eqm
eqmctl rt60 room.eqm                             # decay times per octave band
eqmctl autoeq room.eqm --format apo -o eq.txt    # automatic EQ as an Equalizer APO config
```

More examples and the full option list are in [docs/CLI.md](docs/CLI.md).

## Audio devices

| Backend | Platforms | Notes |
|---|---|---|
| `pipewire` | Linux | Native streams. Each stream channel links to the same device channel (`stream.dont-remix`). It asks the graph for your sample rate (`node.rate`). Inputs named **Monitor of …** record what an output plays. |
| `pulse` | Linux | PulseAudio, or PipeWire through pipewire-pulse. Channels are mapped by index, without remixing. |
| `portaudio` | Windows, macOS, Linux | WASAPI/MME/ASIO on Windows, CoreAudio on macOS, ALSA/JACK on Linux. |
| `sim` | all | Output 1 drives a speaker in a 5.2 × 4.1 × 2.6 m simulated room heard by input 1. Output 2 is wired to input 2 (loopback). Output 3 is a second speaker. |

`auto` (the default) uses PipeWire when its daemon answers, then PulseAudio, then PortAudio.

For a loopback timing reference, connect a spare output to a spare input with a cable. Then choose **Loopback**
in the measurement window with those channel numbers. The sweep plays on both outputs, and time zero becomes the
electrical arrival, so the measured delay is the acoustic distance. Interfaces with a hardware loopback input
(for example the Scarlett's "Loopback/Monitor" source) work without a cable.

## Headphones

**Tools → Headphones** (<kbd>Ctrl</kbd>+<kbd>H</kbd>) works like a squig.link graph tool:

1. Enter a squig.link site (default `https://squig.link/`, or `https://<reviewer>.squig.link/`) or a local
   folder, and press **Load**. The database lists brands and models. Type in the search box to filter, and
   double-click a model to add it to the graph.
2. Pick a **Target**: one listed in the site's `config.js`, **Flat**, or **File…** for your own `freq dB` file.
   **Tilt**, **Bass** (low shelf at 105 Hz) and **Treble** (high shelf at 2.5 kHz) adjust it.
3. Choose the smoothing and the normalisation: a level at a frequency (default 60 dB at 500 Hz) or the mean
   level from 100 Hz to 10 kHz. The display can be **Raw**, **Compensated** (minus the target) or **Baseline**
   (relative to one of the headphones). Channels can be the L+R average, left, right or both.
4. Under **On the graph** each headphone has a colour, a level offset, **Hide** and **AutoEQ**. A ⚠ marks a
   channel imbalance above 3 dB.
5. **AutoEQ** fits up to 8 filters (20 Hz–12 kHz, Q ≤ 4, shelves allowed) to the target. **Save…** exports the
   filters in any EQ format, with the preamp set so nothing clips. **To session** adds the headphone and its EQ
   to the main window.

You can also add measurements from the session, or import your own `Name L.txt` / `Name R.txt` files. The same
works without the GUI: `eqmctl hp-list`, `hp-show`, `hp-autoeq` and `hp-import` ([docs/CLI.md](docs/CLI.md)).
Downloads are cached in `~/.cache/eq-magician/web`, so a database you have opened also works offline.

## Calibration

- **Microphone and sound card files**: text files with `frequency dB [phase]` lines. They are applied to new
  measurements. Headers like the UMIK's `"Sens Factor =-1.378dB"` are read.
- **SPL**: open the **SPL Meter**, play a calibrator (94 or 114 dB) or pink noise measured with a reference
  meter, press **Start**, then **Calibrate…** and enter the true level. From then on, measurements, the SPL meter
  and the RTA read in dB SPL. Without SPL calibration, levels are dBFS: a 0 dBFS peak sine reads 0 dB.

## Settings

The GUI and `eqmctl` read `settings.ini`, which the GUI creates when it closes:

| Platform | Path |
|---|---|
| Linux | `$XDG_CONFIG_HOME/eq-magician/settings.ini` (default `~/.config/eq-magician/settings.ini`) |
| Windows | `%APPDATA%\eq-magician\settings.ini` |
| macOS | `~/Library/Application Support/eq-magician/settings.ini` |

| Section / key | Default | Meaning |
|---|---|---|
| `audio/backend` | `auto` | `auto`, `pipewire`, `pulse`, `portaudio` or `sim` |
| `audio/output`, `audio/input` | empty (default device) | device ids as listed by `eqmctl devices` |
| `audio/rate` | `48000` | sample rate |
| `sweep/start_hz`, `sweep/end_hz` | `10`, `24000` | sweep range |
| `sweep/length` | `262144` | sweep length in samples |
| `sweep/level_dbfs` | `-12` | sweep peak level |
| `sweep/repetitions` | `1` | sweeps averaged per measurement |
| `sweep/output_channel`, `sweep/inputs` | `1`, `1` | channels (inputs: comma separated list) |
| `sweep/timing` | `none` | `none`, `loopback` or `acoustic` |
| `sweep/ref_input`, `sweep/ref_output` | `2`, `2` | timing reference channels |
| `calibration/mic`, `calibration/soundcard` | empty | calibration file paths |
| `calibration/spl_offset_db` | `nan` | dBFS → dB SPL offset, `nan` = not calibrated |
| `analysis/left_window`, `analysis/left_ms` | `hann`, `125` | default left IR window |
| `analysis/right_window`, `analysis/right_ms` | `tukey0.25`, `500` | default right IR window |
| `analysis/fdw`, `analysis/fdw_cycles` | `false`, `15` | frequency dependent window |
| `rta/fft`, `rta/window` | `32768`, `blackman-harris` | RTA defaults |
| `headphones/location` | `https://squig.link/` | database the Headphones window opens |

## File formats

| File | Read | Write |
|---|---|---|
| Session `.eqm` (JSON; impulse responses as base64 float32) | yes | yes |
| Frequency response text (`freq dB [phase]`, REW style `*` comments, `.txt` `.frd` `.csv`) | yes | yes |
| Impulse response audio (WAV, FLAC, AIFF; one measurement per channel) | yes | WAV (32-bit float) |
| EQ filters: generic / Equalizer APO text | yes | yes |
| EQ filters: CamillaDSP, EasyEffects, PipeWire filter-chain, miniDSP, GraphicEQ | – | yes |
| House curve (`freq dB` lines) | yes | – |

## Testing

`ctest --test-dir build` runs four tests. `eqmtests` makes 139 checks covering:

- FFT
- biquad and Butterworth design, A/C weighting against IEC 61672
- sweep deconvolution, smoothing, group delay
- the full measurement pipeline on the simulated room (loopback and acoustic timing)
- harmonic distortion levels, RT60 on a synthetic decay
- auto EQ, EQ export/import, session round trip, trace arithmetic, alignment, calibration files, RTA/SPL meter
- squig.link `phone_book.json` variants, `config.js` targets, and headphone curve maths and AutoEQ

`eq-magician-selftest` runs `eq-magician --self-test DIR`. It goes through 57 GUI steps, clicking buttons and
menu items:

- every view and tool window
- measuring, the EQ window, alignment, arithmetic and the room simulator
- the generator into the SPL meter and RTA
- the Headphones window on a generated database
- exports, and save, new and reopen of a session

It uses offscreen windows and the simulated backend, and exits with 77 (skipped) when there is no display.

`loopback-pipewire` and `loopback-pulse` run the real stream code. `tests/private-pipewire.sh` starts a PipeWire
of its own (daemon, WirePlumber, pipewire-pulse) that knows no hardware, only a stereo null sink whose monitor
gives back what is played into it. `tests/loopback-test.sh` then measures through it with `eqmctl` and checks
that the sweep returns at the level it was played and flat within 0.05 dB from 20 Hz to 20 kHz, that only the
driven channel carries it, and that the RTA reads the generator's 1 kHz tone at its level. Your audio session
and devices are not touched. Skipped (77) where PipeWire is not installed.

`eq-magician --screenshot DIR` renders every view and tool window to PNG files. It uses offscreen windows and the
simulated backend, so nothing appears on screen and no audio device is touched. The screenshots in this README
come from it.

## Known limitations

- The PipeWire and PulseAudio stream code is tested through a virtual loopback (see [Testing](#testing)), where
  it returns the sweep bit for bit. On real hardware so far only device listing was run, and no measurement was
  made with a microphone. PortAudio was not run at all. Please report problems with your interface.
- Windows and macOS builds have not been tried yet. The code avoids Linux-only APIs, and PortAudio is the
  backend there.
- There is no multi-subwoofer optimiser, no MLS measurement and no scope view. Stepped sine is in `eqmctl` only,
  not in the GUI yet.

## License

GPL-3.0, see [LICENSE](LICENSE).
