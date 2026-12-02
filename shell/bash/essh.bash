# Source this file from an interactive Bash session.
if [[ $- != *i* ]]; then
    return 0 2>/dev/null || exit 0
fi

if [[ ${__essh_bash_hook_installed-} == 1 ]]; then
    return 0
fi

__essh_report_working_directory() {
    local status=$?
    local LC_ALL=C
    local directory=${PWD-} host=${HOSTNAME-} encoded='' byte hex index

    if [[ $directory != /* ]]; then
        return "$status"
    fi
    if [[ $host == *[!a-zA-Z0-9._-]* ]]; then
        host=''
    fi

    for ((index = 0; index < ${#directory}; index++)); do
        byte=${directory:index:1}
        case $byte in
            [-a-zA-Z0-9._~/]) encoded+=$byte ;;
            *)
                printf -v hex '%02X' "'$byte"
                encoded+="%$hex"
                ;;
        esac
    done

    printf '\033]7;file://%s%s\007' "$host" "$encoded"
    return "$status"
}

__essh_install_prompt_hook() {
    local declaration attributes
    declaration=$(declare -p PROMPT_COMMAND 2>/dev/null) || declaration=''
    attributes=${declaration#declare -}
    attributes=${attributes%% *}
    if [[ $attributes == *r* || $attributes == *A* ]]; then
        return 0
    fi

    if [[ $attributes == *a* ]]; then
        PROMPT_COMMAND+=(__essh_report_working_directory)
    else
        PROMPT_COMMAND=${PROMPT_COMMAND:+$PROMPT_COMMAND$'\n'}__essh_report_working_directory
    fi
    __essh_bash_hook_installed=1
}

__essh_install_prompt_hook
unset -f __essh_install_prompt_hook
