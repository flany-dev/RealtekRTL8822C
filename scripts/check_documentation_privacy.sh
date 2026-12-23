#!/bin/sh
set -eu

list_file="$(mktemp -t realtekrtl8822c-docs.XXXXXX)"
public_list="$(mktemp -t realtekrtl8822c-public-docs.XXXXXX)"
trap 'rm -f "$list_file" "$public_list"' EXIT HUP INT TERM

find . \
    \( -path './.git' -o -path './build' -o -path './skywalk/build' -o -path './MacKernelSDK' -o -path './RealtekRTL8822C.kext' \) -prune \
    -o -type f \( -name '*.md' -o -name '*.txt' -o -name '*.example' -o -name 'Makefile' \) \
    -print > "$list_file"

if xargs grep -En '/Users/|/Volumes/' < "$list_file"; then
    echo "documentation privacy check failed: machine-local absolute path" >&2
    exit 1
fi

if xargs grep -En '([[:xdigit:]]{2}:){5}[[:xdigit:]]{2}|192\.168\.[0-9]{1,3}\.[0-9]{1,3}' < "$list_file"; then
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

tracked_private="$(git ls-files | grep -E \
    '(^|/)(AGENTS\.md|\.DS_Store)$|^docs/internal/|^(skywalk/)?build/' || true)"
if test -n "$tracked_private"; then
    echo "documentation privacy check failed: private path is tracked" >&2
    echo "$tracked_private" >&2
    exit 1
fi

find . \
    \( -path './.git' -o -path './build' -o -path './skywalk/build' -o -path './MacKernelSDK' -o -path './docs/internal' \) -prune \
    -o -path './AGENTS.md' -prune \
    -o -type f -name '*.md' -print > "$public_list"

if xargs grep -En 'handoff-v[0-9]+|Research Handoff|Next runtime test:' < "$public_list"; then
    echo "documentation privacy check failed: research handoff leaked into public docs" >&2
    exit 1
fi

if xargs grep -Ein '[[:xdigit:]]{8}-[[:xdigit:]]{4}-[[:xdigit:]]{4}-[[:xdigit:]]{4}-[[:xdigit:]]{12}|[0-9]+([.,][0-9]+)?[[:blank:]]*(-[[:blank:]]*)?(Mbit/s|Gbit/s|Mbps|Gbps)' < "$public_list"; then
    echo "documentation privacy check failed: literal UUID or absolute throughput measurement" >&2
    exit 1
fi

if xargs grep -Ein \
    'secondary (macOS )?(14 )?(board|system)|external tester|another board|other board|new board|17aa:c123' \
    < "$public_list"; then
    echo "documentation privacy check failed: external-person or separate-board context leaked" >&2
    exit 1
fi

echo "Documentation privacy check passed"
