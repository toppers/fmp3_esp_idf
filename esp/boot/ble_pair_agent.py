#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
BlueZ の **ペアリングエージェント**（NoInputNoOutput / Just Works）を登録して常駐する。

なぜ要るのか（残件 #49 の核心）
------------------------------------------------------------------------------
DUT（`esp/app/ble_hs_smoke.c`）は **接続 +5 秒で slave Security Request を出す**
（同 :562-571、`sm_io_cap=NO_IO` / `sm_bonding=1` / `sm_mitm=0` は同 :1033-1035）。
ところがセントラル側の台本 `ble_central_probe.py` は **bleak** を使っており、
**bleak は BlueZ のペアリングエージェントを登録しない**。
エージェント不在の BlueZ は SMP を `Pairing Not Supported`（SMP エラー 5）で拒否する。

⇒ 2026-07-28 の非退行 run では **B・A の両ビルドでこれが起き**、
   `GAP PAIRING_COMPLETE status=5` / `ENC_CHANGE status=1285(0x505)` /
   `sec_state enc=0 auth=0 bond=0 keysz=0` となった
   （`非公開作業記録/20260728-s3-ble-nonregression/RESULT.md:209-266`）。
**両方 FAIL は比較ではない**ので、SMP 経路は**比較すら成立していない**。
**落ちていたのが DUT なのか計測系なのかが、まだ 1 度も切り分けられていない。**

本スクリプトはその計測系の欠落を埋める。**DUT 側は 1 バイトも変えない。**

これが実演すること／しないこと
------------------------------------------------------------------------------
  実演する : 「エージェントを登録すれば SMP が拒否されなくなる」＝**計測系が原因だった**
  実演しない: 「DUT の SMP 実装が正しい」。**通ったという事実以上のことは言えない。**
             特に **暗号化再接続（bond 再利用）は本スクリプトの射程外**
             （既知の iOS 限定 MIC failure 0x3D は別作業単位）。

使い方（`agent off` を先に打つ順序が必須）
------------------------------------------------------------------------------
    python3 esp/boot/ble_pair_agent.py            # 常駐（Ctrl-C か SIGTERM で解除）
    python3 esp/boot/ble_pair_agent.py --selftest # D-Bus に触らず自己診断だけ
    python3 esp/boot/ble_pair_agent.py --only AA:BB:CC:DD:EE:FF   # 許可先を変える

**許可は 1 アドレスだけ**（既定 = S3-C `XX:XX:XX:XX:41:A8`）
------------------------------------------------------------------------------
エージェントを常駐させると、この PC は本来 **「誰とでも Just Works でペアリングする
状態」**になる。測定のために作った道具が、測定と無関係な相手にも扉を開けるのは
割に合わない。⇒ `_gate()` で **DUT の 1 アドレス以外は `org.bluez.Error.Rejected`**。
**パスを解析できない場合も拒否へ倒す**（fail-closed）。
`--only` は MAC 形式のみ受け付け、**`*` や空での無制限化はできない。**

**順序の理由**（実際に踏んだ事故）: `bluetoothctl` の既定エージェント
（KeyboardDisplay）が残っていると `agent NoInputNoOutput` が "already registered" で
無効になり、SC 法の IO capability 表の上で **Numeric Comparison** になってしまい
ペアリングが `0x0C` で失敗する
（`非公開作業記録/20260710-ble-bt5-security-notify/steering.md:183-188`）。
本スクリプトは `RegisterAgent` に**自分のパスで**登録し `RequestDefaultAgent` を呼ぶので、
**bluetoothctl を並走させないこと**（並走すると既定エージェントを奪い合う）。

