# fish completion for eq-magician
complete -c eq-magician -l demo -d 'Start with simulated measurements'
complete -c eq-magician -l screenshot -r -a '(__fish_complete_directories)' -d 'Render every view to a folder'
complete -c eq-magician -l self-test -r -a '(__fish_complete_directories)' -d 'Click through the GUI with simulated audio'
complete -c eq-magician -l version -d 'Print the version'
complete -c eq-magician -l help -d 'Show the usage'
