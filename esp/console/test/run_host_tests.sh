#!/bin/bash
#
#  esp/console と esp/demo_tab5 の純ロジックをホストの gcc で単体テストする。
#  使い方: bash esp/console/test/run_host_tests.sh   （rc=0 で ALL PASS）
#
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
CON="$(cd "$HERE/.." && pwd)"
DEMO="$(cd "$CON/../demo_tab5" 2>/dev/null && pwd || echo "$CON/../demo_tab5")"
OUT="${OUT:-$(mktemp -d)}"
CC="${HOSTCC:-gcc}"
CFLAGS="-std=c99 -Wall -Wextra -Werror -O0 -g -DCONSOLE_HOST_TEST -I$HERE -I$CON -I$DEMO"
fail=0

run() {	# run <name> <sources...>
	local name="$1"; shift
	if ! $CC $CFLAGS -o "$OUT/$name" "$@" >"$OUT/$name.build.log" 2>&1; then
		echo "BUILD FAIL: $name"; sed -n 1,20p "$OUT/$name.build.log"; fail=1; return
	fi
	if ! "$OUT/$name"; then
		echo "FAIL: $name"; fail=1; return
	fi
	echo "PASS: $name"
}

run test_console_sio "$HERE/test_console_sio.c" "$HERE/host_stubs.c" \
	"$CON/console_sio.c" "$CON/sio_mux.c"
[ -f "$HERE/test_term_model.c" ] && run test_term_model "$HERE/test_term_model.c" "$CON/term_model.c"
[ -f "$HERE/test_kbd_layout.c" ] && run test_kbd_layout "$HERE/test_kbd_layout.c" "$DEMO/kbd_layout.c"
CP="$(cd "$CON/../demo_cardputer" 2>/dev/null && pwd || echo "$CON/../demo_cardputer")"
[ -f "$HERE/test_cardputer_keymap.c" ] && CFLAGS="$CFLAGS -I$CP" run test_cardputer_keymap "$HERE/test_cardputer_keymap.c" "$CP/cardputer_keymap.c"
[ -f "$HERE/test_tca8418.c" ] && CFLAGS="$CFLAGS -I$CP" run test_tca8418 "$HERE/test_tca8418.c" "$CP/tca8418.c"

if [ $fail -eq 0 ]; then echo "ALL PASS"; exit 0; fi
echo "SOME FAILED"; exit 1
