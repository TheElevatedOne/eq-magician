#!/bin/bash
# Starts a private PipeWire (daemon, WirePlumber, pipewire-pulse) that knows no hardware, only a stereo null
# sink, runs a command inside it and stops it again. The real audio session and its devices are not touched:
# everything lives in its own runtime and config directory.
#
#   tests/private-pipewire.sh COMMAND [ARGS...]
#
# Inside, the sink is "eqm-test-sink" and its monitor is the matching input: what is played into the sink comes
# back sample for sample, which makes it a loopback cable for testing the stream code.
set -u
dir=$(mktemp -d "${TMPDIR:-/tmp}/eqm-pw.XXXXXX")
export XDG_RUNTIME_DIR="$dir/run" XDG_CONFIG_HOME="$dir/config" XDG_STATE_HOME="$dir/state"
mkdir -p "$XDG_RUNTIME_DIR" "$XDG_CONFIG_HOME/pipewire/pipewire.conf.d" "$XDG_STATE_HOME" \
    "$XDG_CONFIG_HOME/wireplumber/wireplumber.conf.d"
chmod 700 "$XDG_RUNTIME_DIR"
unset PIPEWIRE_REMOTE PULSE_SERVER PIPEWIRE_RUNTIME_DIR PULSE_RUNTIME_PATH DBUS_SESSION_BUS_ADDRESS

cat > "$XDG_CONFIG_HOME/pipewire/pipewire.conf.d/10-test-sink.conf" <<'CONF'
context.objects = [
    { factory = adapter
      args = {
          factory.name     = support.null-audio-sink
          node.name        = "eqm-test-sink"
          node.description = "EQ Magician test sink"
          media.class      = Audio/Sink
          audio.position   = [ FL FR ]
          monitor.channel-volumes = false
          monitor.passthrough     = true
      }
    }
]
CONF
cat > "$XDG_CONFIG_HOME/wireplumber/wireplumber.conf.d/10-no-hardware.conf" <<'CONF'
wireplumber.profiles = {
  main = {
    hardware.audio = disabled
    hardware.bluetooth = disabled
    hardware.video-capture = disabled
  }
}
CONF

pids=()
stop() {
    for p in "${pids[@]}"; do kill "$p" 2>/dev/null; done
    wait 2>/dev/null
    rm -rf "$dir"
}
trap stop EXIT

pipewire >"$dir/pipewire.log" 2>&1 & pids+=($!)
for _ in $(seq 50); do [[ -S "$XDG_RUNTIME_DIR/pipewire-0" ]] && break; sleep 0.1; done
wireplumber >"$dir/wireplumber.log" 2>&1 & pids+=($!)
pipewire-pulse >"$dir/pulse.log" 2>&1 & pids+=($!)
for _ in $(seq 50); do [[ -S "$XDG_RUNTIME_DIR/pulse/native" ]] && break; sleep 0.1; done
# The session manager needs a moment to adopt the sink before streams can be linked to it.
for _ in $(seq 50); do pw-cli ls Node 2>/dev/null | grep -q eqm-test-sink && break; sleep 0.1; done
sleep 0.5

if [[ ! -S "$XDG_RUNTIME_DIR/pipewire-0" ]]; then
    echo "private PipeWire did not start:" >&2
    tail -5 "$dir/pipewire.log" >&2
    exit 77
fi
"$@"
