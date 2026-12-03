#!/usr/bin/env python3
#
#  TOPPERS/FMP3 ESP32-P4 移植 — 段T7（2026-08-18）
#  「IO エキスパンダ 0x44 へ書く経路が、この構成にリンクされていないこと」を
#  ビルドのたびに検査する（fail-closed）。
#
#  ============================================================================
#  なぜ要るか
#  ============================================================================
#  Tab5 の 0x44（PI4IOE5V6408 #2・U7）には **P4 = PWROFF_PLUSE**（電源断）と
#  **P0 = WLAN_PWR_EN** が繋がっている。本プロジェクトはここへ書かないことを
#  絶対条件にしている。
#
#  ところが**上流の M5 のコードは、Tab5 を認識すると必ずここへ書く**:
#
#    - `m5/M5Unified/src/utility/Power_Class.cpp` `Power_Class::begin()` の
#      `reg_array_0x44`（5 レジスタ。`IO_DIR` の bit4 を出力に設定する）。
#      `M5Unified::_begin()` はこれを**無条件に**呼ぶ。
#    - `m5/M5GFX/src/M5GFX.cpp` の Tab5 autodetect の `reg_data_io2`
#      （`pi4io2_i2c_addr = 0x44`）。
#
#  ⇒ 「呼ばないから大丈夫」ではなく、**リンクされていないことを機械で確かめる**。
#
#  ============================================================================
#  何を検査するか（2 系統。どちらか一方では足りない）
#  ============================================================================
#  (A) オブジェクト側: `M5Unified` / `Power_Class` / `M5GFX` 由来のオブジェクトが
#      1 つも入っていないこと。加えて `lgfx::v1::i2c::*`（上流の I2C 層）を
#      **参照も定義もしていない**こと（これが入ると autodetect が 0x44 へ
#      到達できるようになる）。
#
#  (B) ソース側: この構成がコンパイルするソースの中で、I2C の**書き**の
#      入口（`p4disp_i2c_write_reg` / `p4disp_i2c_write_read` / 各ファイルの
#      `s_rmw`）に渡る第 1 引数（＝スレーブアドレス）を全数列挙し、
#        - 定数に解決できる → その値が 0x44 でないこと
#        - 変数（転送）      → **明示の allowlist に載っていること**
#      を確かめる。allowlist に無い変数渡しが 1 つでも現れたら**落ちる**。
#      ＝「新しい書込み経路を黙って足せない」ことを構造で担保する。
#
#  (A) だけでは、本 repo 側のコードが 0x44 へ書く事故を捕まえられない。
#  (B) だけでは、上流のコードがリンクされる事故を捕まえられない。
#
#  **これでも足りない**（正直に）: (A)(B) はどちらも静的な検査であり、
#  「間接的に 0x44 の値が変わる」経路（例: 0x43 への read-modify-write を
#  間違える）は捕まえられない。それは実機の読み比べ（判定 U7-1e:
#  `M5.begin()` の前後で 0x44 の 8 レジスタを読んで一致を見る）が担当する。
#
#  使い方:
#      python3 cmake/a1_p4_m5u_exp44_audit.py <build-dir> [オブジェクト...]
#      python3 cmake/a1_p4_m5u_exp44_audit.py --selftest      （positive control）
#
import os
import re
import subprocess
import sys
import tempfile

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

#  禁止アドレス（7bit）
FORBIDDEN = 0x44

#  リンクされてはならない上流 TU（オブジェクトのファイル名で見る）
FORBIDDEN_OBJ = ("M5Unified", "Power_Class", "M5GFX")

#  書きの入口（第 1 引数がスレーブアドレス）
WRITE_ENTRIES = ("p4disp_i2c_write_reg", "p4disp_i2c_write_read", "s_rmw")

#  第 1 引数が「変数」である呼出しの allowlist。
#  **書式**: (ファイルの repo 相対パス, 呼ばれる関数, 変数名, 理由)
#  ここに無い変数渡しが現れたら fail-closed で落ちる。
VAR_ALLOWLIST = {
    # `s_rmw()` / `p4touch_read_at()` は自分の引数をそのまま転送する
    # ラッパである。**その呼び元も同じ検査で全数見ている**ので、
    # ここを許しても穴にはならない。
    ("esp/p4disp/p4disp_tab5.c",       "p4disp_i2c_write_reg", "addr"),
    ("esp/p4touch/p4touch_st7123.c",   "p4disp_i2c_write_reg", "addr"),
    ("esp/p4touch/p4touch_st7123.c",   "p4disp_i2c_write_read", "addr7"),
    ("esp/p4sdio/p4sdio_board.c",      "p4disp_i2c_write_reg", "addr7"),
}

