#!/usr/bin/env python3
#
#  実機のコンソール出力に**ホスト側の時刻を付けて**採取し、指定した行の周期を測る。
#  ============================================================================
#  ESP32-P4 統合 段5（2026-08-15）。判定基準: 非公開作業記録/20260815-p4-stage5/AC.md AC-1
#
#  なぜ要るか:
#    段4 は「62 秒の採取に tick が 31 個」から周期 約1.94s を出した。これは
#    採取全体の壁時計を件数で割る方法で、boot 時間・採取の開始/終了の切れ端が
#    そのまま誤差になる（段4 も「うち boot に約 2 秒」と断り書きが要った）。
#    段5 は「500ms 指定が 500ms か」を数 % の精度で判定するので、
#    **行ごとにホスト時刻を打って、連続する行の間隔を直接測る**。
#
#  測るもの・測らないもの:
#    - 測る: 連続する tick 行の**ホスト到着時刻の差**。板が既に走っている
#      ところへ後から繋ぐので、boot 時間は混ざらない。
#    - 測らない: 板の内部時刻（HRT）そのもの。ここで測るのは「FMP3 が 500ms と
#      思っている間隔が、実世界で何秒か」である。
#    - 誤差要因: USB-Serial/JTAG のバッファリングとホストのスケジューリング。
#      **1 行あたり数 ms 以下**であり、500ms の 5% (25ms) 判定には十分小さい
#      ——が、それを主張だけで済ませないために、本台本は**間隔の分布**
#      （min/max/平均/標準偏差）を必ず出す。ばらつきが大きければ判定を疑える。
#
#  安全:
#    - **読み取り専用**。この台本はポートへ 1 バイトも書かない（reset もしない）。
#    - 対象は MAC で指定し、by-id のパスを MAC から導く（別の板を掴まない）。
#      禁止 MAC 一覧に入っていたら開かない。
#
#  使い方:
#    python3 scripts/p4_tick_measure.py --mac XX:XX:XX:XX:98:86 \
#        --seconds 30 --pattern 'tick prc1 #([0-9]+)' --expect-ms 500 \
#        --out build/p4-tick.txt
#  終了コード: 0=測れた（判定は呼び手） / 1=測れない（行が足りない等） / 2=引数・環境の誤り
#
import argparse
import os
import re
import statistics
import sys
import time
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'esp', 'boot'))
from dut_registry import dut_mac  # 実機 MAC 台帳（esp/boot/dut_macs.local）

