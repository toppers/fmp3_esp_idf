#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
ble_central_probe.py — S3-BLE 非退行確認のセントラル側採取台本（PC = BLE central）

対向 DUT のアプリは esp/app/ble_hs_smoke.c（NimBLE peripheral）:
  - advertising 名 : "FMP-ESP32S3-BLE"（S3）／"FMP-ESP32-BLE"（無印 ESP32・LX6）
                     ble_hs_smoke.c:151-155, 348-350
  - primary service: 0xABF0                       ble_hs_smoke.c:749
  - characteristic : 0xABF1 READ  値 "BT4-OK"     ble_hs_smoke.c:693, 732-734
  - characteristic : 0xABF2 READ|NOTIFY           ble_hs_smoke.c:738-741
                     値は 32bit **リトルエンディアン**のカウンタ
                     （notify 1 回につき +1。ble_hs_smoke.c:637-641, 720-723）
                     カウンタは「subscribe 中のみ」加算される
                     （ble_hs_smoke.c:634-637）ので、受信値の欠番＝
                     電波区間でのロスと判定できる。

本スクリプトの原則
  - 非対話・全フェーズにタイムアウト・機械可読出力（`[CENTRAL] VERDICT k=v`）。
  - **接続するのは DUT 1 台だけ。** 名前が一致した装置が 0 台または 2 台以上なら
    「接続せずに FAIL」。--expect-addr を渡した場合はアドレス一致も fail-closed。
  - **他装置の MAC は一切出力しない**（件数だけ）。プライバシー配慮。
  - 触ってはいけない板の MAC は `DENY_ADDRS` に入れてあり、万一名前が一致しても
    **接続前に中断**する。
  - `--selftest` は BT アダプタに一切触れずに判定ロジックだけを回す。
    **わざと不合格になるデータ**を食わせて FAIL が出ることを確認する
    （always-pass でないことの実演）。CI 的に先に必ず1回流すこと。

使い方（例）:
  PY=<venv>/bin/python
  $PY esp/boot/ble_central_probe.py --selftest
  $PY esp/boot/ble_central_probe.py --name FMP-ESP32S3-BLE --notify-secs 30 \
      --json-out /tmp/central-B.json | tee /tmp/central-B.txt

