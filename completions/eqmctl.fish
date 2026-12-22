# fish completion for eqmctl
set -l cmds backends devices measure stepped spl rta generate info fr rt60 distortion autoeq export-eq import-eq import export-ir arith average align minphase remove roomsim bench hp-list hp-show hp-autoeq hp-import

complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a backends -d 'List audio backends'
complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a devices -d 'List input and output devices'
complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a measure -d 'Measure a log sweep'
complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a stepped -d 'Stepped-sine distortion measurement'
complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a spl -d 'SPL meter'
complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a rta -d 'Real time analyser'
complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a generate -d 'Play a test signal'
complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a info -d 'List measurements'
complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a fr -d 'Frequency response'
complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a rt60 -d 'Decay times and clarity'
complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a distortion -d 'Harmonic distortion of a sweep'
complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a autoeq -d 'Automatic parametric EQ'
complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a export-eq -d 'Export EQ filters'
complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a import-eq -d 'Import EQ filters'
complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a import -d 'Import responses'
complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a export-ir -d 'Impulse response as WAV'
complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a arith -d 'Trace arithmetic'
complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a average -d 'Average measurements'
complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a align -d 'Time-align two measurements'
complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a minphase -d 'Minimum phase version'
complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a remove -d 'Delete a measurement'
complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a roomsim -d 'Simulate a room'
complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a bench -d 'Time the engine'
complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a hp-list -d 'List headphones of a database'
complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a hp-show -d 'Show a headphone response'
complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a hp-autoeq -d 'AutoEQ a headphone'
complete -c eqmctl -n "not __fish_seen_subcommand_from $cmds" -f -a hp-import -d 'Add a headphone to a session'

