#!/usr/bin/env python3
"""
スループット測定のホスト側 sink/source（TCP sink:5201 / TCP source:5202 / UDP sink:5203）

2026-07-22 新規作成の経緯（重要）
`esp/debug/JTAG_DEBUG.md` 追記55 は、Wi-Fi スループット測定でホスト側に本スクリプトを
使ったと記録しているが、**リポジトリにコミットされていなかった**（外部リポジトリからの
指摘 `../esp32_s31/docs/reference_repo_issues.md` S3-4 で発覚。同リポジトリは
再現できないため仕様から独自に書き起こしている）。

⇒ 本ファイルは **JTAG_DEBUG.md 追記55 の仕様から書き起こした再実装**であり、
   **当時使われた実物ではない**。仕様として記録されているのは次の 4 点だけである：
     - TCP sink:5201 / TCP source:5202 / UDP sink:5203
     - いずれもスレッド常駐
     - バイト数・レートを 5 秒間隔でログ
     - `nohup python3 tp_host.py 0.0.0.0 > tp_host.log 2>&1 &` で起動
   したがって**当時の測定値と本スクリプトの測定値を直接比較してはならない**
   （バッファサイズ等の細部が一致する保証が無い）。比較したいなら同一条件で取り直すこと。

使い方:
    python3 tp_host.py [bind_addr]        # 既定 0.0.0.0
    nohup python3 tp_host.py 0.0.0.0 > tp_host.log 2>&1 &
    ss -tlnp; ss -ulnp                    # 3 ポートの LISTEN/UNCONN を確認

依存: 標準ライブラリのみ（Python 3.6+）。
"""

import socket
import sys
import threading
import time

TCP_SINK_PORT = 5201    # ESP32 → ホスト（ホストは受信して捨てる）
TCP_SRC_PORT = 5202     # ホスト → ESP32（ホストは送り続ける）
UDP_SINK_PORT = 5203    # ESP32 → ホスト（UDP 受信）

REPORT_INTERVAL = 5.0   # 秒。仕様どおり 5 秒間隔
CHUNK = 4096


class Counter:
    """バイト数を数え、REPORT_INTERVAL ごとにレートを出す。"""

    def __init__(self, name):
        self.name = name
        self.lock = threading.Lock()
        self.total = 0
        self.mark_bytes = 0
        self.mark_time = time.monotonic()

    def add(self, n):
        with self.lock:
            self.total += n

    def report_loop(self):
        while True:
            time.sleep(REPORT_INTERVAL)
            with self.lock:
                now = time.monotonic()
                dt = now - self.mark_time
                d = self.total - self.mark_bytes
                self.mark_bytes = self.total
                self.mark_time = now
            if dt <= 0:
                continue
            mbps = (d * 8.0) / dt / 1e6
            print("[%s] total=%d B  delta=%d B  %.3f Mbit/s"
                  % (self.name, self.total, d, mbps), flush=True)


def tcp_sink(bind_addr, counter):
    """ESP32 が送ってくるものを受けて捨てる。"""
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind((bind_addr, TCP_SINK_PORT))
    s.listen(2)
    print("[tcp_sink] listening on %s:%d" % (bind_addr, TCP_SINK_PORT), flush=True)
    while True:
        conn, peer = s.accept()
        print("[tcp_sink] connected from %s" % (peer,), flush=True)
        try:
            while True:
                b = conn.recv(CHUNK)
                if not b:
                    break
                counter.add(len(b))
        except OSError as e:
            print("[tcp_sink] %s" % e, flush=True)
        finally:
            conn.close()
            print("[tcp_sink] closed %s" % (peer,), flush=True)


def tcp_source(bind_addr, counter):
    """接続してきた ESP32 へ送り続ける。"""
    payload = bytes(CHUNK)
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind((bind_addr, TCP_SRC_PORT))
    s.listen(2)
    print("[tcp_source] listening on %s:%d" % (bind_addr, TCP_SRC_PORT), flush=True)
    while True:
        conn, peer = s.accept()
        print("[tcp_source] connected from %s" % (peer,), flush=True)
        try:
            while True:
                n = conn.send(payload)
                if n <= 0:
                    break
                counter.add(n)
        except OSError as e:
            print("[tcp_source] %s" % e, flush=True)
        finally:
            conn.close()
            print("[tcp_source] closed %s" % (peer,), flush=True)


def udp_sink(bind_addr, counter):
    """UDP を受けて捨てる。"""
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind((bind_addr, UDP_SINK_PORT))
    print("[udp_sink] bound on %s:%d" % (bind_addr, UDP_SINK_PORT), flush=True)
    while True:
        try:
            b, _peer = s.recvfrom(65535)
        except OSError as e:
            print("[udp_sink] %s" % e, flush=True)
            continue
        counter.add(len(b))


def main():
    bind_addr = sys.argv[1] if len(sys.argv) > 1 else "0.0.0.0"

    workers = [
        ("tcp_sink", tcp_sink),
        ("tcp_source", tcp_source),
        ("udp_sink", udp_sink),
    ]
    for name, fn in workers:
        c = Counter(name)
        threading.Thread(target=fn, args=(bind_addr, c), daemon=True).start()
        threading.Thread(target=c.report_loop, daemon=True).start()

    print("[tp_host] started on %s (tcp sink:%d / tcp source:%d / udp sink:%d)"
          % (bind_addr, TCP_SINK_PORT, TCP_SRC_PORT, UDP_SINK_PORT), flush=True)
    try:
        while True:
            time.sleep(3600)
    except KeyboardInterrupt:
        print("[tp_host] bye", flush=True)


if __name__ == "__main__":
    main()