終了コード: 0=OVERALL PASS / 1=OVERALL FAIL / 2=スクリプト自身の異常（判定不能）
"""

import argparse
import asyncio
import json
import signal
import struct
import sys
import time
import traceback
sys.path.insert(0, __import__('os').path.dirname(__import__('os').path.abspath(__file__)))
from dut_registry import dut_mac  # 実機 MAC 台帳（esp/boot/dut_macs.local）

# ---------------------------------------------------------------------------
# 触ってはいけないボード（名前が一致しても絶対に接続しない）
# ---------------------------------------------------------------------------
DENY_ADDRS = {
    dut_mac("f164"),         # Acroname port2 のボード（本作業では触らない）
}

SVC_UUID16 = 0xABF0
CHR_RO_UUID16 = 0xABF1          # READ, "BT4-OK"
CHR_NOTIFY_UUID16 = 0xABF2      # READ|NOTIFY, uint32 LE counter
EXPECT_RO_VALUE = b"BT4-OK"

VERDICT_PASS = "PASS"
VERDICT_FAIL = "FAIL"


# ---------------------------------------------------------------------------
# 出力
# ---------------------------------------------------------------------------
_RESULTS = {}


def info(msg):
    print("[CENTRAL] INFO %s" % msg, flush=True)


def verdict(key, value):
    _RESULTS[key] = value
    print("[CENTRAL] VERDICT %s=%s" % (key, value), flush=True)


# ---------------------------------------------------------------------------
# 判定ロジック（純関数。--selftest はここだけを回す）
# ---------------------------------------------------------------------------
def check_notify_sequence(values, t_first, t_last, min_count, min_recv_ratio=0.5):
    """
    受信した notify 値列を判定する。

    values : 受信順の uint32 値のリスト
    t_first/t_last : 最初/最後の受信の時刻（秒。単調時計）
    min_count : 合格に要する最小受信数
    min_recv_ratio : （受信数）/（first..last の期待通し番号数）の下限

    返り値 dict:
      count, first, last, monotonic(bool), gaps(int), lost(int),
      span(int), recv_ratio(float or None), rate_hz(float or None),
      verdict("PASS"/"FAIL"), reason(str)
    """
    out = {
        "count": len(values),
        "first": values[0] if values else None,
        "last": values[-1] if values else None,
        "monotonic": True,
        "gaps": 0,
        "lost": 0,
        "span": None,
        "recv_ratio": None,
        "rate_hz": None,
        "verdict": VERDICT_FAIL,
        "reason": "",
    }

    if not values:
        out["reason"] = "no-notification-received"
        return out

    for prev, cur in zip(values, values[1:]):
        if cur <= prev:
            out["monotonic"] = False
        elif cur - prev > 1:
            out["gaps"] += 1
            out["lost"] += (cur - prev - 1)

    span = values[-1] - values[0] + 1
    out["span"] = span
    if span > 0:
        out["recv_ratio"] = len(values) / float(span)

    if len(values) >= 2 and t_last is not None and t_first is not None:
        dt = t_last - t_first
        if dt > 0:
            out["rate_hz"] = (len(values) - 1) / dt

    if not out["monotonic"]:
        out["reason"] = "not-strictly-increasing"
        return out
    if len(values) < min_count:
        out["reason"] = "too-few (%d < %d)" % (len(values), min_count)
        return out
    if out["recv_ratio"] is not None and out["recv_ratio"] < min_recv_ratio:
        out["reason"] = "loss-too-high (recv_ratio=%.2f < %.2f)" % (
            out["recv_ratio"], min_recv_ratio)
        return out

    out["verdict"] = VERDICT_PASS
    out["reason"] = "ok"
    return out


def selftest():
    """always-pass でないことの実演。合否の両方を作って確認する。"""
    cases = [
        # (名前, values, t_first, t_last, min_count, 期待verdict)
        ("good-1hz-10",      list(range(1, 11)), 0.0,  9.0, 3, VERDICT_PASS),
        ("good-with-1-loss", [1, 2, 4, 5, 6, 7], 0.0,  6.0, 3, VERDICT_PASS),
        ("empty",            [],                 None, None, 3, VERDICT_FAIL),
        ("single",           [7],                0.0,  0.0, 3, VERDICT_FAIL),
        ("repeat",           [1, 2, 2, 3, 4],    0.0,  4.0, 3, VERDICT_FAIL),
        ("decreasing",       [5, 4, 3, 2, 1],    0.0,  4.0, 3, VERDICT_FAIL),
        ("restart-from-1",   [8, 9, 1, 2, 3],    0.0,  4.0, 3, VERDICT_FAIL),
        ("massive-loss",     [1, 40, 80],        0.0, 80.0, 3, VERDICT_FAIL),
    ]
    bad = 0
    for name, vals, t0, t1, mc, want in cases:
        got = check_notify_sequence(vals, t0, t1, mc)
        ok = (got["verdict"] == want)
        print("[CENTRAL] SELFTEST %-18s want=%-4s got=%-4s reason=%-28s %s"
              % (name, want, got["verdict"], got["reason"],
                 "ok" if ok else "MISMATCH"), flush=True)
        if not ok:
            bad += 1
    # rate 計算の健全性（1Hz を 1Hz と読めるか）
    r = check_notify_sequence(list(range(1, 11)), 0.0, 9.0, 3)["rate_hz"]
    if r is None or abs(r - 1.0) > 1e-6:
        print("[CENTRAL] SELFTEST rate-calc MISMATCH got=%r" % (r,), flush=True)
        bad += 1
    else:
        print("[CENTRAL] SELFTEST rate-calc        want=1.000 got=%.3f ok" % r,
              flush=True)

    if bad:
        print("[CENTRAL] VERDICT SELFTEST=%s failures=%d" % (VERDICT_FAIL, bad),
              flush=True)
        return 2
    print("[CENTRAL] VERDICT SELFTEST=%s" % VERDICT_PASS, flush=True)
    return 0


# ---------------------------------------------------------------------------
# 本体
# ---------------------------------------------------------------------------
async def run(args):
    from bleak import BleakClient, BleakScanner
    from bleak.uuids import normalize_uuid_16

    svc_uuid = normalize_uuid_16(SVC_UUID16)
    chr_ro_uuid = normalize_uuid_16(CHR_RO_UUID16)
    chr_nt_uuid = normalize_uuid_16(CHR_NOTIFY_UUID16)

    bluez_kw = {}
    if args.adapter:
        bluez_kw["adapter"] = args.adapter

    verdict("run_id", args.run_id)
    verdict("expect_name", args.name)
    verdict("expect_addr", args.expect_addr or "(any)")
    verdict("adapter", args.adapter or "(default)")
    verdict("svc_uuid", svc_uuid)
    verdict("chr_ro_uuid", chr_ro_uuid)
    verdict("chr_notify_uuid", chr_nt_uuid)

    # ---------------- 1) スキャン ----------------
    info("scanning %.1fs ..." % args.scan_secs)
    try:
        found = await asyncio.wait_for(
            BleakScanner.discover(timeout=args.scan_secs, return_adv=True,
                                  bluez=bluez_kw),
            timeout=args.scan_secs + 15.0)
    except Exception as e:
        verdict("scan", VERDICT_FAIL)
        verdict("scan_error", type(e).__name__)
        verdict("OVERALL", VERDICT_FAIL)
        return 1

    # 他装置の MAC/名前は出さない。件数だけ。
    seen = len(found)
    matches = [(d, ad) for (d, ad) in found.values()
               if (ad.local_name or d.name) == args.name]
    verdict("scan_devices_seen", seen)
    verdict("scan_name_matches", len(matches))

    if len(matches) == 0:
        verdict("scan", VERDICT_FAIL)
        verdict("scan_reason", "name-not-found")
        verdict("OVERALL", VERDICT_FAIL)
        return 1
    if len(matches) > 1:
        # 同名が複数＝どれが DUT か決められない。接続しない。
        verdict("scan", VERDICT_FAIL)
        verdict("scan_reason", "ambiguous-multiple-same-name")
        verdict("OVERALL", VERDICT_FAIL)
        return 1

    dev, adv = matches[0]
    addr = dev.address
    verdict("scan", VERDICT_PASS)
    verdict("dut_addr", addr)
    verdict("dut_rssi", adv.rssi)
    verdict("dut_adv_name", adv.local_name or "(none)")

    if addr.lower() in DENY_ADDRS:
        verdict("safety", VERDICT_FAIL)
        verdict("safety_reason", "address-in-denylist-NOT-connecting")
        verdict("OVERALL", VERDICT_FAIL)
        return 1
    if args.expect_addr and addr.lower() != args.expect_addr.lower():
        # fail-closed：期待アドレスを指定したのに違う個体だった
        verdict("safety", VERDICT_FAIL)
        verdict("safety_reason", "addr-mismatch-NOT-connecting")
        verdict("OVERALL", VERDICT_FAIL)
        return 1
    verdict("safety", VERDICT_PASS)

    if args.scan_only:
        info("--scan-only: stop before connecting")
        verdict("OVERALL", VERDICT_PASS)
        return 0

    # ---------------- 2) 接続 ----------------
    disconnected = asyncio.Event()

    def on_disconnect(_client):
        disconnected.set()

    client = BleakClient(dev, disconnected_callback=on_disconnect,
                         timeout=args.connect_timeout, bluez=bluez_kw)
    t_conn0 = time.monotonic()
    try:
        await asyncio.wait_for(client.connect(),
                               timeout=args.connect_timeout + 10.0)
    except Exception as e:
        verdict("connect", VERDICT_FAIL)
        verdict("connect_error", type(e).__name__)
        verdict("OVERALL", VERDICT_FAIL)
        return 1
    verdict("connect", VERDICT_PASS)
    verdict("connect_secs", "%.2f" % (time.monotonic() - t_conn0))

    rc = 1
    try:
        # ---------------- 3) サービス／キャラクタリスティック列挙 ----------
        svc_found = None
        chr_ro = None
        chr_nt = None
        n_svc = 0
        n_chr = 0
        for s in client.services:
            n_svc += 1
            for c in s.characteristics:
                n_chr += 1
                info("gatt svc=%s chr=%s handle=%d props=%s"
                     % (s.uuid, c.uuid, c.handle, ",".join(c.properties)))
                if c.uuid.lower() == chr_ro_uuid.lower():
                    chr_ro = c
                if c.uuid.lower() == chr_nt_uuid.lower():
                    chr_nt = c
            if s.uuid.lower() == svc_uuid.lower():
                svc_found = s
        verdict("gatt_services", n_svc)
        verdict("gatt_characteristics", n_chr)
        verdict("svc_ABF0", VERDICT_PASS if svc_found else VERDICT_FAIL)
        verdict("chr_ABF1", VERDICT_PASS if chr_ro else VERDICT_FAIL)
        verdict("chr_ABF2", VERDICT_PASS if chr_nt else VERDICT_FAIL)
        if chr_nt is not None:
            verdict("chr_ABF2_props", "|".join(chr_nt.properties))
            has_notify = "notify" in chr_nt.properties
            verdict("chr_ABF2_notify_flag",
                    VERDICT_PASS if has_notify else VERDICT_FAIL)
        if svc_found is None or chr_ro is None or chr_nt is None:
            verdict("gatt", VERDICT_FAIL)
            verdict("OVERALL", VERDICT_FAIL)
            return 1
        verdict("gatt", VERDICT_PASS)

        # ---------------- 4) READ 検査 ----------------
        try:
            v = await asyncio.wait_for(client.read_gatt_char(chr_ro),
                                       timeout=args.op_timeout)
            verdict("read_ABF1_hex", bytes(v).hex())
            verdict("read_ABF1",
                    VERDICT_PASS if bytes(v) == EXPECT_RO_VALUE else VERDICT_FAIL)
        except Exception as e:
            verdict("read_ABF1", VERDICT_FAIL)
            verdict("read_ABF1_error", type(e).__name__)

        try:
            v = await asyncio.wait_for(client.read_gatt_char(chr_nt),
                                       timeout=args.op_timeout)
            if len(bytes(v)) == 4:
                verdict("read_ABF2_u32", struct.unpack("<I", bytes(v))[0])
                verdict("read_ABF2", VERDICT_PASS)
            else:
                verdict("read_ABF2_hex", bytes(v).hex())
                verdict("read_ABF2", VERDICT_FAIL)
        except Exception as e:
            verdict("read_ABF2", VERDICT_FAIL)
            verdict("read_ABF2_error", type(e).__name__)

        # ---------------- 5) CCCD で notify 有効化 → 受信 ----------------
        samples = []            # (t_monotonic, uint32)
        bad_len = [0]

        def on_notify(_char, data):
            b = bytes(data)
            if len(b) != 4:
                bad_len[0] += 1
                return
            samples.append((time.monotonic(), struct.unpack("<I", b)[0]))

        try:
            await asyncio.wait_for(client.start_notify(chr_nt, on_notify),
                                   timeout=args.op_timeout)
            verdict("notify_enable", VERDICT_PASS)
        except Exception as e:
            verdict("notify_enable", VERDICT_FAIL)
            verdict("notify_enable_error", type(e).__name__)
            verdict("OVERALL", VERDICT_FAIL)
            return 1

        t_start = time.monotonic()
        info("collecting notifications for %.1fs ..." % args.notify_secs)
        try:
            await asyncio.wait_for(disconnected.wait(), timeout=args.notify_secs)
            early = True
        except asyncio.TimeoutError:
            early = False
        t_end = time.monotonic()

        verdict("notify_window_secs", "%.2f" % (t_end - t_start))
        verdict("link_stable",
                VERDICT_FAIL if early else VERDICT_PASS)
        if early:
            verdict("link_drop_at_secs", "%.2f" % (t_end - t_start))
        verdict("notify_bad_length_frames", bad_len[0])

        # --- core 判定（接続直後の core_secs 窓。DUT は接続 5 秒後に
        #     slave Security Request を出す（ble_hs_smoke.c:562-571）ので、
        #     ペアリング可否と切り分けられるよう core は前半だけを見る） ---
        core = [v for (t, v) in samples if t - t_start <= args.core_secs]
        core_t = [t for (t, v) in samples if t - t_start <= args.core_secs]
        r_core = check_notify_sequence(
            core,
            core_t[0] if core_t else None,
            core_t[-1] if core_t else None,
            args.min_notify_core)
        verdict("notify_core_secs", "%.1f" % args.core_secs)
        verdict("notify_core_count", r_core["count"])
        verdict("notify_core_first", r_core["first"])
        verdict("notify_core_last", r_core["last"])
        verdict("notify_core_monotonic",
                VERDICT_PASS if r_core["monotonic"] else VERDICT_FAIL)
        verdict("notify_core_gaps", r_core["gaps"])
        verdict("notify_core_lost", r_core["lost"])
        verdict("notify_core_rate_hz",
                "%.3f" % r_core["rate_hz"] if r_core["rate_hz"] else "n/a")
        verdict("notify_core_reason", r_core["reason"])
        verdict("notify_core", r_core["verdict"])

        # --- full 窓（extended。合否は OVERALL に入れない。記録用） ---
        allv = [v for (t, v) in samples]
        allt = [t for (t, v) in samples]
        r_full = check_notify_sequence(
            allv,
            allt[0] if allt else None,
            allt[-1] if allt else None,
            args.min_notify_full)
        verdict("notify_full_count", r_full["count"])
        verdict("notify_full_first", r_full["first"])
        verdict("notify_full_last", r_full["last"])
        verdict("notify_full_monotonic",
                VERDICT_PASS if r_full["monotonic"] else VERDICT_FAIL)
        verdict("notify_full_gaps", r_full["gaps"])
        verdict("notify_full_lost", r_full["lost"])
        verdict("notify_full_rate_hz",
                "%.3f" % r_full["rate_hz"] if r_full["rate_hz"] else "n/a")
        verdict("notify_full_reason", r_full["reason"])
        verdict("notify_full", r_full["verdict"])

        if not early:
            try:
                await asyncio.wait_for(client.stop_notify(chr_nt),
                                       timeout=args.op_timeout)
                verdict("notify_disable", VERDICT_PASS)
            except Exception as e:
                verdict("notify_disable", VERDICT_FAIL)
                verdict("notify_disable_error", type(e).__name__)

        # ---------------- 6) 総合 ----------------
        core_keys = ["scan", "safety", "connect", "gatt", "svc_ABF0",
                     "chr_ABF1", "chr_ABF2", "chr_ABF2_notify_flag",
                     "read_ABF1", "notify_enable", "notify_core", "link_stable"]
        failed = [k for k in core_keys if _RESULTS.get(k) != VERDICT_PASS]
        if failed:
            verdict("failed_keys", ",".join(failed))
            verdict("OVERALL", VERDICT_FAIL)
            rc = 1
        else:
            verdict("OVERALL", VERDICT_PASS)
            rc = 0
        return rc
    finally:
        try:
            await asyncio.wait_for(client.disconnect(), timeout=args.op_timeout)
            verdict("disconnect", VERDICT_PASS)
        except Exception as e:
            verdict("disconnect", VERDICT_FAIL)
            verdict("disconnect_error", type(e).__name__)


def write_json(path):
    if not path:
        return
    try:
        with open(path, "w") as f:
            json.dump(_RESULTS, f, indent=1, sort_keys=True, default=str)
        info("wrote %s" % path)
    except Exception:
        info("json_out write failed")


def main():
    p = argparse.ArgumentParser(
        description="BLE central probe for esp/app/ble_hs_smoke.c (S3-BLE)")
    p.add_argument("--name", default="FMP-ESP32S3-BLE",
                   help="advertising local name of the DUT "
                        "(S3: FMP-ESP32S3-BLE / LX6: FMP-ESP32-BLE)")
    p.add_argument("--expect-addr", default=None,
                   help="if given, refuse to connect unless the found device "
                        "has this BD address (fail-closed)")
    p.add_argument("--adapter", default=None, help="BlueZ adapter, e.g. hci0")
    p.add_argument("--scan-secs", type=float, default=12.0)
    p.add_argument("--connect-timeout", type=float, default=20.0)
    p.add_argument("--op-timeout", type=float, default=15.0,
                   help="timeout of one GATT operation")
    p.add_argument("--notify-secs", type=float, default=30.0,
                   help="notification collection window")
    p.add_argument("--core-secs", type=float, default=10.0,
                   help="core judgement window measured from start_notify")
    p.add_argument("--min-notify-core", type=int, default=3)
    p.add_argument("--min-notify-full", type=int, default=10)
    p.add_argument("--scan-only", action="store_true",
                   help="scan and report, never connect (triage mode)")
    p.add_argument("--run-id", default="run")
    p.add_argument("--json-out", default=None)
    p.add_argument("--selftest", action="store_true",
                   help="verify the judgement logic only; touches no adapter")
    p.add_argument("--global-timeout", type=float, default=0.0,
                   help="hard wall-clock kill (0 = auto)")
    args = p.parse_args()

    if args.selftest:
        sys.exit(selftest())

    # どんな事故でも固まらないための最後の砦（SIGALRM で強制終了）
    hard = args.global_timeout
    if hard <= 0:
        hard = (args.scan_secs + args.connect_timeout + args.notify_secs
                + 6 * args.op_timeout + 60.0)

    def _alarm(_sig, _frm):
        print("[CENTRAL] VERDICT watchdog=%s" % VERDICT_FAIL, flush=True)
        print("[CENTRAL] VERDICT OVERALL=%s" % VERDICT_FAIL, flush=True)
        sys.stdout.flush()
        # 通常終了経路を待たずに落とす（bleak/dbus のハングに巻き込まれない）
        import os
        os._exit(1)

    signal.signal(signal.SIGALRM, _alarm)
    signal.alarm(int(hard))
    info("watchdog armed: %d s" % int(hard))

    try:
        rc = asyncio.run(run(args))
    except Exception:
        traceback.print_exc()
        print("[CENTRAL] VERDICT script_error=%s" % VERDICT_FAIL, flush=True)
        print("[CENTRAL] VERDICT OVERALL=%s" % VERDICT_FAIL, flush=True)
        _RESULTS["script_error"] = VERDICT_FAIL
        _RESULTS["OVERALL"] = VERDICT_FAIL
        rc = 2
    signal.alarm(0)
    write_json(args.json_out)
    sys.exit(rc)


if __name__ == "__main__":
    main()
