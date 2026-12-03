#  build_*.sh 共通の成否判定ライブラリ
#
#  ============================================================================
#  設計の核: 「宣言しなければ失敗」（fail-closed）
#  ============================================================================
#
#  本ライブラリの中心は build_guard_init / build_success の対である。
#
#  【解こうとしている問題】
#  シェルスクリプトの終了ステータスは「最後に実行されたコマンドのrc」であり、
#  既定が **成功(0)** である。このため「判定を書き忘れる」と黙って成功を報告する
#  ＝ **fail-open** になる。実例（2026-07-17 時点で実在した欠陥）：
#
#    if [ -n "$OBJS" ]; then
#      $GCC ... -o fmp_xip.elf $OBJS > xiplink.log 2>&1
#      echo "link=$? (fmp_xip.elf: ...)"        # ← rc を echo に食わせて捨てている
#      grep -iE "error|..." xiplink.log | head  # ← パイプの rc は head のもの
#      if [ -f fmp_xip.elf ]; then              # ← else が無い
#        ...
#      fi                                       # ← 条件偽なら if 全体が rc=0
#    fi                                         # ← スクリプト末尾＝ exit 0
#
#  リンクが失敗して fmp_xip.elf が生成されなくても **exit 0**。しかも $d は
#  冒頭で rm -rf 済みなので「何も生成せずに成功を報告」する。LX6 seam 4本
#  （Wi-Fi正準 build_seam_s3_wifi_espidf_esp32.sh、W3正準 build_seam_s3_bt_
#  classic_spp_espidf_esp32.sh、build_seam_s3_ble_espidf_esp32.sh、
#  build_seam_s3_ble_esp32.sh）が実際にこの状態だった。
#
#  【なぜ「気をつける」では直らないか】
#  同種の欠陥がこの1日で5件出ており、しかも**この件を調査したエージェント自身の
#  検証ハーネスにも同型の欠陥**があった（strip を PATH 無し + `|| true` で呼び、
#  一度も実行されていなかった）。「書く人が注意する」で防げないことの実証である。
#  したがって **既定値を反転させる**：判定を書き忘れたら**落ちる**ようにする。
#
#  【やり方】
#  build_guard_init が EXIT トラップを張り、「build_success を通っていない
#  終了は、たとえ rc=0 でも失敗として非0で終える」を強制する。成功を報告する
#  唯一の経路が build_success になるため、上の壊れた構造はそのままでも
#  **exit 90 で落ちる**（＝ false pass が構造的に不可能）。
#
#      #!/bin/bash
#      set -u
#      REPO="${REPO:-$HOME/TOPPERS/esp32_s3}"
#      . "$REPO/esp/boot/build_check.sh"
#      build_guard_init                       # ← 以降、既定は失敗
#      ...
#      make > build.log 2>&1; MAKE_RC=$?
#      check_make_result "$MAKE_RC" build.log || exit 1
#      require_file fmp_xip.elf "XIP link" xiplink.log
#      ...
#      build_success "built: $d/app_xip.bin"  # ← ここを通った時だけ exit 0
#
#  【set -e / set -u との関係】
#  EXIT トラップはあらゆる終了経路（正常終了・exit・set -e による中断・
#  未定義変数による中断）で発火するため、set -e の有無に依存しない。
#  set -e を新たに足す必要はない（既存スクリプトは set -u のみが大半で、
#  set -e を後付けすると「rc!=0 が正常」な箇所＝make の fmp オーバーフロー等で
#  誤爆する。2026-07-17 の欠陥#3 build_seam_s3_hello_flashxip_esp32s3.sh が
#  まさにこれで常時失敗していた）。本ライブラリは set -e を要求しない。
#  ただし build_guard_init は set -e 下でも動く（トラップ内で rc を保存する）。
#
#  【契約のパラメータ化】
#  「成功」の定義はスクリプトごとに違う。一律の判定は作れないので契約を渡す：
#    - make の fmp ターゲット失敗を許すか      -> check_make_result の第3引数
#                                                 (tolerate-fmp | strict)
#    - どの生成物が存在すれば成功か            -> require_file を必要なだけ並べる
#      seam(hello/smp): fmp が要る            -> require_file fmp
#      XIP(esp/ble/spp): fmp は不在が正常     -> require_file しない。
#                                                 fmp_xip.elf / app_xip.bin を見る
#    - ライブラリ系(fail カウンタ方式)         -> require_zero_fail
#
#  ============================================================================

