set -eu
case $BASH_VERSION in
    5.3.20\(*) ;;
    *) printf 'Unexpected Bash version: %s\n' "$BASH_VERSION" >&2; exit 1 ;;
esac

[[ "$(/bin/ldd "$BASH")" == *'/lib/libc.so.1'* ]]

file=$1/redirection
words=('two words' '*')
set -- "${words[@]}"
[[ $# == 2 && $1 == 'two words' && $2 == '*' ]]
[[ $(printf '%s\n' "${words[@]}" | /bin/cat) == $'two words\n*' ]]

printf '%s\n' '$literal' > "$file"
IFS= read -r line < "$file"
[[ $line == '$literal' ]]
rm "$file"

status=0
"$BASH" -c 'exit 37' || status=$?
[[ $status == 37 ]]

[[ $("$BASH" -c 'bind -P 2>/dev/null') == *'reverse-search-history'* ]]
# A UTF-8 locale counts characters, and the C locale bytes.
text=$'\303\251\342\202\254'
[[ $(LC_ALL=C.UTF-8 "$BASH" -c 'printf %s "${#1}"' - "$text") == 2 ]]
[[ $(LC_ALL=C "$BASH" -c 'printf %s "${#1}"' - "$text") == 5 ]]

# A writer ends with its reader, and only SIGPIPE can tell this loop.
while :; do printf 'y\n' 2>/dev/null || :; done | /bin/true
[[ ${PIPESTATUS[0]} == $((128 + 13)) ]]

# Job control stops, resumes, and ends a whole pipeline.
set -m
/bin/sleep 60 | /bin/cat &
kill -STOP %1
status=0
wait %1 2>/dev/null || status=$?
[[ $status == $((128 + 19)) && $(jobs -s) == *Stopped* ]]
bg %1 > /dev/null
/bin/sleep 0.2
[[ $(jobs -r) == *Running* ]]
kill -KILL %1
status=0
wait %1 2>/dev/null || status=$?
[[ $status == $((128 + 9)) ]]
set +m

printf '%s\n' 'Bash smoke: PASS'
