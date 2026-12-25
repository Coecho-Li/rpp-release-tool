# fish completion for rpp-client
# Installed as /usr/share/fish/vendor_completions.d/rpp-client.fish

complete -c rpp-client -f

function __rpp_client_positionals
    set -l tokens (commandline -opc)
    set -e tokens[1]
    set -l skip 0
    for tok in $tokens
        if test $skip -eq 1
            set skip 0
            continue
        end
        switch $tok
            case --server -s --config -c --lang --target --repo --codename --component --sets --confirm --typed --upload --preview
                set skip 1
                continue
            case '-*'
                continue
        end
        echo $tok
    end
end

function __rpp_client_pos_count
    set -l pos (__rpp_client_positionals)
    echo (count $pos)
end

function __rpp_client_command
    set -l pos (__rpp_client_positionals)
    if test (count $pos) -ge 1
        echo $pos[1]
    end
end

function __rpp_client_use_subcommand
    test (__rpp_client_pos_count) -eq 0
end

function __rpp_client_subcommand
    test (__rpp_client_pos_count) -eq 1
end

function __rpp_client_is
    set -l cmd (__rpp_client_command)
    for name in $argv
        if test "$cmd" = "$name"
            return 0
        end
    end
    return 1
end

# Global options
complete -c rpp-client -s s -l server -r -f -d 'Server address'
complete -c rpp-client -s c -l config -r -F -d 'Client config file'
complete -c rpp-client -l lang -r -f -a 'zh-CN en-US auto' -d 'Output language'
complete -c rpp-client -l json -d 'Print a single JSON document'
complete -c rpp-client -l no-notify -d 'Disable desktop notifications'
complete -c rpp-client -s q -l quiet -d 'Suppress progress and job logs'
complete -c rpp-client -l non-interactive -d 'Script mode without prompts'
complete -c rpp-client -l script -d 'Script mode without prompts'
complete -c rpp-client -l show-unchanged -d 'Show unchanged entries in preview trees'
complete -c rpp-client -s V -l version -d 'Show client version'
complete -c rpp-client -s h -l help -d 'Show help'

# Commands
complete -c rpp-client -n '__rpp_client_use_subcommand' -a info -d 'Show server version, API version and limits'
complete -c rpp-client -n '__rpp_client_use_subcommand' -a repos -d 'List repositories and distributions'
complete -c rpp-client -n '__rpp_client_use_subcommand' -a packages -d 'List published packages'
complete -c rpp-client -n '__rpp_client_use_subcommand' -a upload -d 'Upload files and show scan result'
complete -c rpp-client -n '__rpp_client_use_subcommand' -a uploads -d 'List uploads'
complete -c rpp-client -n '__rpp_client_use_subcommand' -a upload-show -d 'Show upload details and fixes'
complete -c rpp-client -n '__rpp_client_use_subcommand' -a upload-fix -d 'Apply smart fixes'
complete -c rpp-client -n '__rpp_client_use_subcommand' -a preview -d 'Create or show a preview'
complete -c rpp-client -n '__rpp_client_use_subcommand' -a publish -d 'Upload, preview, confirm and publish'
complete -c rpp-client -n '__rpp_client_use_subcommand' -a job -d 'Show a job'
complete -c rpp-client -n '__rpp_client_use_subcommand' -a sync -d 'Manage and run sync jobs'
complete -c rpp-client -n '__rpp_client_use_subcommand' -a repo -d 'Repository maintenance'
complete -c rpp-client -n '__rpp_client_use_subcommand' -a menu -d 'Open the interactive menu'
complete -c rpp-client -n '__rpp_client_use_subcommand' -a help -d 'Show command help'

# help <command>
complete -c rpp-client -n '__rpp_client_is help; and __rpp_client_subcommand' -a 'info repos packages upload uploads upload-show upload-fix preview publish job sync repo menu help'

# sync subcommands
complete -c rpp-client -n '__rpp_client_is sync; and __rpp_client_subcommand' -a list -d 'List sync jobs'
complete -c rpp-client -n '__rpp_client_is sync; and __rpp_client_subcommand' -a show -d 'Show sync job details'
complete -c rpp-client -n '__rpp_client_is sync; and __rpp_client_subcommand' -a packages -d 'Replace sync package list'
complete -c rpp-client -n '__rpp_client_is sync; and __rpp_client_subcommand' -a run -d 'Run a sync job'

# repo subcommands
complete -c rpp-client -n '__rpp_client_is repo; and __rpp_client_subcommand' -a export -d 'Export and sign indices'
complete -c rpp-client -n '__rpp_client_is repo; and __rpp_client_subcommand' -a clean -d 'Clean unreferenced pool files'
complete -c rpp-client -n '__rpp_client_is repo; and __rpp_client_subcommand' -a delete -d 'Delete published packages'
complete -c rpp-client -n '__rpp_client_is repo; and __rpp_client_subcommand' -a override -d 'Append conf/overrides entries'

# preview show
complete -c rpp-client -n '__rpp_client_is preview; and __rpp_client_subcommand' -a show -d 'Show an existing preview'

# Command options
complete -c rpp-client -n '__rpp_client_is upload preview publish' -l target -r -f -d 'Target repo or codename'
complete -c rpp-client -n '__rpp_client_is upload preview publish' -l repo -r -f -d 'Target repository'
complete -c rpp-client -n '__rpp_client_is upload preview publish' -l codename -r -f -d 'Target codename'
complete -c rpp-client -n '__rpp_client_is upload preview publish' -l component -r -f -d 'Target component'
complete -c rpp-client -n '__rpp_client_is upload-fix' -l all -d 'Apply all suggested fixes'
complete -c rpp-client -n '__rpp_client_is preview publish' -l sets -r -f -d 'Package set indices'
complete -c rpp-client -n '__rpp_client_is publish' -l upload -r -f -d 'Existing upload id'
complete -c rpp-client -n '__rpp_client_is publish' -l preview -r -f -d 'Existing preview id'
complete -c rpp-client -n '__rpp_client_is publish' -l yes -d 'Skip final publish confirmation'
complete -c rpp-client -n '__rpp_client_is publish' -l ack -d 'Acknowledge warnings'
complete -c rpp-client -n '__rpp_client_is publish' -l dry-run -d 'Stop after preview'
complete -c rpp-client -n '__rpp_client_is publish' -l typed -r -f -d 'Confirm replacement codename'
complete -c rpp-client -n '__rpp_client_is job' -l follow -d 'Poll until the job finishes'
complete -c rpp-client -n '__rpp_client_is repo' -l component -r -f -d 'Target component'
complete -c rpp-client -n '__rpp_client_is repo' -l confirm -r -f -d 'Type codename confirmation'
complete -c rpp-client -n '__rpp_client_is repo' -l yes -d 'Skip override confirmation'

# Files for upload and publish
complete -c rpp-client -n '__rpp_client_is upload publish' -F
