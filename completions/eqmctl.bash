# bash completion for eqmctl
_eqmctl() {
    local cur prev cmd
    cur=${COMP_WORDS[COMP_CWORD]}
    prev=${COMP_WORDS[COMP_CWORD-1]}
    cmd=${COMP_WORDS[1]}
    if ((COMP_CWORD == 1)); then
        COMPREPLY=($(compgen -W "backends devices measure stepped spl rta generate info fr rt60 distortion autoeq export-eq import-eq import export-ir arith average align minphase remove roomsim bench hp-list hp-show hp-autoeq hp-import --help --version" -- "$cur"))
        return
    fi
    case $prev in
        --backend) COMPREPLY=($(compgen -W "auto pipewire pulse portaudio sim" -- "$cur")); return ;;
        --timing) COMPREPLY=($(compgen -W "none loopback acoustic" -- "$cur")); return ;;
        --mode) COMPREPLY=($(compgen -W "vector db rms" -- "$cur")); return ;;
        --format) COMPREPLY=($(compgen -W "generic apo camilladsp easyeffects pipewire minidsp graphiceq" -- "$cur")); return ;;
        --channel) COMPREPLY=($(compgen -W "avg L R" -- "$cur")); return ;;
        --smoothing) COMPREPLY=($(compgen -W "none 1/48 1/24 1/12 1/6 1/3 1/2 1/1 psy var erb" -- "$cur")); return ;;
        --type) COMPREPLY=($(compgen -W "sine square white pink pink-periodic sweep burst silence" -- "$cur")); return ;;
        -o|--mic-cal|--card-cal|--wav|--house) compopt -o filenames 2>/dev/null; COMPREPLY=($(compgen -f -- "$cur")); return ;;
    esac
    if [[ $cur == -* ]]; then
        local opts=
        case $cmd in
            measure) opts="-o --start --end --length --level --reps --tail --out-ch --in --timing --ref-in --ref-out --mic-cal --card-cal --spl-cal --name --wav --backend --out-dev --in-dev --rate --out-channels --in-channels" ;;
            stepped) opts="-o --start --end --ppo --level --level-sweep --freq --from-level --step --dwell --settle --harmonics --out-ch --in --spl-cal --backend --out-dev --in-dev --rate --out-channels --in-channels" ;;
            spl) opts="--seconds --spl-cal --backend --out-dev --in-dev --rate --out-channels --in-channels" ;;
            rta) opts="--seconds --spl-cal --backend --out-dev --in-dev --rate --out-channels --in-channels" ;;
            generate) opts="--type --seconds --level --freq --out-ch --backend --out-dev --in-dev --rate --out-channels --in-channels" ;;
            devices) opts="--backend" ;;
            fr) opts="-o -m --smoothing --eq --points --from --to" ;;
            rt60) opts="-m --third" ;;
            distortion) opts="-m --from --to" ;;
            autoeq) opts="-o -m --filters --max-boost --max-cut --flatness --target --bass-boost --tilt --house --format --eq-rate --save --from --to --no-shelves --shelves" ;;
            export-eq) opts="-o -m --format --eq-rate" ;;
            import-eq) opts="-m" ;;
            export-ir) opts="-o -m --keep-pre --normalise" ;;
            average) opts="--mode" ;;
            align) opts="--from --to" ;;
            minphase) opts="-m" ;;
            hp-autoeq) opts="-o --target --tilt --bass --treble --channel --filters --format" ;;
            hp-show) opts="--channel" ;;
            hp-import) opts="--channel" ;;
        esac
        COMPREPLY=($(compgen -W "$opts" -- "$cur"))
        return
    fi
    compopt -o filenames 2>/dev/null
    COMPREPLY=($(compgen -f -- "$cur"))
}
complete -F _eqmctl eqmctl