#  C の型・修飾子（関数**定義**の第 1 引数を呼出しと誤認しないため）
C_TYPES = {
    "uint8_t", "uint16_t", "uint32_t", "int8_t", "int16_t", "int32_t",
    "int", "unsigned", "char", "void", "const", "bool", "static", "size_t",
}


def say(msg):
    print("[a1-p4-m5u-exp44] " + msg)


# ---------------------------------------------------------------- (A)
def audit_objects(objs):
    """リンクされるオブジェクトに上流の 0x44 書込み TU が居ないこと。"""
    bad = []
    for o in objs:
        base = os.path.basename(o)
        for f in FORBIDDEN_OBJ:
            if base.startswith(f + "."):
                bad.append((base, f))
    if bad:
        for base, f in bad:
            say("NG: 上流 TU がリンクされている: %s（%s）" % (base, f))
        return False
    say("OK: 上流の 0x44 書込み TU（%s）は 1 つもリンクされていない (%d obj)"
        % ("/".join(FORBIDDEN_OBJ), len(objs)))

    #  `lgfx::v1::i2c::*` を参照も定義もしていないこと
    nm = os.environ.get("A1_NM", "riscv32-esp-elf-nm")
    try:
        out = subprocess.run([nm, "-A"] + list(objs), capture_output=True,
                             text=True).stdout
    except FileNotFoundError:
        say("NG: nm が見つからない（%s）。検査できないので落とす。" % nm)
        return False
    hits = [ln for ln in out.splitlines() if "_ZN4lgfx2v13i2c" in ln]
    if hits:
        say("NG: lgfx::v1::i2c の記号がリンク閉包に居る（%d 件）" % len(hits))
        for h in hits[:5]:
            say("    " + h)
        return False
    say("OK: lgfx::v1::i2c の記号は 0 件（上流 I2C 層は入っていない）")
    return True


# ---------------------------------------------------------------- (B)
def sources_of(build_dir):
    """この構成が実際にコンパイルするソースを build.ninja から採る。"""
    nj = os.path.join(build_dir, "build.ninja")
    if not os.path.isfile(nj):
        return None
    text = open(nj, encoding="utf-8", errors="replace").read()
    srcs = set()
    for m in re.finditer(r"(\S+\.(?:c|cpp|cc|cxx))\b", text):
        p = m.group(1)
        if p.startswith(REPO + os.sep) and os.path.isfile(p):
            srcs.add(p)
    return sorted(srcs)


def macro_table(extra_files=()):
    """
    repo のヘッダ ＋ 検査対象のソースそのものから `#define NAME <整数>` を拾う。
    **ソースも見る**のは、アドレスの定数がヘッダではなく `.c` の冒頭に
    置かれていることがあるため（例: `esp/p4disp/p4disp_tab5.c` の `TAB5_EXP1`）。
    ここを見落とすと「解決できない」で落ち、fail-closed が**過剰に**発火する。
    """
    tab = {}
    pat = re.compile(r"^\s*#\s*define\s+([A-Za-z_]\w*)\s+"
                     r"\(?\s*(0[xX][0-9a-fA-F]+|\d+)\s*[uU]?\s*\)?\s*(?:/\*|//|$)")
    files = []
    for base in ("esp", os.path.join("fmp3", "target")):
        for root, _dirs, fns in os.walk(os.path.join(REPO, base)):
            for fn in fns:
                if fn.endswith((".h", ".hpp")):
                    files.append(os.path.join(root, fn))
    files.extend(extra_files)
    for p in files:
        try:
            for ln in open(p, encoding="utf-8", errors="replace"):
                m = pat.match(ln)
                if m:
                    tab.setdefault(m.group(1), int(m.group(2), 0))
        except OSError:
            pass
    return tab


