"""実機の MAC 台帳を読む（Python 版。esp/boot/dut_registry.sh と同じ台帳・同じ規則）。

実機の MAC は公開リポジトリに載せない。実値はローカル専用の台帳
`esp/boot/dut_macs.local`（gitignore 済み。場所は環境変数 FMP3_DUT_MACS で差し替え可）
に置き、末尾 2 オクテット（4 桁）で引く:  dut_mac("4a58") → "xx:xx:xx:xx:4a:58"

fail-closed: 台帳が無い、または末尾 4 桁に当たる板がちょうど 1 枚でなければ
SystemExit(2) で止める（空文字を返して MAC ガードを素通しにしない）。
"""
import os
import re
import sys

_MAC = re.compile(r"(?<![0-9a-f:])(?:[0-9a-f]{2}:){5}[0-9a-f]{2}(?![0-9a-f:])")


def _registry_path():
    return os.environ.get("FMP3_DUT_MACS") or os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "dut_macs.local")


def _load():
    p = _registry_path()
    try:
        with open(p, encoding="utf-8") as f:
            text = f.read()
    except OSError:
        sys.stderr.write(f"中止: 実機の MAC 台帳が無い: {p}"
                         "（esp/boot/dut_macs.local.example を参照）\n")
        raise SystemExit(2)
    return [m for line in text.splitlines()
            for m in _MAC.findall(line.split("#", 1)[0].lower())]


def dut_mac(suffix4: str) -> str:
    k = suffix4.lower()
    if not re.fullmatch(r"[0-9a-f]{4}", k):
        sys.stderr.write(f"中止: dut_mac の引数は 16 進 4 桁（指定={suffix4}）\n")
        raise SystemExit(2)
    hit = [m for m in _load() if m.endswith(f":{k[:2]}:{k[2:]}")]
    if len(hit) != 1:
        sys.stderr.write(f"中止: MAC 台帳（{_registry_path()}）に末尾 {suffix4} の板が "
                         f"{len(hit)} 枚（ちょうど 1 枚であること）\n")
        raise SystemExit(2)
    return hit[0]
