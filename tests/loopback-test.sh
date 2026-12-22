#!/bin/bash
# Measures through a loopback in a private PipeWire (see private-pipewire.sh) and checks that what comes back
# is what was played: same level, flat from 20 Hz to 20 kHz, on both input channels, and that the generator's
# tone is read by the RTA at its level and frequency. This is the only test that runs the real stream code.
#
#   tests/loopback-test.sh pipewire|pulse path/to/eqmctl
#
# Exit code 77 (skipped) when PipeWire is not installed or cannot start here.
set -u
backend=${1:?backend} eqmctl=$(realpath "${2:?eqmctl}")
here=$(dirname "$(realpath "$0")")
for tool in pipewire wireplumber pipewire-pulse pw-cli; do
    command -v "$tool" >/dev/null || { echo "skipped: $tool is not installed"; exit 77; }
done
if [[ -z ${EQM_IN_PRIVATE_PIPEWIRE:-} ]]; then
    EQM_IN_PRIVATE_PIPEWIRE=1 exec "$here/private-pipewire.sh" "$0" "$backend" "$eqmctl"
fi

case $backend in
    pipewire) input=monitor:eqm-test-sink ;;
    pulse)    input=eqm-test-sink.monitor ;;
    *) echo "unknown backend $backend"; exit 2 ;;
esac
work=$(mktemp -d "${TMPDIR:-/tmp}/eqm-loop.XXXXXX")
trap 'kill $gen 2>/dev/null; rm -rf "$work"' EXIT
gen=
fail=0
check() { if "$@"; then echo "ok    $what"; else echo "FAIL  $what"; fail=1; fi; }

# 1. A sweep on output 1, both inputs recorded, two sweeps averaged.
out=$("$eqmctl" measure -o "$work/a.eqm" --backend "$backend" --out-dev eqm-test-sink --in-dev "$input" \
      --length 64k --reps 2 --in 1,2 2>&1) || { echo "$out" | tail -3; echo "FAIL  measure"; exit 1; }
what="sweep comes back at the level it was played (-12.0 dBFS)"
check grep -q "input 1, peak -12.0 dBFS" <<<"$out"
what="the second input channel hears nothing: the sweep goes to output 1 only"
check grep -Eq "input 2, peak -(1[2-9][0-9]|[2-9][0-9][0-9]|inf)" <<<"$out"
spread=$("$eqmctl" fr "$work/a.eqm" -m 1 2>/dev/null |
    awk '$1+0>=20 && $1+0<=20000 { if (n++ == 0) { min = max = $2 } if ($2 < min) min = $2; if ($2 > max) max = $2 }
         END { if (n < 20) print 99; else printf "%.3f", max - min }')
what="response is flat from 20 Hz to 20 kHz (spread $spread dB, limit 0.05)"
check awk -v s="$spread" 'BEGIN { exit !(s < 0.05) }'

# 2. The generator's 1 kHz tone, read by the RTA.
"$eqmctl" generate --type sine --freq 1000 --level -20 --seconds 6 --backend "$backend" --out-dev eqm-test-sink \
    >/dev/null 2>&1 &
gen=$!
sleep 1.5
rta=$("$eqmctl" rta --seconds 2 --backend "$backend" --in-dev "$input" 2>&1 | grep '^Peak:')
what="RTA reads the generator's tone: 1 kHz at -20.0 dBFS, THD below 0.01 % ($rta)"
check grep -Eq '^Peak: 1000\.[0-9]+ Hz at -20\.0 dBFS, THD 0\.00[0-9]+%' <<<"$rta"
[[ $fail == 0 ]] || { echo "--- measure output"; echo "$out" | tail -4; }
exit $fail