#  make 失敗検出
#
#  従来の各スクリプトの「compile FAILED」判定は
#      [ ! -d objs ] || [ "$(ls objs/*.o | grep -vc cfg1_out)" -lt 5 ]
#  ＝「objs/*.o が5個以上あるか」を見ているだけだった。そのため make が
#  途中（実測例：65個中40個目の chip_rom_libc.o）で停止しても素通りし、
#  後段のリンクで undefined reference という**二次症状**に化けて真因を
#  隠した（非公開作業記録/20260717-s3-wifi-build-broken-by-rom-libc/ の実害。
#  README §6・evidence-00 §5-3 が「make の終了ステータスを見るようにすれば
#  一次症状で止まる」と指摘）。
#
#  ただし「make の exit status != 0 なら失敗」という単純な判定は誤り。
#  XIP系スクリプトでは make の最終リンクターゲット `fmp`（SRAM向けリンク）が
#  DRAM/IRAM溢れで失敗するのが**正常動作**である（そのために後段で
#  XIP用リンカスクリプトで貼り直している）。実測でも成功ビルドの build.log は
#      make: *** [Makefile:454: fmp] Error 1
#  で終わる。したがって **失敗したターゲット名**を見て、`fmp` 以外
#  （＝ objs/*.o のコンパイル失敗）が1つでもあれば致命として止める。
#
#  使い方：
#      make > build.log 2>&1; MAKE_RC=$?
#      check_make_result "$MAKE_RC" build.log || exit 1
#
#  第3引数に strict を渡すと `fmp` のリンク失敗も致命として扱う
#  （XIPで貼り直さない＝fmp をそのまま使うスクリプト向け）。

#  objdump による命令検査のカウント（F-6(b) 対策）
#
#  従来の各所の書き方は
#      LSI=$(xtensa-esp32-elf-objdump -d "$LIB" 2>/dev/null | grep -cE "...")
#  で、objdump が不在／失敗しても stderr が捨てられて出力が空になり、
#  grep -c が **0** を返す。ログには「lsi/ssi (0が必須): 0」と出るため
#  **検査できていないのに合格に見える**（非公開作業記録/20260716-migration-defect-review/
#  findings.md F-6(b)「失敗時0偽装」）。これは build_seam_s3_*.sh の
#  「compile FAILED 判定が .o の個数だけ」と同じ“失敗を隠す検査”である。
#
#  本関数は失敗時に 0 を返さず、ERROR(...) という**数値でない文字列**を返して
#  非0で戻る。呼び出し側の echo にそのまま載るため、見落としようがなくなる。
#
#  使い方：
#      SALT=$(objdump_count xtensa-esp32s3-elf-objdump "$LIB" "\t(salt|saltu)\b")
#
#  ツールチェーンの選択（esp32 か esp32s3 か）は呼び出し側の責任。
#    LX6 のライブラリに対して意図的に esp32s3-elf-objdump を使っている箇所が
#    ある（salt/saltu は LX6 の objdump が誤デコードするため。
#    build_mbedtls_tls_esp32.sh の冒頭コメント参照）。これは仕様であり
#    バグではないので、本関数はツールチェーン名を勝手に補正しない。
objdump_count() {
  local od="$1"
  local lib="$2"
  local pat="$3"
  local out

  if ! command -v "$od" > /dev/null 2>&1; then
    echo "ERROR(objdump不在:$od)"
    return 1
  fi
  if [ ! -f "$lib" ]; then
    echo "ERROR(ライブラリ不在:$lib)"
    return 1
  fi
  if ! out=$("$od" -d "$lib" 2>&1); then
    echo "ERROR(objdump失敗:$od)"
    return 1
  fi
  printf '%s\n' "$out" | grep -cE "$pat"
  return 0
}

check_make_result() {
  local rc="$1"
  local log="$2"
  local mode="${3:-tolerate-fmp}"
  local targets bad

  if [ "$rc" -eq 0 ]; then
    return 0
  fi

  #  「make: *** [Makefile:454: fmp] Error 1」から失敗ターゲット名 fmp を取り出す。
  #  make のバージョンにより「make: *** [fmp] Error 1」形式（Makefile:行番号 が
  #  付かない）もあるため、両方に対応する。
  targets=$(grep -aE '^make(\[[0-9]+\])?: \*\*\* \[' "$log" 2>/dev/null \
            | sed -E 's/.*\*\*\* \[//; s/\].*//; s/^.*:[[:space:]]*//' \
            | sort -u)

  if [ -z "$targets" ]; then
    #  rc!=0 なのに *** 行が無い＝make 自体が起動できない等の異常。
    #  握り潰さず必ず落とす。
    echo "make FAILED (rc=$rc) — 失敗ターゲットを特定できず。$log の末尾:"
    tail -20 "$log"
    return 1
  fi

  if [ "$mode" = "strict" ]; then
    bad="$targets"
  else
    bad=$(printf '%s\n' "$targets" | grep -v '^fmp$')
  fi

  if [ -n "$bad" ]; then
    echo "compile FAILED (make rc=$rc, 失敗ターゲット: $(printf '%s' "$bad" | tr '\n' ' '))"
    grep -aiE "error:|fatal error" "$log" | grep -v "in function" | sort -u | head -30
    return 1
  fi

  #  fmp（SRAMリンク）のみの失敗＝XIPで貼り直す前提の想定内。
  return 0
}

