#!/usr/bin/env bash
#
# scripts/check_no_secrets.sh
#
# git pre-commit guard: blocks a commit whose STAGED content contains any of
# the Wi-Fi credential values defined in esp/boot/wifi_credentials.sh
# (WIFI_STA_SSID / WIFI_STA_PASS / WIFI_STA_BSSID). Background: a BSSID leaked
# into a commit once because human review missed it (2026-08-04). This script
# exists so the check runs automatically at the moment the accident would
# happen, instead of depending on someone remembering to run it.
#
# IMPORTANT: this script must never print the secret values themselves.
# Output is limited to: variable name, file path, match count.
#
# Fail-closed: if esp/boot/wifi_credentials.sh does not exist on this
# machine, this script CANNOT verify anything. It does NOT silently pass —
# it exits non-zero and says so plainly. If a machine intentionally never
# holds that file (e.g. CI), the escape hatch is the existing git mechanism:
#   git commit --no-verify
# (bypassing hooks is a known, accepted capability of git; the point of this
# script is to stop *unintentional* leaks, not to stop deliberate bypass.)
#
# Scope / known limitation: every staged file that is added/copied/modified/
# renamed (not deleted) is scanned in its STAGED form (`git show ":$file"`),
# not the working-tree form, and NOT via `git diff --cached` (diff suppresses
# content for files git detects as binary; scanning the staged blob directly
# does not). `grep -a` forces textual scanning even for files git detects as
# binary, so a secret embedded in a binary blob is still caught AS LONG AS it
# appears as a contiguous byte run identical to the plaintext value (e.g. an
# ASCII string baked into a compiled artifact). Values that are transformed
# (base64/hex/escaped/split across lines/reversed/etc.) are NOT caught by
# this check. That is a known gap — it is not a claimed guarantee.
#
# 2026-08-05: SPELLING VARIANTS. This check used `grep -a -c -F` on the raw
# value, i.e. it was CASE SENSITIVE, and it required the exact separators of
# the credential file. Tools in this project emit MAC addresses in other
# spellings (nmcli / OpenOCD / some IDF logs use UPPERCASE), so a staged file
# could contain the BSSID in a spelling this guard never looked for — and the
# guard would report "clean". The redaction tool shared the same blind spot,
# so neither could catch the other's miss.
#
# The fix here is deliberately NOT the same mechanism used by
# scripts/redact_secrets.sh (which substitutes with sed regexes). This script
# NORMALISES the staged content (lower-case; for MAC-shaped values it also
# strips ':' '.' '-') and then does a plain fixed-string search. Two different
# implementations do not share one blind spot. See redact_secrets.sh header.
#
# WIFI_CREDS may point the check at a different credential file. That exists so
# the guard can be exercised with FAKE values in a scratch repository — a guard
# that has never been demonstrated to block anything is not a guard.

set -u

REPO_ROOT=$(git rev-parse --show-toplevel) || exit 1
CREDS="${WIFI_CREDS:-$REPO_ROOT/esp/boot/wifi_credentials.sh}"

if [ ! -f "$CREDS" ]; then
    echo "secret-guard: FAIL (not a silent pass) — $CREDS not found on this machine." >&2
    echo "secret-guard: cannot verify staged content is credential-free; refusing to pass." >&2
    echo "secret-guard: if this machine intentionally never holds creds, use: git commit --no-verify" >&2
    exit 1
fi

VAR_NAMES="WIFI_STA_SSID WIFI_STA_PASS WIFI_STA_BSSID"

# NUL-delimited list of staged files that still exist after the commit
# (added/copied/modified/renamed — deletions have no content to scan).
mapfile -d '' -t STAGED_FILES < <(git diff --cached --name-only --diff-filter=ACMR -z)

if [ "${#STAGED_FILES[@]}" -eq 0 ]; then
    exit 0
fi

TMP_HITS=$(mktemp)
trap 'rm -f "$TMP_HITS"' EXIT

for VARNAME in $VAR_NAMES; do
    VALUE=$(
        set +u
        # shellcheck disable=SC1090
        . "$CREDS" >/dev/null 2>&1
        eval "printf '%s' \"\${$VARNAME:-}\""
    )
    # Skip unset/empty/too-short values — a too-short value would produce
    # meaningless matches, not a stronger check.
    if [ -z "$VALUE" ] || [ "${#VALUE}" -lt 4 ]; then
        unset VALUE
        continue
    fi

    # Decide by SHAPE, not by variable name: a value that looks like a MAC gets
    # separator-insensitive treatment. Deciding by name would silently skip a
    # newly added variable.
    if printf '%s' "$VALUE" | grep -qE '^[0-9A-Fa-f]{2}([-:.][0-9A-Fa-f]{2}){5}$'; then
        NEEDLE=$(printf '%s' "$VALUE" | tr 'A-Z' 'a-z' | tr -d '\-:.')
        NORMALISE=(tr -d '\-:.')
    else
        NEEDLE=$(printf '%s' "$VALUE" | tr 'A-Z' 'a-z')
        NORMALISE=(cat)
    fi

    for FILE in "${STAGED_FILES[@]}"; do
        [ -z "$FILE" ] && continue
        COUNT=$(git show ":$FILE" 2>/dev/null | tr 'A-Z' 'a-z' | "${NORMALISE[@]}" \
                | grep -a -c -F -- "$NEEDLE")
        COUNT=${COUNT:-0}
        if [ "$COUNT" -gt 0 ] 2>/dev/null; then
            echo "$VARNAME|$FILE|$COUNT" >> "$TMP_HITS"
        fi
    done
    unset VALUE NEEDLE NORMALISE
done

if [ -s "$TMP_HITS" ]; then
    echo "secret-guard: BLOCKED — staged content matches a Wi-Fi credential value." >&2
    echo "secret-guard: (values are never printed by this tool)" >&2
    while IFS='|' read -r V F C; do
        echo "  - variable $V found in staged file: $F ($C match(es))" >&2
    done < "$TMP_HITS"
    echo "secret-guard: remove/redact the value, or 'git reset <file>' to unstage, then retry." >&2
    exit 1
fi

exit 0