negative control としての使い方
------------------------------------------------------------------------------
**本スクリプトを起動せずに** probe を回すと、既知の `Pairing Not Supported` が
再現するはずである。これが「判定が always-pass でない」ことの実演になる。
⇒ **必ず「無し」→「有り」の 1 因子 A/B で採ること。**
"""

import sys
import signal
sys.path.insert(0, __import__('os').path.dirname(__import__('os').path.abspath(__file__)))
from dut_registry import dut_mac  # 実機 MAC 台帳（esp/boot/dut_macs.local）

CAPABILITY = "NoInputNoOutput"
AGENT_PATH = "/dev/null/fmp3/agent"   # 他のエージェントと衝突しない固有パス
BUS_NAME = "org.bluez"
AGENT_MGR = "/org/bluez"

#  既定の許可先（S3-C）。`--only` で上書きできるが、**無制限にはできない**。
DEFAULT_ONLY = dut_mac("41a8").upper()

def _only_addr():
    """`--only <ADDR>` で許可先を変えられる。**空や `*` は受け付けない**（fail-closed）。"""
    if "--only" in sys.argv:
        a = sys.argv[sys.argv.index("--only") + 1].upper()
        if len(a.split(":")) != 6:
            raise SystemExit("--only は MAC 形式で指定すること: %s" % a)
        return a
    return DEFAULT_ONLY


ONLY_ADDR = _only_addr()


def _addr_from_path(path):
    """`/org/bluez/hci0/dev_XX_XX_XX_XX_41_A8` → `XX:XX:XX:XX:41:A8`。

    取り出せなければ **None を返す**（呼び出し側は None を「不許可」に倒すこと。
    **解析できないものを許可に倒さない。**）
    """
    tail = str(path).rsplit("/", 1)[-1]
    if not tail.startswith("dev_"):
        return None
    a = tail[4:].replace("_", ":").upper()
    parts = a.split(":")
    if len(parts) != 6 or not all(len(p) == 2 for p in parts):
        return None
    return a


def selftest():
    """D-Bus に一切触らずに、前提だけを確かめる。"""
    ok = True

    def chk(name, cond, detail=""):
        nonlocal ok
        if not cond:
            ok = False
        print("[AGENT] SELFTEST %-24s %s %s"
              % (name, "ok" if cond else "NG", detail))

    try:
        import dbus                                    # noqa: F401
        chk("import dbus", True)
    except Exception as e:                              # pragma: no cover
        chk("import dbus", False, str(e))
    try:
        import dbus.service                             # noqa: F401
        chk("import dbus.service", True)
    except Exception as e:                              # pragma: no cover
        chk("import dbus.service", False, str(e))
    try:
        from gi.repository import GLib                  # noqa: F401
        chk("import GLib", True)
    except Exception as e:                              # pragma: no cover
        chk("import GLib", False, str(e))

    #  IO capability の綴りは BlueZ の受け付ける集合に入っていなければならない。
    #  綴りを間違えても RegisterAgent は失敗するので黙って無効化はされないが、
    #    ここで先に潰しておく（実機を起こす前に落とすため）。
    chk("capability の綴り", CAPABILITY in
        ("DisplayOnly", "DisplayYesNo", "KeyboardOnly",
         "NoInputNoOutput", "KeyboardDisplay"), CAPABILITY)
    chk("agent path が絶対パス", AGENT_PATH.startswith("/"), AGENT_PATH)

    #  許可先の限定が本当に効くかを、D-Bus に触れずに確かめる（positive/negative）。
    good = "/org/bluez/hci0/dev_" + ONLY_ADDR.replace(":", "_")
    chk("path→addr 変換", _addr_from_path(good) == ONLY_ADDR, _addr_from_path(good))
    chk("他アドレスは拒否側",
        _addr_from_path("/org/bluez/hci0/dev_" + dut_mac("f164").upper().replace(":", "_")) != ONLY_ADDR,
        "xx:xx:xx:xx:f1:64（触ってはいけない板）")
    #  **解析できない入力は None＝不許可へ倒れること**（fail-closed の実演）。
    for bad in ("/org/bluez/hci0", "/org/bluez/hci0/dev_XX", "/org/bluez/hci0/devE8"):
        chk("解析不能は None", _addr_from_path(bad) is None, bad)
    chk("許可先が既定のまま無制限でない", ONLY_ADDR not in ("", "*", "any"), ONLY_ADDR)

    print("[AGENT] VERDICT SELFTEST=%s" % ("PASS" if ok else "FAIL"))
    return 0 if ok else 1


def main():
    if "--selftest" in sys.argv:
        return selftest()

    import dbus
    import dbus.service
    import dbus.mainloop.glib
    from gi.repository import GLib

    class Agent(dbus.service.Object):
        """Just Works 用の最小エージェント。

        **PIN / パスキーは扱わない**（NoInputNoOutput なので要求されない）。
        万一 `RequestPinCode` / `RequestPasskey` が来たら、**黙って偽値を返さず
        例外で落とす**——「入力できないはずの経路が呼ばれた」こと自体が発見だからである。
        """

        @dbus.service.method("org.bluez.Agent1", in_signature="", out_signature="")
        def Release(self):
            print("[AGENT] Release")

        def _gate(self, device, what):
            """許可先を DUT 1 台に限定する（安全上の要）。

            **なぜ要るか**: エージェントを常駐させると、この PC は
            **「誰とでも Just Works でペアリングする状態」**になる。
            測定のために作った道具が、**測定と無関係な相手にも扉を開ける**のは
            割に合わない。**許可は DUT の 1 アドレスだけに絞る。**

            **解析できないパスは不許可に倒す**（fail-closed）。
            """
            addr = _addr_from_path(device)
            if addr is not None and addr == ONLY_ADDR:
                print("[AGENT] %s %s -> 許可（DUT 一致）" % (what, device))
                return
            print("[AGENT] %s %s addr=%s -> **拒否**（許可先は %s のみ）"
                  % (what, device, addr, ONLY_ADDR))
            raise dbus.DBusException("org.bluez.Error.Rejected")

        @dbus.service.method("org.bluez.Agent1", in_signature="os", out_signature="")
        def AuthorizeService(self, device, uuid):
            self._gate(device, "AuthorizeService uuid=%s" % uuid)

        @dbus.service.method("org.bluez.Agent1", in_signature="o", out_signature="")
        def RequestAuthorization(self, device):
            self._gate(device, "RequestAuthorization")

        @dbus.service.method("org.bluez.Agent1", in_signature="ou", out_signature="")
        def RequestConfirmation(self, device, passkey):
            #  NoInputNoOutput では本来呼ばれない。呼ばれたら記録に残す価値がある。
            print("[AGENT] RequestConfirmation passkey=%06u"
                  "（NoInputNoOutput では本来来ないはずの経路）" % passkey)
            self._gate(device, "RequestConfirmation")

        @dbus.service.method("org.bluez.Agent1", in_signature="o", out_signature="s")
        def RequestPinCode(self, device):
            raise dbus.DBusException(
                "org.bluez.Error.Rejected: NoInputNoOutput に PIN を要求された"
                "（想定外。偽値を返さず落とす）")

        @dbus.service.method("org.bluez.Agent1", in_signature="o", out_signature="u")
        def RequestPasskey(self, device):
            raise dbus.DBusException(
                "org.bluez.Error.Rejected: NoInputNoOutput にパスキーを要求された"
                "（想定外。偽値を返さず落とす）")

        @dbus.service.method("org.bluez.Agent1", in_signature="", out_signature="")
        def Cancel(self):
            print("[AGENT] Cancel")

    dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
    bus = dbus.SystemBus()
    Agent(bus, AGENT_PATH)

    mgr = dbus.Interface(bus.get_object(BUS_NAME, AGENT_MGR),
                         "org.bluez.AgentManager1")
    mgr.RegisterAgent(AGENT_PATH, CAPABILITY)
    print("[AGENT] RegisterAgent path=%s capability=%s" % (AGENT_PATH, CAPABILITY))
    mgr.RequestDefaultAgent(AGENT_PATH)
    print("[AGENT] RequestDefaultAgent OK これで既定エージェントになった")
    print("[AGENT] READY", flush=True)

    loop = GLib.MainLoop()

    def bye(_signum, _frame):
        try:
            mgr.UnregisterAgent(AGENT_PATH)
            print("[AGENT] UnregisterAgent OK（元の状態へ戻した）")
        except Exception as e:
            print("[AGENT] UnregisterAgent 失敗: %s" % e)
        loop.quit()

    signal.signal(signal.SIGINT, bye)
    signal.signal(signal.SIGTERM, bye)
    loop.run()
    return 0


if __name__ == "__main__":
    sys.exit(main())