# ============================================================================
#  fail-closed ガード（本ライブラリの中心。冒頭の設計コメント参照）
# ============================================================================

#  build_success を通ったか。0=未宣言（＝失敗扱い）。
#  既定が「失敗」であることが本設計の全て。
_BUILD_GUARD_SUCCESS=0
_BUILD_GUARD_ACTIVE=0
_BUILD_GUARD_NAME=""
_BUILD_GUARD_PID=""

#  EXIT トラップ本体。
#  「build_success を通っていない終了」は必ず非0にする。
_build_guard_on_exit() {
  local rc=$?

  #  サブシェルからの exit ではトラップを効かせない（親のトラップが継承される
  #  ケースがあるため、PID を見て自分が張った側でのみ判定する）。
  if [ "${BASHPID:-$$}" != "$_BUILD_GUARD_PID" ]; then
    return 0
  fi

  if [ "$_BUILD_GUARD_SUCCESS" -eq 1 ]; then
    #  正規の成功宣言を通った。rc はそのまま 0。
    exit 0
  fi

  if [ "$rc" -eq 0 ]; then
    #  これが本ライブラリの存在理由。
    #  「最後のコマンドがたまたま成功した」だけで成功を報告しようとしている。
    echo "" >&2
    echo "BUILD FAILED: ${_BUILD_GUARD_NAME:-build} が build_success を宣言せずに終了した。" >&2
    echo "  終了時の rc=0 だが、これは『最後に実行されたコマンドが成功した』という" >&2
    echo "  意味しか持たない（生成物ができた保証にならない）。成功を主張するには" >&2
    echo "  スクリプト末尾で build_success を呼ぶこと。判定が途中で抜けた場合は" >&2
    echo "  その経路にも require_file 等の明示的な失敗判定を置くこと。" >&2
    exit 90
  fi

  echo "" >&2
  echo "BUILD FAILED: ${_BUILD_GUARD_NAME:-build} (rc=$rc)" >&2
  exit "$rc"
}

#  ガードを有効化する。スクリプト冒頭（REPO 定義直後）で呼ぶこと。
#  第1引数は任意の表示名（省略時は $0 のbasename）。
build_guard_init() {
  _BUILD_GUARD_SUCCESS=0
  _BUILD_GUARD_ACTIVE=1
  _BUILD_GUARD_PID="${BASHPID:-$$}"
  _BUILD_GUARD_NAME="${1:-$(basename "${0:-build}")}"
  trap _build_guard_on_exit EXIT
}

#  成功を宣言する。**これがスクリプトが exit 0 できる唯一の経路**。
#  引数があれば成果物の要約として出力する。
build_success() {
  if [ "$_BUILD_GUARD_ACTIVE" -ne 1 ]; then
    echo "BUG: build_success が build_guard_init 無しで呼ばれた" >&2
    exit 91
  fi
  if [ "$#" -gt 0 ]; then
    echo "$*"
  fi
  _BUILD_GUARD_SUCCESS=1
  exit 0
}

#  生成物の存在を要求する。無ければ診断を出して非0で終える。
#      require_file fmp_xip.elf "XIP link" xiplink.log
#  第2引数=工程名（メッセージ用）、第3引数=関連ログ（あれば抜粋を出す）。
#  ディレクトリやサイズ0のファイルは「生成物あり」と見なさない。
require_file() {
  local f="$1"
  local what="${2:-artifact}"
  local log="${3:-}"

  if [ -f "$f" ] && [ -s "$f" ]; then
    return 0
  fi

  echo "$what FAILED: $f が生成されていない$([ -e "$f" ] && echo "（存在するがサイズ0/通常ファイルでない）")" >&2
  if [ -n "$log" ] && [ -f "$log" ]; then
    echo "--- $log (抜粋) ---" >&2
    grep -aiE "error|undefined reference|overflow|will not fit|cannot find" "$log" \
      | grep -v "in function" | sort -u | head -30 >&2
    echo "--- $log (末尾) ---" >&2
    tail -10 "$log" >&2
  fi
  exit 1
}