def audit_sources(srcs):
    macros = macro_table(srcs)
    call = re.compile(r"\b(" + "|".join(WRITE_ENTRIES) +
                      r")\s*\(\s*([A-Za-z_]\w*|0[xX][0-9a-fA-F]+|\d+)")
    ok = True
    n_sites = 0
    for p in srcs:
        rel = os.path.relpath(p, REPO)
        try:
            lines = open(p, encoding="utf-8", errors="replace").read().splitlines()
        except OSError:
            continue
        for i, ln in enumerate(lines, 1):
            for m in call.finditer(ln):
                fn, arg = m.group(1), m.group(2)
                if arg in C_TYPES:
                    continue            # 関数**定義**（呼出しではない）
                n_sites += 1
                if re.match(r"^(0[xX][0-9a-fA-F]+|\d+)$", arg):
                    val = int(arg, 0)
                elif arg in macros:
                    val = macros[arg]
                else:
                    if (rel, fn, arg) in VAR_ALLOWLIST:
                        say("  許可（転送）: %s:%d %s(%s ...)" % (rel, i, fn, arg))
                        continue
                    say("NG: 解決できない第 1 引数（allowlist にも無い）: "
                        "%s:%d %s(%s ...)" % (rel, i, fn, arg))
                    ok = False
                    continue
                mark = "NG" if val == FORBIDDEN else "  "
                say("%s %s:%d %s(0x%02x ...)" % (mark, rel, i, fn, val))
                if val == FORBIDDEN:
                    say("NG: **0x44 へ書く呼出しが在る**: %s:%d" % (rel, i))
                    ok = False
    say(("OK" if ok else "NG") +
        ": 書きの入口の呼出しを %d 件すべて確かめた（対象ソース %d 本）"
        % (n_sites, len(srcs)))
    return ok


# ---------------------------------------------------------------- selftest
def selftest():
    """
    positive control。**この実演が無ければ「0 件」は何も言っていない**
    （検査が空振りしているだけかもしれない）。
    """
    allpass = True

    #  PC-1: 0x44 への直接の書込みを検出するか
    with tempfile.TemporaryDirectory(dir=os.path.join(REPO, "esp")) as d:
        f = os.path.join(d, "pc1.c")
        open(f, "w").write("void t(void){ p4disp_i2c_write_reg(0x44, 5, 1); }\n")
        say("--- PC-1: 0x44 への直書き（検出できなければ検査は無意味） ---")
        r = audit_sources([f])
        say("PC-1 %s" % ("PASS（落ちた）" if not r else "FAIL（見逃した）"))
        allpass &= (not r)

    #  PC-2: 0x43 への書込みは通す（always-fail ではないこと）
    with tempfile.TemporaryDirectory(dir=os.path.join(REPO, "esp")) as d:
        f = os.path.join(d, "pc2.c")
        open(f, "w").write("void t(void){ p4disp_i2c_write_reg(0x43, 5, 1); }\n")
        say("--- PC-2: 0x43 への書込み（これは通らなければならない） ---")
        r = audit_sources([f])
        say("PC-2 %s" % ("PASS（通った）" if r else "FAIL（always-fail）"))
        allpass &= r

    #  PC-3: allowlist に無い変数渡しを検出するか
    with tempfile.TemporaryDirectory(dir=os.path.join(REPO, "esp")) as d:
        f = os.path.join(d, "pc3.c")
        open(f, "w").write(
            "void t(unsigned char a){ p4disp_i2c_write_reg(a, 5, 1); }\n")
        say("--- PC-3: 未登録の変数渡し（fail-closed の実演） ---")
        r = audit_sources([f])
        say("PC-3 %s" % ("PASS（落ちた）" if not r else "FAIL（素通しした）"))
        allpass &= (not r)

    #  PC-4: 上流 TU がリンクされたら検出するか
    say("--- PC-4: Power_Class.cpp.obj がリンクされた場合 ---")
    r = audit_objects(["/tmp/Power_Class.cpp.obj"])
    say("PC-4 %s" % ("PASS（落ちた）" if not r else "FAIL（見逃した）"))
    allpass &= (not r)

    say("selftest: " + ("ALL PASS" if allpass else "**不成立**"))
    return allpass


def main():
    if len(sys.argv) >= 2 and sys.argv[1] == "--selftest":
        return 0 if selftest() else 1
    if len(sys.argv) < 2:
        say("使い方: a1_p4_m5u_exp44_audit.py <build-dir> [objs...]")
        return 2
    build_dir = sys.argv[1]
    objs = [o for o in sys.argv[2:] if o.endswith((".obj", ".o"))]

    srcs = sources_of(build_dir)
    if srcs is None:
        say("NG: build.ninja が無い: %s（検査できないので落とす）" % build_dir)
        return 1
    ok = audit_sources(srcs)
    if objs:
        ok = audit_objects(objs) and ok
    else:
        say("NG: オブジェクトが 1 つも渡されていない（検査できないので落とす）")
        ok = False
    if not ok:
        say("**検査に落ちた。ビルドを止める。**")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
