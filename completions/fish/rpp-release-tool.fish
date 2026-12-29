# fish completion for rpp-release-tool
# Installed as /usr/share/fish/vendor_completions.d/rpp-release-tool.fish

complete -c rpp-release-tool -f

complete -c rpp-release-tool -s h -l help -d 'Show help'
complete -c rpp-release-tool -s V -l version -d 'Show version'
complete -c rpp-release-tool -l config -r -F -d 'Use this TOML config'
complete -c rpp-release-tool -l repo -r -f -d 'Preselect repository'
complete -c rpp-release-tool -l codename -r -f -d 'Preselect codename'
complete -c rpp-release-tool -l component -r -f -d 'Preselect component'
complete -c rpp-release-tool -l no-tui -d 'Plain text output for CI'
complete -c rpp-release-tool -l check-only -d 'Check only without publishing'
complete -c rpp-release-tool -l show-config -d 'Print effective config and exit'
complete -c rpp-release-tool -l print-cmd -d 'Print reprepro commands and exit'
complete -c rpp-release-tool -l print-systemd -d 'Print systemd examples and exit'
complete -c rpp-release-tool -l print-nginx -d 'Print nginx example and exit'
complete -c rpp-release-tool -l ack -d 'Acknowledge warnings non-interactively'
complete -c rpp-release-tool -l replace -d 'Allow replacing an existing version'
complete -c rpp-release-tool -l no-cache -d 'Ignore the .deb metadata cache'
complete -c rpp-release-tool -l detail -r -f -a 'summary normal full' -d 'Detail level'
complete -c rpp-release-tool -l lang -r -f -a 'zh-CN en-US auto' -d 'Interface language'
complete -c rpp-release-tool -l depth -r -f -d 'Subdirectory scan depth'
complete -c rpp-release-tool -l web -d 'Start the browser UI'
complete -c rpp-release-tool -l listen -r -f -d 'Override web listen address'
complete -c rpp-release-tool -l sync -r -f -d 'Run a configured sync job'
complete -c rpp-release-tool -l sync-dir -r -f -a '(__fish_complete_directories)' -d 'Directory for synced packages'

complete -c rpp-release-tool -a '(__fish_complete_directories)' -d 'Artifacts directory'