FORBIDDEN = {dut_mac(k) for k in (
    "c260", "a744", "c894",
    "86a8", "61b0", "f164",
    "7384", "5c64", "4a58",
)}


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--mac", required=True, help="対象板の MAC（by-id のパスをここから導く）")
    ap.add_argument("--seconds", type=float, default=30.0)
    ap.add_argument("--pattern", default=r"tick prc1 #([0-9]+)")
    ap.add_argument("--expect-ms", type=float, default=500.0)
    ap.add_argument("--min-samples", type=int, default=20,
                    help="この本数の間隔が取れなければ測定失敗として非 0 で終わる")
    ap.add_argument("--poll", type=float, default=0.02,
                    help="シリアル read のタイムアウト秒。**この粒度が時刻の量子化になりうる**ので"
                         "小さくして測り直せるようにしてある（測定器の分解能を疑えるようにする）")
    ap.add_argument("--warmup", type=float, default=4.0,
                    help="繋いでから最初の N 秒は**捨てる**。板は誰も読んでいない間に"
                         "syslog をため込んでおり、繋いだ瞬間に数百行が一気に届く"
                         "（実測: '51 messages are lost.' とともに tick #124→#500 が"
                         "同一時刻で並んだ）。これを平均に混ぜると周期が壊れる")
    ap.add_argument("--skip-first", type=int, default=2,
                    help="最初の N 本の一致行を捨てる（繋いだ瞬間に届く「溜まっていた分」を"
                         "平均へ混ぜない。**捨てた本数は必ず表示する**）")
    ap.add_argument("--out", default=None, help="時刻つき生ログの保存先")
    a = ap.parse_args()

    mac_lc = a.mac.lower()
    if mac_lc in FORBIDDEN:
        print(f"中止: MAC が禁止一覧にある: {a.mac}", file=sys.stderr)
        return 2
    port = ("/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_"
            + a.mac.upper() + "-if00")
    if not os.path.exists(port):
        print(f"中止: by-id が無い: {port}", file=sys.stderr)
        return 2

    try:
        import serial  # type: ignore
    except ImportError:
        print("中止: pyserial が無い。idf の python 環境で実行すること", file=sys.stderr)
        return 2

    rx = re.compile(a.pattern)
    #  dsrdtr/rtscts は触らない（USJ は制御線でリセットしない作りだが、
    #  余計な線を動かさないという方針を明示する）。
    ser = serial.Serial(port, 115200, timeout=a.poll)
    t_warm = time.monotonic() + a.warmup
    t_end = t_warm + a.seconds
    stamped = []   # (t, line)
    hits = []      # (t, seq or None)
    buf = b""
    first_chunk = True
    while time.monotonic() < t_end:
        chunk = ser.read(4096)
        now = time.monotonic()
        if not chunk:
            continue
        #  繋いだ瞬間の 1 回目の読みには「ホスト側/デバイス側に溜まっていた分」が
        #  まとめて入る。それらは**同じ時刻**が打たれるので間隔 0ms を作る
        #  （実測で最小 0.00ms が出た）。丸ごと捨てる。
        if first_chunk or (now < t_warm):
            #  warmup 中: 溜まっていた分をすべて捨てる（行の途中で切れている
            #  可能性があるので buf も捨てて、次の改行から読み直す）
            first_chunk = False
            buf = b""
            if b"\n" in chunk:
                buf = chunk.split(b"\n")[-1]
            continue
        buf += chunk
        while b"\n" in buf:
            raw, buf = buf.split(b"\n", 1)
            line = raw.decode("utf-8", "replace").rstrip("\r")
            stamped.append((now, line))
            m = rx.search(line)
            if m:
                seq = int(m.group(1)) if m.groups() else None
                hits.append((now, seq))
    ser.close()

    if a.out:
        os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
        with open(a.out, "w") as f:
            for t, line in stamped:
                f.write(f"{t:.6f} {line}\n")

    nskip = min(a.skip_first, max(0, len(hits) - 1))
    if nskip:
        hits = hits[nskip:]
    print(f"採取 {len(stamped)} 行 / 一致 {len(hits)} 行（先頭 {nskip} 本を捨てた）  port={port}")
    if len(hits) < a.min_samples + 1:
        print(f"測定失敗: 一致行が足りない（{len(hits)} 本・必要 {a.min_samples + 1} 本以上）",
              file=sys.stderr)
        return 1

    #  連番が飛んでいる区間は捨てる（採り落としを平均へ混ぜない）
    ivs = []
    gaps = 0
    for (t0, s0), (t1, s1) in zip(hits, hits[1:]):
        if s0 is not None and s1 is not None and s1 != s0 + 1:
            gaps += 1
            continue
        ivs.append(t1 - t0)
    if len(ivs) < a.min_samples:
        print(f"測定失敗: 連番の連続する間隔が足りない（{len(ivs)} 本・欠番 {gaps} 箇所）",
              file=sys.stderr)
        return 1

    mean = statistics.fmean(ivs)
    med = statistics.median(ivs)
    sd = statistics.pstdev(ivs)
    exp = a.expect_ms / 1000.0
    print(f"間隔 n={len(ivs)} 欠番={gaps}  "
          f"平均={mean * 1000:.2f}ms  中央値={med * 1000:.2f}ms  最小={min(ivs) * 1000:.2f}ms  "
          f"最大={max(ivs) * 1000:.2f}ms  標準偏差={sd * 1000:.2f}ms")
    print(f"期待={a.expect_ms:.2f}ms  比(実測/期待)={mean / exp:.4f}  "
          f"誤差={(mean - exp) / exp * 100:+.2f}%")
    return 0


if __name__ == "__main__":
    sys.exit(main())
