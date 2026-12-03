#!/usr/bin/env python3
"""PC 側の対向サーバ（UDP echo / TCP echo / 最小 HTTP）。

段E（2026-08-15・Unit PoE-P4 の Ethernet 判定 E-4）で使う。
`esp/eth/app/net_probe_tests.c` の 3 つのテストが叩く相手側。

  UDP 5001 … 受けたバイト列を**そのまま**返す（echo）
  TCP 5002 … 接続を受けて、受けたバイト列をそのまま返す（echo）
  HTTP 8080 … "HTTP/1.0 200 OK" ＋ 短い本文

**「そのまま返す」ことに意味がある**: net_probe は送った文字列と返ってきた文字列を
比べる。固定応答を返すサーバだと「echo できている」ことの証明にならない。

使い方:
    python3 esp/eth/pc_echo_servers.py            # 前面
    python3 esp/eth/pc_echo_servers.py --seconds 120
受けた内容は 1 行ずつ標準出力に出す（採取ログと突き合わせるため）。
"""
import argparse
import socket
import socketserver
import sys
import threading
import time

UDP_PORT = 5001
TCP_PORT = 5002
HTTP_PORT = 8080


def log(msg):
    print("[pc-srv] %s" % msg, flush=True)


class UDPEcho(socketserver.BaseRequestHandler):
    def handle(self):
        data, sock = self.request
        log("UDP  <- %s:%d  %r" % (self.client_address[0], self.client_address[1], data[:120]))
        sock.sendto(data, self.client_address)


class TCPEcho(socketserver.BaseRequestHandler):
    def handle(self):
        self.request.settimeout(5.0)
        try:
            data = self.request.recv(2048)
        except socket.timeout:
            log("TCP  <- %s タイムアウト" % (self.client_address[0],))
            return
        log("TCP  <- %s:%d  %r" % (self.client_address[0], self.client_address[1], data[:120]))
        if data:
            self.request.sendall(data)


class HTTPMini(socketserver.BaseRequestHandler):
    def handle(self):
        self.request.settimeout(5.0)
        try:
            req = self.request.recv(2048)
        except socket.timeout:
            return
        log("HTTP <- %s:%d  %r" % (self.client_address[0], self.client_address[1], req[:80]))
        body = b"fmp3-eth-ok\n"
        resp = (b"HTTP/1.0 200 OK\r\n"
                b"Content-Type: text/plain\r\n"
                b"Content-Length: %d\r\n\r\n" % len(body)) + body
        self.request.sendall(resp)


class ReuseUDP(socketserver.ThreadingUDPServer):
    allow_reuse_address = True


class ReuseTCP(socketserver.ThreadingTCPServer):
    allow_reuse_address = True


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seconds", type=int, default=0, help="この秒数で自動終了（0=無期限）")
    ap.add_argument("--bind", default="0.0.0.0")
    a = ap.parse_args()

    servers = [
        ("UDP  %d" % UDP_PORT, ReuseUDP((a.bind, UDP_PORT), UDPEcho)),
        ("TCP  %d" % TCP_PORT, ReuseTCP((a.bind, TCP_PORT), TCPEcho)),
        ("HTTP %d" % HTTP_PORT, ReuseTCP((a.bind, HTTP_PORT), HTTPMini)),
    ]
    for name, s in servers:
        threading.Thread(target=s.serve_forever, daemon=True).start()
        log("listening %s" % name)

    t0 = time.time()
    try:
        while a.seconds == 0 or (time.time() - t0) < a.seconds:
            time.sleep(0.5)
    except KeyboardInterrupt:
        pass
    for _, s in servers:
        s.shutdown()
    log("stopped")
    return 0


if __name__ == "__main__":
    sys.exit(main())
