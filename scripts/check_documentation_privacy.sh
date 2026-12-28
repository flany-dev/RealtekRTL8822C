#!/bin/sh
set -eu

list_file="$(mktemp -t realtekrtl8822c-docs.XXXXXX)"
public_list="$(mktemp -t realtekrtl8822c-public-docs.XXXXXX)"
trap 'rm -f "$list_file" "$public_list"' EXIT HUP INT TERM

git ls-files --cached --others --exclude-standard -z -- '*.md' '*.txt' '*.example' '*Makefile' |
    xargs -0 sh -c 'for path do [ ! -f "$path" ] || printf "%s\0" "$path"; done' sh > "$list_file"

if xargs -0 grep -En '/Users/|/Volumes/|/var/folders/' < "$list_file"; then
    echo "documentation privacy check failed: machine-local absolute path" >&2
    exit 1
fi

if xargs -0 grep -En '([[:xdigit:]]{2}:){5}[[:xdigit:]]{2}|192\.168\.[0-9]{1,3}\.[0-9]{1,3}' < "$list_file"; then
    echo "documentation privacy check failed: unredacted network identifier" >&2
    exit 1
fi

grep -Fxq 'AGENTS.md' .gitignore || {
    echo "documentation privacy check failed: AGENTS.md is not ignored" >&2
    exit 1
}
grep -Fxq 'docs/internal/' .gitignore || {
    echo "documentation privacy check failed: docs/internal is not ignored" >&2
    exit 1
}

tracked_private="$(git ls-files --cached --ignored --exclude-standard)"
if test -n "$tracked_private"; then
    echo "documentation privacy check failed: private path is tracked" >&2
    echo "$tracked_private" >&2
    exit 1
fi

git ls-files --cached --others --exclude-standard -z -- '*.md' |
    xargs -0 sh -c 'for path do [ ! -f "$path" ] || printf "%s\0" "$path"; done' sh > "$public_list"

if xargs -0 grep -En 'handoff-v[0-9]+|Research Handoff|Next runtime test:' < "$public_list"; then
    echo "documentation privacy check failed: research handoff leaked into public docs" >&2
    exit 1
fi

if xargs -0 sh -c 'printf "%s\n" "$@"' sh < "$public_list" | grep -Ei '(^|/)[^/]*audit[^/]*\.md$'; then
    echo "documentation privacy check failed: audit belongs in docs/internal" >&2
    exit 1
fi

if xargs -0 grep -Ein '[[:xdigit:]]{8}-[[:xdigit:]]{4}-[[:xdigit:]]{4}-[[:xdigit:]]{4}-[[:xdigit:]]{12}|[0-9]+([.,][0-9]+)?[[:blank:]]*(-[[:blank:]]*)?(Mbit/s|Gbit/s|Mbps|Gbps)' < "$public_list"; then
    echo "documentation privacy check failed: literal UUID or absolute throughput measurement" >&2
    exit 1
fi

if xargs -0 grep -Ein \
    'secondary (macOS )?(14 )?(board|system)|external tester|another board|other board|new board|17aa:c123' \
    < "$public_list"; then
    echo "documentation privacy check failed: external-person or separate-board context leaked" >&2
    exit 1
fi

echo "Documentation privacy check passed"
