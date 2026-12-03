# ESSH supplies this startup file through a pipe for the current Bash process.
if [[ $- != *i* || ${ESSH_DIRECTORY_AUTHORITY-} != essh-* ]]; then
    return 0 2>/dev/null || exit 0
fi

__essh_directory_authority=$ESSH_DIRECTORY_AUTHORITY
unset ESSH_DIRECTORY_AUTHORITY

# Keep the startup files normally used by an SSH login with Bash.
[[ ! -r /etc/profile ]] || source /etc/profile
for __essh_login_file in "$HOME/.bash_profile" "$HOME/.bash_login" "$HOME/.profile"; do
    if [[ -r $__essh_login_file ]]; then
        source "$__essh_login_file"
        break
    fi
done
unset __essh_login_file

__essh_directory_prompt() {
    local status=$?
    builtin printf '\033]7;file://%s/ready\007' "$__essh_directory_authority"
    return "$status"
}

__essh_query_working_directory() {
    local status=$?
    local LC_ALL=C
    local directory=${PWD-} encoded='' byte hex index

    if [[ -n ${READLINE_LINE-} || $directory != /* ]]; then
        builtin printf '\033]7;file://%s/unavailable\007' "$__essh_directory_authority"
        return "$status"
    fi

    for ((index = 0; index < ${#directory}; index++)); do
        byte=${directory:index:1}
        case $byte in
            [-a-zA-Z0-9._~/]) encoded+=$byte ;;
            *)
                builtin printf -v hex '%02X' "'$byte"
                encoded+="%$hex"
                ;;
        esac
    done

    builtin printf '\033]7;file://%s/cwd%s\007' "$__essh_directory_authority" "$encoded"
    return "$status"
}

__essh_install_prompt_hook() {
    local declaration attributes busy
    declaration=$(declare -p PS0 2>/dev/null) || declaration=''
    attributes=${declaration#declare -}
    attributes=${attributes%% *}
    [[ $attributes != *r* ]] || return 0

    declaration=$(declare -p PROMPT_COMMAND 2>/dev/null) || declaration=''
    attributes=${declaration#declare -}
    attributes=${attributes%% *}
    if [[ $attributes == *r* || $attributes == *A* ]]; then
        return 0
    fi

    builtin bind -m emacs-standard -x '"\C-x\C-g":__essh_query_working_directory' || return 0
    builtin bind -m vi-insert -x '"\C-x\C-g":__essh_query_working_directory' || return 0
    builtin bind -m vi-command -x '"\C-x\C-g":__essh_query_working_directory' || return 0
    builtin printf -v busy '\033]7;file://%s/busy\007' "$__essh_directory_authority"
    PS0=${PS0-}$busy
    if [[ $attributes == *a* ]]; then
        PROMPT_COMMAND+=(__essh_directory_prompt)
    else
        PROMPT_COMMAND=${PROMPT_COMMAND:+$PROMPT_COMMAND$'\n'}__essh_directory_prompt
    fi
}

__essh_install_prompt_hook
unset -f __essh_install_prompt_hook
exec 9<&-
