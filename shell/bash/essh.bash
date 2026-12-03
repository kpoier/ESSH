# ESSH evaluates this query in a subshell when the user requests the directory.
LC_ALL=C
directory=${PWD-}
encoded=''

if [[ $directory != /* ]]; then
    builtin printf '\033]7;file://%s/%s/unavailable\007' "$__essh_authority" "$__essh_request"
    exit 0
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

builtin printf '\033]7;file://%s/%s/cwd%s\007' "$__essh_authority" "$__essh_request" "$encoded"