complete -c eqmctl -n "__fish_seen_subcommand_from measure stepped fr autoeq export-eq export-ir hp-autoeq" -s o -r
complete -c eqmctl -n "__fish_seen_subcommand_from measure stepped" -l start -x
complete -c eqmctl -n "__fish_seen_subcommand_from measure stepped" -l end -x
complete -c eqmctl -n "__fish_seen_subcommand_from measure" -l length -x
complete -c eqmctl -n "__fish_seen_subcommand_from measure stepped generate" -l level -x
complete -c eqmctl -n "__fish_seen_subcommand_from measure" -l reps -x
complete -c eqmctl -n "__fish_seen_subcommand_from measure" -l tail -x
complete -c eqmctl -n "__fish_seen_subcommand_from measure stepped" -l out-ch -x
complete -c eqmctl -n "__fish_seen_subcommand_from measure stepped" -l in -x
complete -c eqmctl -n "__fish_seen_subcommand_from measure" -l timing -x -a 'none loopback acoustic'
complete -c eqmctl -n "__fish_seen_subcommand_from measure" -l ref-in -x
complete -c eqmctl -n "__fish_seen_subcommand_from measure" -l ref-out -x
complete -c eqmctl -n "__fish_seen_subcommand_from measure" -l mic-cal -r
complete -c eqmctl -n "__fish_seen_subcommand_from measure" -l card-cal -r
complete -c eqmctl -n "__fish_seen_subcommand_from measure stepped spl rta" -l spl-cal -x
complete -c eqmctl -n "__fish_seen_subcommand_from measure" -l name -x
complete -c eqmctl -n "__fish_seen_subcommand_from measure" -l wav -r
complete -c eqmctl -n "__fish_seen_subcommand_from measure stepped spl rta generate devices" -l backend -x -a 'auto pipewire pulse portaudio sim'
complete -c eqmctl -n "__fish_seen_subcommand_from measure stepped spl rta generate" -l out-dev -x
complete -c eqmctl -n "__fish_seen_subcommand_from measure stepped spl rta generate" -l in-dev -x
complete -c eqmctl -n "__fish_seen_subcommand_from measure stepped spl rta generate" -l rate -x
complete -c eqmctl -n "__fish_seen_subcommand_from measure stepped spl rta generate" -l out-channels -x
complete -c eqmctl -n "__fish_seen_subcommand_from measure stepped spl rta generate" -l in-channels -x
complete -c eqmctl -n "__fish_seen_subcommand_from stepped" -l ppo -x
complete -c eqmctl -n "__fish_seen_subcommand_from stepped" -l level-sweep
complete -c eqmctl -n "__fish_seen_subcommand_from stepped generate" -l freq -x
complete -c eqmctl -n "__fish_seen_subcommand_from stepped" -l from-level -x
complete -c eqmctl -n "__fish_seen_subcommand_from stepped" -l step -x
complete -c eqmctl -n "__fish_seen_subcommand_from stepped" -l dwell -x
complete -c eqmctl -n "__fish_seen_subcommand_from stepped" -l settle -x
complete -c eqmctl -n "__fish_seen_subcommand_from stepped" -l harmonics -x
complete -c eqmctl -n "__fish_seen_subcommand_from spl rta generate" -l seconds -x
complete -c eqmctl -n "__fish_seen_subcommand_from generate" -l type -x -a 'sine square white pink pink-periodic sweep burst silence'
complete -c eqmctl -n "__fish_seen_subcommand_from fr rt60 distortion autoeq export-eq import-eq export-ir minphase" -s m -x
complete -c eqmctl -n "__fish_seen_subcommand_from fr" -l smoothing -x -a 'none 1/48 1/24 1/12 1/6 1/3 1/2 1/1 psy var erb'
complete -c eqmctl -n "__fish_seen_subcommand_from fr" -l eq
complete -c eqmctl -n "__fish_seen_subcommand_from fr" -l points -x
complete -c eqmctl -n "__fish_seen_subcommand_from fr distortion autoeq align" -l from -x
complete -c eqmctl -n "__fish_seen_subcommand_from fr distortion autoeq align" -l to -x
complete -c eqmctl -n "__fish_seen_subcommand_from rt60" -l third
complete -c eqmctl -n "__fish_seen_subcommand_from autoeq hp-autoeq" -l filters -x
complete -c eqmctl -n "__fish_seen_subcommand_from autoeq" -l max-boost -x
complete -c eqmctl -n "__fish_seen_subcommand_from autoeq" -l max-cut -x
complete -c eqmctl -n "__fish_seen_subcommand_from autoeq" -l flatness -x
complete -c eqmctl -n "__fish_seen_subcommand_from autoeq hp-autoeq" -l target -x
complete -c eqmctl -n "__fish_seen_subcommand_from autoeq" -l bass-boost -x
complete -c eqmctl -n "__fish_seen_subcommand_from autoeq hp-autoeq" -l tilt -x
complete -c eqmctl -n "__fish_seen_subcommand_from autoeq" -l house -r
complete -c eqmctl -n "__fish_seen_subcommand_from autoeq export-eq hp-autoeq" -l format -x -a 'generic apo camilladsp easyeffects pipewire minidsp graphiceq'
complete -c eqmctl -n "__fish_seen_subcommand_from autoeq export-eq" -l eq-rate -x
complete -c eqmctl -n "__fish_seen_subcommand_from autoeq" -l save
complete -c eqmctl -n "__fish_seen_subcommand_from autoeq" -l no-shelves
complete -c eqmctl -n "__fish_seen_subcommand_from autoeq" -l shelves
complete -c eqmctl -n "__fish_seen_subcommand_from export-ir" -l keep-pre
complete -c eqmctl -n "__fish_seen_subcommand_from export-ir" -l normalise
complete -c eqmctl -n "__fish_seen_subcommand_from average" -l mode -x -a 'vector db rms'
complete -c eqmctl -n "__fish_seen_subcommand_from hp-autoeq" -l bass -x
complete -c eqmctl -n "__fish_seen_subcommand_from hp-autoeq" -l treble -x
complete -c eqmctl -n "__fish_seen_subcommand_from hp-autoeq hp-show hp-import" -l channel -x -a 'avg L R'
