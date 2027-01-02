# sourced by the workflows' publishing steps: what's sent to a release is tried again when GitHub's own side fails (HTTP 500 and the like). Twice on 2 January 2027 a finished
# build never got out for one of those. `gh release view` asks whether something's there: a no is an answer
gh() {
    local n
    [ "$1 $2" = "release view" ] && { command gh "$@"; return; }
    for n in 1 2 3 4; do
        command gh "$@" && return 0
        echo "gh $1 $2 $3: didn't go through, again in $((n * 15)) s" >&2
        sleep $((n * 15))
    done
    command gh "$@"
}
