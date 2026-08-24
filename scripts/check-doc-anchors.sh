#!/bin/bash
# Every `file.ext:123` in doc/ points at a line of code. Lines move; the citation
# does not, and a report that points at a blank line reads worse than one that
# cites nothing. This prints each anchor next to the line it lands on, and fails
# when one is out of range or lands on something that cannot be what was meant -
# a blank line, or a lone closing brace. Reading the rest is still on a person:
# no script knows whether the line says what the sentence claims.
#
# Not part of `make`: it is a tool for whoever edits the code or the report.
set -u

cd "$(dirname "$0")/.."

suspect=0
total=0

resolve() {
    case "$1" in
        */*) echo "$1" ;;
        *.h) find lib/include app -name "$1" 2>/dev/null | head -1 ;;
        *.cpp) find lib/source app tests -name "$1" 2>/dev/null | head -1 ;;
        *.sh) find tests scripts -name "$1" 2>/dev/null | head -1 ;;
    esac
}

for anchor in $(grep -ohE '[A-Za-z0-9_/.-]+\.(h|cpp|sh):[0-9]+(-[0-9]+)?' doc/*.md | sort -u); do
    name="${anchor%%:*}"
    range="${anchor##*:}"
    first="${range%%-*}"
    last="${range##*-}"
    file="$(resolve "$name")"
    total=$((total + 1))

    if [ -z "$file" ] || [ ! -f "$file" ]; then
        printf '  MISSING FILE  %s\n' "$anchor"
        suspect=$((suspect + 1))
        continue
    fi

    lines=$(wc -l < "$file")
    if [ "$last" -gt "$lines" ]; then
        printf '  PAST END      %-32s %s has %s lines\n' "$anchor" "$file" "$lines"
        suspect=$((suspect + 1))
        continue
    fi

    text=$(sed -n "${first}p" "$file")
    stripped=$(echo "$text" | tr -d '[:space:]')
    if [ -z "$stripped" ] || [ "$stripped" = "}" ] || [ "$stripped" = "};" ]; then
        printf '  LANDS ON      %-32s %s\n' "$anchor" "${text:-<blank>}"
        suspect=$((suspect + 1))
        continue
    fi

    printf '  ok  %-32s %s\n' "$anchor" "$(echo "$text" | sed 's/^ *//' | cut -c1-58)"
done

echo
if [ "$suspect" -ne 0 ]; then
    echo "$suspect of $total anchors need looking at" >&2
    exit 1
fi
echo "$total anchors, none obviously stale - the wording still needs a human"
