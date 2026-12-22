# eqmctl reference

`eqmctl` is the command line front end of EQ Magician. It shares the settings file of the GUI
(`~/.config/eq-magician/settings.ini`). Command line options override the settings and are never
written back to the file.

```text
eqmctl - room acoustics measurement and EQ (EQ Magician)

Usage: eqmctl <command> [options]

Audio:
  backends                         list compiled-in audio backends
  devices                          list input and output devices
  measure -o SESSION               measure a log sweep, add the result(s) to SESSION
  spl [--seconds S]                SPL meter on the input
  rta [--seconds S]                real time analyser on the input (prints THD, levels)
  generate [--type T] [--seconds S] play a test signal

Sessions and analysis (-m N picks measurement N, default: the last one):
  info SESSION                     list measurements
  fr SESSION [-o FILE]             frequency response (print or export text)
  rt60 SESSION [--third]           decay times, clarity
  distortion SESSION               harmonic distortion summary
  autoeq SESSION [-o FILE]         automatic parametric EQ (and --save it in the session)
  export-eq SESSION -o FILE        export the measurement's EQ filters
  import-eq SESSION FILE           import EQ filters (Equalizer APO / generic text)
  import SESSION FILE...           import frequency responses (.txt) or impulse responses (.wav)
  export-ir SESSION -o FILE.wav    impulse response as a WAV file
  arith SESSION A OP B             trace arithmetic, OP: add sub mul div magdiv inv merge
  average SESSION N N... [--mode vector|db|rms]
  align SESSION A B [--from F --to F]  time-align B to A around a crossover and add the sum
  minphase SESSION                 minimum phase version
  remove SESSION N                 delete measurement N
  roomsim -o SESSION               simulated room response (image source method)
  bench                            time the analysis on a simulated measurement

Headphones (squig.link / CrinGraph databases; LOCATION is a site URL or a local folder):
  hp-list LOCATION [--search Q]    list headphones and targets
  hp-show LOCATION QUERY           channel imbalance and response of a headphone
  hp-autoeq LOCATION QUERY --target NAME|FILE [-o FILE]   AutoEQ a headphone to a target
  hp-import LOCATION QUERY SESSION add a headphone's response to a session
  (--tilt DB/OCT --bass DB --treble DB adjust the target; --channel avg|L|R)

Common audio options:
  --backend auto|pipewire|pulse|portaudio|sim   --out-dev ID  --in-dev ID
  --rate HZ  --out-channels N  --in-channels N
Measure options:
  --start HZ --end HZ --length 256k --level DBFS --reps N --tail S
  --out-ch N  --in N[,N...] (multi-input capture)  --timing none|loopback|acoustic
  --ref-in N  --ref-out N  --mic-cal FILE  --card-cal FILE  --spl-cal DB  --name NAME
  --wav FILE  (also save the impulse response)
Analysis options:
  --smoothing none|1/48..1/1|psy|var|erb  --eq (apply the measurement's EQ)  --points N
  --from HZ --to HZ  --filters N --max-boost DB --max-cut DB --flatness DB --target DB|auto
  --bass-boost DB --tilt DB/OCT --house FILE --format generic|apo|camilladsp|easyeffects|pipewire|minidsp|graphiceq
  --eq-rate HZ  --save
Settings are read from ~/.config/eq-magician/settings.ini
```

Channel numbers start at 1. Sweep lengths take `k` and `M` suffixes (`256k` = 262144 samples).

## Examples

Measure the left speaker with a loopback timing reference (output 2 wired to input 2) and save the
impulse response as a WAV file too:

```sh
eqmctl measure -o room.eqm --out-ch 1 --in 1 --timing loopback --ref-out 2 --ref-in 2 --name "Left" --wav left.wav
```

Measure two microphones at once (multi-input capture). Each input becomes its own measurement:

```sh
eqmctl measure -o room.eqm --in 1,2 --name "MLP"
```

Print the decay times of measurement 1 in third-octave bands:

```sh
eqmctl rt60 room.eqm -m 1 --third
```

Fit up to 8 filters between 20 and 250 Hz, store them in the session and write an Equalizer APO config:

```sh
eqmctl autoeq room.eqm -m 1 --to 250 --filters 8 --format apo -o left-eq.txt --save
```

Write the same filters as a PipeWire filter-chain module (copy it to `~/.config/pipewire/pipewire.conf.d/`):

```sh
eqmctl export-eq room.eqm -m 1 --format pipewire -o 60-room-eq.conf
```

Average three microphone positions (magnitude average) and print the result with 1/6 octave smoothing:

```sh
eqmctl average room.eqm 1 2 3 --mode db
eqmctl fr room.eqm --smoothing 1/6
```

Time-align a subwoofer (measurement 2) to a main speaker (measurement 1) around an 80 Hz crossover:

```sh
eqmctl align room.eqm 1 2 --from 60 --to 110
```

Try everything without hardware: the `sim` backend plays the sweep through a simulated room.

```sh
eqmctl measure --backend sim --timing loopback -o demo.eqm
eqmctl distortion demo.eqm
```

## Stepped-sine distortion

A sweep gives the harmonics quickly; a stepped sine gives THD+N and the noise as well, and still reads harmonics
100 dB under the tone. Each step is a steady tone that is given time to settle and then analysed on its own.
Low tones are held until 20 cycles fit in the analysed part.

```sh
eqmctl stepped                                   # 20 Hz-20 kHz, 3 tones per octave, at -12 dBFS
eqmctl stepped --start 100 --end 10000 --ppo 6 --level -3 -o thd.csv
eqmctl stepped --level-sweep --freq 1000 --from-level -60 --step 3 --level 0
eqmctl stepped --backend sim --out-ch 2 --in 2 --in-channels 2   # the simulator's clean loopback
```

| Option | Meaning |
| --- | --- |
| `--start HZ --end HZ --ppo N` | Frequency run: first and last tone, tones per octave (default 20, 20000, 3) |
| `--level DBFS` | Level of the tones, or the top level of a level run (default -12) |
| `--level-sweep` | Level run at one frequency instead of a frequency run |
| `--freq HZ --from-level DBFS --step DB` | Level run: the tone, its lowest level and the step (default 1000, -60, 3) |
| `--dwell S --settle S` | Analysed time per tone and the time played before it (default 0.3 and 0.15) |
| `--harmonics N` | Highest harmonic, 2 to 20 (default 9). Harmonics above the Nyquist frequency are left out |
| `--out-ch N --in N` | Output and input channel, counted from 1 |
| `-o FILE.csv` | Write CSV with every harmonic (`-o -` prints it); without it a table with H2-H5 is printed |

The levels are dBFS where a full-scale sine is 0 dB, or dB SPL once the input is calibrated. THD is the harmonics
against the fundamental, THD+N everything but the fundamental, and Noise what is neither. A warning is printed when
the input clipped or a tone arrived under -90 dBFS.

## Headphones (squig.link databases)

`LOCATION` is a squig.link site (`https://squig.link/`, `https://<reviewer>.squig.link/`), its data folder,
a `phone_book.json` URL or a local folder laid out the same way. Downloads are cached in
`~/.cache/eq-magician/web`: the database index for an hour, measurements for a week.

List the IEMs matching "aspire" and the targets the site offers:

```sh
eqmctl hp-list https://squig.link/ --search aspire
```

AutoEQ an IEM to one of the site's targets, with a slightly warmer tilt, as an Equalizer APO config:

```sh
eqmctl hp-autoeq https://squig.link/ "64 Audio Aspire 1" --target "Harman IE 2019" --tilt -0.3 -o aspire1.txt
```

`--target` also takes a local `freq dB` file. Add a headphone to a session to use the GUI's other tools on it:

```sh
eqmctl hp-import https://squig.link/ "64 Audio Aspire 1" iems.eqm
```