#  実行可能ファイルを要求する（seam の fmp 等）。
require_exe() {
  local f="$1"
  local what="${2:-artifact}"
  local log="${3:-}"

  if [ -x "$f" ] && [ -s "$f" ]; then
    return 0
  fi
  echo "$what FAILED: $f が生成されていない（実行可能でない）" >&2
  if [ -n "$log" ] && [ -f "$log" ]; then
    echo "--- $log (抜粋) ---" >&2
    grep -aiE "error:|fatal error|undefined ref" "$log" | grep -v "in function" | head -20 >&2
  fi
  exit 1
}

#  ツールチェーンが実際に起動できることを検査する（2026-08-04 追記）。
#
#  【解こうとしている問題】依存ライブラリビルダ14本のうち4本（sdspi×2/i2s/psram）は
#  `export PATH=...`が無いまま`$CC`/`$AR`を直接呼んでいた。素の環境（トゥールチェーンが
#  PATHに無いシェル）で走らせると、**スクリプトが .a や中間 .o を書き換え/削除した後に
#  なって初めてコンパイラが見つからず落ちる**。結果、正常な .a が壊れた状態で残る
#  （2026-08-03のH4再発は「古い.aが残っていたこと」が原因であり、その.aを破壊してから
#  失敗する経路は同種の再発を招く）。
#  `export PATH=...`を足すだけでは不十分——他10本のうち3本（bt_hal esp32・mbedtls_tls
#  s3/esp32）は既に`export PATH`を持ちながら、`rm -f "$OUT/lib*.a" "$OBJ"/*.o`を
#  **コンパイル試行より前**に無条件実行しており、PATHが誤っていれば同じ穴を踏む。
#  sdspi×2は`rm -f "$OUT/libsdspi.a"`をコンパイル試行の**後**（ar直前）に無条件実行
#  しており、全コンパイルが失敗しても対象.aを消してしまう。
#
#  【対処】`command -v`（PATH上に名前があるか）だけでなく`--version`が実際に通るか
#  まで確認する。`command -v`だけでは「PATHに無関係な同名バイナリが解決される」
#  「見つかるが起動できない」を見逃す。**.a/.oを触る最初の行より前に呼ぶこと**。
#  失敗時は診断を出して非0で終わる（build_guard_initのEXITトラップと整合、
#  build_success未宣言なので既定どおり非0で終わる）。
#
#  使い方（rm/mkdir/コンパイルより前、CC/AR定義の直後）：
#      CC=xtensa-esp32s3-elf-gcc; AR=xtensa-esp32s3-elf-ar
#      require_toolchain "$CC" "$AR"
require_toolchain() {
  local tool

  for tool in "$@"; do
    if ! command -v "$tool" > /dev/null 2>&1; then
      echo "TOOLCHAIN FAILED: '$tool' が PATH に見つからない（xtensa-esp-elf esp-14系が要る。" \
           "esp-15はブートハング既知のため禁止）。生成物には触れていない。" >&2
      exit 1
    fi
    if ! "$tool" --version > /dev/null 2>&1; then
      echo "TOOLCHAIN FAILED: '$tool' は PATH にあるが起動できない（--version が失敗）。" \
           "PATH解決先: $(command -v "$tool")。生成物には触れていない。" >&2
      exit 1
    fi
  done
}

#  ライブラリ系スクリプトの fail カウンタを判定する。
#  従来の
#      [ "$fail" -gt 0 ] && echo "--- エラー先頭 ---" && grep ... | head -12
#  という書き方は**スクリプト末尾に置かれると終了ステータスが反転する**
#  （fail=0 のとき [ 0 -gt 0 ] が偽 → && 連鎖が短絡 → rc=1 ＝
#  「成功したのに失敗を報告」。逆に fail=3 なら最後の head が rc=0 ＝
#  「失敗したのに成功を報告」）。実測で確認済み。
#      require_zero_fail "$fail" "$OUT/build_err.log" libsupplicant.a
require_zero_fail() {
  local fail="$1"
  local log="${2:-}"

  if [ "$fail" -eq 0 ]; then
    return 0
  fi

  echo "COMPILE FAILED: $fail 個のソースがコンパイルに失敗した" >&2
  if [ -n "$log" ] && [ -f "$log" ]; then
    echo "--- エラー種別(distinct) ---" >&2
    grep -aE "fatal error:|error:" "$log" \
      | sed -E 's#^[^ ]*/([^/]+\.[ch]):[0-9]+:[0-9]+:#\1:#' \
      | sed -E "s/'[^']*'/'X'/g" | sort | uniq -c | sort -rn | head -20 >&2
  fi
  exit 1
}
