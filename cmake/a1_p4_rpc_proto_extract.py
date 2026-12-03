#!/usr/bin/env python3
#
#  段 7c — esp-hosted RPC の ID と field 番号を**出典から機械抽出**する
#
#  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
#              Graduate School of Information Science, Nagoya Univ., JAPAN
#
#  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
#  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
#  フトウェアは無保証で提供される．
#
#  ============================================================================
#  なぜ「機械抽出」なのか（判定基準 `非公開作業記録/20260816-p4-7c-rpc-wifi/AC.md` §3-2）
#  ============================================================================
#  本段は上流の RPC 実装（`esp_hosted_rpc.pb-c.c` = 32955 行、`protobuf-c.c` =
#  3672 行）を**リンクしない**。要求 1 本ぶんの protobuf を自前で符号化する。
#  そのとき **RPC ID と field 番号を手で書き写すと、「名前から期待値を作る」
#  型の誤りをそのまま持ち込む**（7a §6-3 で実際に踏んだ）。
#
#  ⇒ **出典の生成コードそのもの**（`esp_hosted_rpc.pb-c.{c,h}`）を parse して
#     ヘッダを生成する。生成物はコミットし、configure のたびに**生成し直して
#     突き合わせる**（差があれば FATAL）。「生成されなかったから通った」を作らない。
#     ——7b の `a1_p4_hosted_vtable_check.py` と同じ規約である。
#
#  ============================================================================
#  終了コード（3 値。7a/7b の取込み監査と同じ規約）
#  ============================================================================
#    0 … 合格（生成物が出典と一致する／`--write` で書き出した）
#    1 … 不合格（出典と生成物が食い違う＝陳腐化、または出典の構造が想定外）
#    2 … **検査不能**（出典が無い機械等）。**0 に読み替えない。**
#
#  ============================================================================
#  抽出するもの（**この一覧＝本段が使う分だけ**。増やすときはここへ足す）
#  ============================================================================
#  出典の `Rpc` は 246 個の oneof を持つが、本段が符号化・復号するのは
#  ごく一部である。**使わないものまで書き出すと「この repo の決定」に見える**
#  ので、使う分だけを明示的に列挙する（7b の `port_esp_hosted_host_config.h`
#  で採ったのと同じ方針）。
#
import argparse
import os
import re
import sys


#  ----------------------------------------------------------------------------
#  本段が使う RPC（envelope ＋ 要求／応答の対）
#  ----------------------------------------------------------------------------
#  `(RpcId 列挙子名, 生成される C マクロの接尾辞)` の対で書く。
#  **数値はここに書かない**（それが本スクリプトの存在理由である）。
WANTED_IDS = [
    ("RPC_ID__Req_GetCoprocessorFwVersion",  "REQ_GET_COPROC_FWVER"),
    ("RPC_ID__Resp_GetCoprocessorFwVersion", "RESP_GET_COPROC_FWVER"),
    ("RPC_ID__Req_GetMACAddress",            "REQ_GET_MAC"),
    #  段7d: 前回の実行で張った association が残ると、次の接続が
    #  `reason=202`(AUTH_FAIL) で弾かれる（実測。§「連続実行で交互に失敗」）。
    #  接続の前に一度切っておくために要る。
    ("RPC_ID__Req_WifiDisconnect",           "REQ_WIFI_DISCONNECT"),
    ("RPC_ID__Resp_WifiDisconnect",          "RESP_WIFI_DISCONNECT"),
    ("RPC_ID__Resp_GetMACAddress",           "RESP_GET_MAC"),
    ("RPC_ID__Req_GetWifiMode",              "REQ_GET_WIFI_MODE"),
    ("RPC_ID__Resp_GetWifiMode",             "RESP_GET_WIFI_MODE"),
    ("RPC_ID__Req_WifiInit",                 "REQ_WIFI_INIT"),
    ("RPC_ID__Resp_WifiInit",                "RESP_WIFI_INIT"),
    ("RPC_ID__Req_SetWifiMode",              "REQ_SET_WIFI_MODE"),
    ("RPC_ID__Resp_SetWifiMode",             "RESP_SET_WIFI_MODE"),
    ("RPC_ID__Req_WifiStart",                "REQ_WIFI_START"),
    ("RPC_ID__Resp_WifiStart",               "RESP_WIFI_START"),
    ("RPC_ID__Req_WifiScanStart",            "REQ_SCAN_START"),
    ("RPC_ID__Resp_WifiScanStart",           "RESP_SCAN_START"),
    ("RPC_ID__Req_WifiScanGetApNum",         "REQ_SCAN_AP_NUM"),
    ("RPC_ID__Resp_WifiScanGetApNum",        "RESP_SCAN_AP_NUM"),
    ("RPC_ID__Req_WifiScanGetApRecords",     "REQ_SCAN_AP_RECORDS"),
    ("RPC_ID__Resp_WifiScanGetApRecords",    "RESP_SCAN_AP_RECORDS"),
    ("RPC_ID__Req_WifiSetConfig",            "REQ_WIFI_SET_CONFIG"),
    ("RPC_ID__Resp_WifiSetConfig",           "RESP_WIFI_SET_CONFIG"),
    ("RPC_ID__Req_WifiConnect",              "REQ_WIFI_CONNECT"),
    ("RPC_ID__Resp_WifiConnect",             "RESP_WIFI_CONNECT"),
    ("RPC_ID__Req_WifiStaGetApInfo",         "REQ_STA_GET_AP_INFO"),
    ("RPC_ID__Resp_WifiStaGetApInfo",        "RESP_STA_GET_AP_INFO"),
    ("RPC_ID__Event_StaConnected",           "EVENT_STA_CONNECTED"),
    ("RPC_ID__Event_StaDisconnected",        "EVENT_STA_DISCONNECTED"),
]

WANTED_TYPES = [
    ("RPC_TYPE__Req",   "REQ"),
    ("RPC_TYPE__Resp",  "RESP"),
    ("RPC_TYPE__Event", "EVENT"),
]

#  envelope（`Rpc` そのもの）の field。名前は出典の field descriptor の綴り。
WANTED_ENVELOPE_FIELDS = [
    ("msg_type", "MSG_TYPE"),
    ("msg_id",   "MSG_ID"),
    ("uid",      "UID"),
]

#  `Rpc` の oneof payload。`(field 名, マクロ接尾辞, 対応する RpcId 列挙子名)`。
#  第 3 要素があるので「**field 番号 == msg_id**」という不変条件を
#  **機械が確かめられる**（出典 `rpc_core.c:190` がそう書いている）。
WANTED_PAYLOAD_FIELDS = [
    ("req_get_coprocessor_fwversion",  "REQ_GET_COPROC_FWVER",
     "RPC_ID__Req_GetCoprocessorFwVersion"),
    ("resp_get_coprocessor_fwversion", "RESP_GET_COPROC_FWVER",
     "RPC_ID__Resp_GetCoprocessorFwVersion"),
    ("req_wifi_disconnect",            "REQ_WIFI_DISCONNECT",
     "RPC_ID__Req_WifiDisconnect"),
    ("resp_wifi_disconnect",           "RESP_WIFI_DISCONNECT",
     "RPC_ID__Resp_WifiDisconnect"),
    ("req_get_mac_address",            "REQ_GET_MAC",
     "RPC_ID__Req_GetMACAddress"),
    ("resp_get_mac_address",           "RESP_GET_MAC",
     "RPC_ID__Resp_GetMACAddress"),
    ("req_get_wifi_mode",              "REQ_GET_WIFI_MODE",
     "RPC_ID__Req_GetWifiMode"),
    ("resp_get_wifi_mode",             "RESP_GET_WIFI_MODE",
     "RPC_ID__Resp_GetWifiMode"),
    ("req_wifi_init",                  "REQ_WIFI_INIT",       "RPC_ID__Req_WifiInit"),
    ("resp_wifi_init",                 "RESP_WIFI_INIT",      "RPC_ID__Resp_WifiInit"),
    ("req_set_wifi_mode",              "REQ_SET_WIFI_MODE",   "RPC_ID__Req_SetWifiMode"),
    ("resp_set_wifi_mode",             "RESP_SET_WIFI_MODE",  "RPC_ID__Resp_SetWifiMode"),
    ("req_wifi_start",                 "REQ_WIFI_START",      "RPC_ID__Req_WifiStart"),
    ("resp_wifi_start",                "RESP_WIFI_START",     "RPC_ID__Resp_WifiStart"),
    ("req_wifi_scan_start",            "REQ_SCAN_START",      "RPC_ID__Req_WifiScanStart"),
    ("resp_wifi_scan_start",           "RESP_SCAN_START",     "RPC_ID__Resp_WifiScanStart"),
    ("req_wifi_scan_get_ap_num",       "REQ_SCAN_AP_NUM",     "RPC_ID__Req_WifiScanGetApNum"),
    ("resp_wifi_scan_get_ap_num",      "RESP_SCAN_AP_NUM",    "RPC_ID__Resp_WifiScanGetApNum"),
    ("req_wifi_scan_get_ap_records",   "REQ_SCAN_AP_RECORDS", "RPC_ID__Req_WifiScanGetApRecords"),
    ("resp_wifi_scan_get_ap_records",  "RESP_SCAN_AP_RECORDS","RPC_ID__Resp_WifiScanGetApRecords"),
    ("req_wifi_set_config",            "REQ_WIFI_SET_CONFIG", "RPC_ID__Req_WifiSetConfig"),
    ("resp_wifi_set_config",           "RESP_WIFI_SET_CONFIG","RPC_ID__Resp_WifiSetConfig"),
    ("req_wifi_connect",               "REQ_WIFI_CONNECT",    "RPC_ID__Req_WifiConnect"),
    ("resp_wifi_connect",              "RESP_WIFI_CONNECT",   "RPC_ID__Resp_WifiConnect"),
    ("req_wifi_sta_get_ap_info",       "REQ_STA_GET_AP_INFO", "RPC_ID__Req_WifiStaGetApInfo"),
    ("resp_wifi_sta_get_ap_info",      "RESP_STA_GET_AP_INFO","RPC_ID__Resp_WifiStaGetApInfo"),
]

#  応答の**中身**の field。`(descriptor 配列名, マクロ接頭辞)`。
WANTED_SUBMESSAGES = [
    ("rpc__resp__get_coprocessor_fw_version__field_descriptors",
     "HOSTED_RPC_F_COPROC_FWVER"),
    ("rpc__resp__wifi_disconnect__field_descriptors",
     "HOSTED_RPC_F_WIFI_DISCONNECT"),
    ("rpc__resp__get_mac_address__field_descriptors",
     "HOSTED_RPC_F_GET_MAC"),
    #  段7d: netif の hwaddr に載せる MAC を訊くので**要求側**の field も要る
    #  （`mode`。1 番だと思っても書き写さない——ここで抽出させる）。
    ("rpc__req__get_mac_address__field_descriptors",
     "HOSTED_RPC_F_GET_MAC_REQ"),
    ("rpc__resp__get_mode__field_descriptors",
     "HOSTED_RPC_F_GET_MODE"),
    ("rpc__req__set_mode__field_descriptors",      "HOSTED_RPC_F_SET_MODE_REQ"),
    ("rpc__req__wifi_init__field_descriptors",     "HOSTED_RPC_F_WIFI_INIT_REQ"),
    ("wifi_init_config__field_descriptors",        "HOSTED_RPC_F_INITCFG"),
    ("rpc__req__wifi_scan_start__field_descriptors", "HOSTED_RPC_F_SCAN_START_REQ"),
    ("rpc__resp__wifi_scan_get_ap_num__field_descriptors", "HOSTED_RPC_F_AP_NUM"),
    ("rpc__req__wifi_scan_get_ap_records__field_descriptors", "HOSTED_RPC_F_AP_RECS_REQ"),
    ("rpc__resp__wifi_scan_get_ap_records__field_descriptors", "HOSTED_RPC_F_AP_RECS"),
    ("wifi_ap_record__field_descriptors",          "HOSTED_RPC_F_APREC"),
    ("rpc__req__wifi_set_config__field_descriptors", "HOSTED_RPC_F_SETCFG_REQ"),
    ("wifi_config__field_descriptors",             "HOSTED_RPC_F_WIFICFG"),
    ("wifi_sta_config__field_descriptors",         "HOSTED_RPC_F_STACFG"),
    ("rpc__resp__wifi_sta_get_ap_info__field_descriptors", "HOSTED_RPC_F_AP_INFO"),
    ("rpc__event__sta_disconnected__field_descriptors",  "HOSTED_RPC_F_EV_DISC"),
    ("wifi_event_sta_disconnected__field_descriptors",   "HOSTED_RPC_F_DISC"),
    ("rpc__resp__wifi_init__field_descriptors",    "HOSTED_RPC_F_RESP_WIFI_INIT"),
]


class Unavailable(Exception):
    """出典が無い＝**検査不能**（終了コード 2）。"""


class Mismatch(Exception):
    """出典の構造が想定外／生成物が陳腐化（終了コード 1）。"""


def read_text(path):
    if not os.path.isfile(path):
        raise Unavailable("出典が無い: %s" % path)
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        return f.read()


def parse_enum(text, tag):
    """`typedef enum _<tag> { NAME = <n>, ... } <tag>;` を dict へ。

    protobuf-c の生成物は列挙子に必ず明示の値を書く（= が無い形は出ない）。
    **値が書かれていない列挙子が出たら、想定外として落とす**（暗黙の連番を
    こちらで数え直すと、出典が変わったときに黙ってずれる）。
    """
    m = re.search(r"typedef\s+enum\s+_%s\s*\{(.*?)\}\s*%s\s*;" % (tag, tag),
                  text, re.S)
    if m is None:
        raise Mismatch("列挙 %s が見つからない（出典の構造が変わった？）" % tag)
    body = m.group(1)
    #  コメントを落とす（列挙子名を含むコメントがあるので先に消す）
    body = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    out = {}
    for name, val in re.findall(r"([A-Za-z_][A-Za-z0-9_]*)\s*=\s*(-?\d+)", body):
        out[name] = int(val)
    if not out:
        raise Mismatch("列挙 %s から 1 つも取れなかった" % tag)
    return out


def parse_field_descriptors(text, array_name):
    """`static const ProtobufCFieldDescriptor <array_name>[N] = {...}` を解く。

    各要素の先頭 4 つが `"name", <id>, <label>, <type>` である。
    要素数 N と実際に取れた個数が食い違ったら落とす（黙って一部だけ拾わない）。
    """
    m = re.search(
        r"static\s+const\s+ProtobufCFieldDescriptor\s+%s\s*\[\s*(\d+)\s*\]\s*=\s*\{"
        % re.escape(array_name), text)
    if m is None:
        raise Mismatch("field descriptor 配列が見つからない: %s" % array_name)
    declared = int(m.group(1))

    #  配列本体を波括弧の対応で切り出す（正規表現だけでは入れ子を切れない）。
    i = text.index("{", m.end() - 1)
    depth = 0
    for j in range(i, len(text)):
        if text[j] == "{":
            depth += 1
        elif text[j] == "}":
            depth -= 1
            if depth == 0:
                body = text[i + 1:j]
                break
    else:
        raise Mismatch("配列 %s の波括弧が閉じていない" % array_name)

    body = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    fields = re.findall(
        r'\{\s*"([A-Za-z_][A-Za-z0-9_]*)"\s*,\s*(\d+)\s*,\s*'
        r'(PROTOBUF_C_LABEL_[A-Z_]+)\s*,\s*(PROTOBUF_C_TYPE_[A-Z0-9_]+)\s*,',
        body)
    if len(fields) != declared:
        raise Mismatch(
            "%s: 宣言 %d 個に対し %d 個しか解けなかった（出典の書式が変わった？）"
            % (array_name, declared, len(fields)))
    return [(n, int(i_), lab, ty) for (n, i_, lab, ty) in fields]


def stable_label(path):
    """**生成物に絶対パスを焼かない**（7b §2-4 で踏んだ）。

    手で撃つ（相対パス）ときと CMake から撃つ（絶対パス）ときで生成物が
    変わると、自分の陳腐化検査が偽陽性になる。basename だけを書く。
    """
    return os.path.basename(path)


def generate(pbc_path, pbh_path):
    pbc = read_text(pbc_path)
    pbh = read_text(pbh_path)

    rpc_type = parse_enum(pbh, "RpcType")
    rpc_id = parse_enum(pbh, "RpcId")
    envelope = parse_field_descriptors(pbc, "rpc__field_descriptors")
    env_by_name = {n: (i, lab, ty) for (n, i, lab, ty) in envelope}

    L = []
    a = L.append
    a("/*")
    a(" *  **自動生成。手で編集しない。**")
    a(" *")
    a(" *  生成器: cmake/a1_p4_rpc_proto_extract.py")
    a(" *  出典  : %s / %s" % (stable_label(pbc_path), stable_label(pbh_path)))
    a(" *          （esp-hosted 2.12.9 の protobuf-c 生成物。読み取り専用）")
    a(" *")
    a(" *  段 7c は上流の RPC 実装も protobuf-c もリンクしない。要求 1 本ぶんの")
    a(" *  符号化を自前で書くため、**ID と field 番号だけ**をここへ機械抽出する。")
    a(" *  判定基準: 非公開作業記録/20260816-p4-7c-rpc-wifi/AC.md §3-2")
    a(" */")
    a("")
    a("#ifndef HOSTED_RPC_IDS_H")
    a("#define HOSTED_RPC_IDS_H")
    a("")
    a("/*  Rpc envelope の field 番号（`Rpc` メッセージそのもの）  */")
    for name, sfx in WANTED_ENVELOPE_FIELDS:
        if name not in env_by_name:
            raise Mismatch("envelope に field '%s' が無い" % name)
        fid, lab, ty = env_by_name[name]
        a("#define HOSTED_RPC_FIELD_%-12s %-6d /* %s %s */"
          % (sfx, fid, ty.replace("PROTOBUF_C_TYPE_", ""), name))
    a("")
    a("/*  RpcType（msg_type の値）  */")
    for name, sfx in WANTED_TYPES:
        if name not in rpc_type:
            raise Mismatch("RpcType に '%s' が無い" % name)
        a("#define HOSTED_RPC_TYPE_%-10s %-6d /* %s */" % (sfx, rpc_type[name], name))
    a("")
    a("/*  RpcId（msg_id の値）  */")
    for name, sfx in WANTED_IDS:
        if name not in rpc_id:
            raise Mismatch("RpcId に '%s' が無い" % name)
        a("#define HOSTED_RPC_ID_%-24s %-6d /* %s */" % (sfx, rpc_id[name], name))
    a("")
    a("/*")
    a(" *  oneof payload の field 番号。")
    a(" *")
    a(" *  出典 `rpc_core.c:190` は `req.payload_case = (Rpc__PayloadCase) msg_id;`")
    a(" *  と書いている＝**payload の field 番号は msg_id そのもの**である。")
    a(" *  その不変条件を**機械が確かめられる**ように、両方を書き出して")
    a(" *  `_Static_assert` を並べる（下）。手で「同じはず」と決めない。")
    a(" */")
    for name, sfx, id_name in WANTED_PAYLOAD_FIELDS:
        if name not in env_by_name:
            raise Mismatch("envelope に payload field '%s' が無い" % name)
        fid, lab, ty = env_by_name[name]
        a("#define HOSTED_RPC_PAYLOAD_%-24s %-6d /* %s */" % (sfx, fid, name))
    a("")
    for name, sfx, id_name in WANTED_PAYLOAD_FIELDS:
        a("_Static_assert(HOSTED_RPC_PAYLOAD_%s == HOSTED_RPC_ID_%s,"
          % (sfx, sfx))
        a("               \"payload field number != msg_id (%s)\");" % name)
    a("")
    a("/*  応答メッセージの中身の field 番号  */")
    for array_name, prefix in WANTED_SUBMESSAGES:
        try:
            fields = parse_field_descriptors(pbc, array_name)
        except Mismatch:
            raise
        a("/*  %s  */" % array_name)
        for fname, fid, lab, ty in fields:
            a("#define %s_%-14s %-4d /* %s */"
              % (prefix, fname.upper(), fid, ty.replace("PROTOBUF_C_TYPE_", "")))
        a("")
    a("/*")
    a(" *  出典の総数（構造が変わったことに気づくための目印）。")
    a(" *  **判定に使う数ではない**——出典が増えても本段の符号化は変わらない。")
    a(" *  ここが動いたら「出典の版が変わった」と読む。")
    a(" */")
    a("#define HOSTED_RPC_ENVELOPE_NFIELD   %d" % len(envelope))
    a("#define HOSTED_RPC_NUM_RPCID         %d" % len(rpc_id))
    a("")
    a("#endif /* HOSTED_RPC_IDS_H */")
    return "\n".join(L) + "\n"


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--pbc", required=True, help="esp_hosted_rpc.pb-c.c（出典）")
    p.add_argument("--pbh", required=True, help="esp_hosted_rpc.pb-c.h（出典）")
    p.add_argument("--contract", required=True, help="生成物（コミットする）")
    p.add_argument("--write", action="store_true",
                   help="生成物を書き出す（既定は照合のみ）")
    args = p.parse_args()

    try:
        text = generate(args.pbc, args.pbh)
    except Unavailable as e:
        sys.stderr.write("a1_p4_rpc_proto_extract: **検査不能** %s\n" % e)
        return 2
    except Mismatch as e:
        sys.stderr.write("a1_p4_rpc_proto_extract: **不合格** %s\n" % e)
        return 1

    if args.write:
        d = os.path.dirname(args.contract)
        if d:
            os.makedirs(d, exist_ok=True)
        with open(args.contract, "w", encoding="utf-8") as f:
            f.write(text)
        sys.stdout.write("a1_p4_rpc_proto_extract: 書き出した %s\n"
                         % stable_label(args.contract))
        return 0

    if not os.path.isfile(args.contract):
        sys.stderr.write(
            "a1_p4_rpc_proto_extract: **不合格** 生成物が無い: %s\n"
            "  `--write` で作ってからコミットすること。\n" % args.contract)
        return 1
    with open(args.contract, "r", encoding="utf-8") as f:
        have = f.read()
    if have != text:
        #  どこが違うかを出す（「違う」だけでは直せない）。
        import difflib
        d = list(difflib.unified_diff(have.splitlines(), text.splitlines(),
                                      "committed", "regenerated", lineterm="",
                                      n=1))
        sys.stderr.write(
            "a1_p4_rpc_proto_extract: **不合格** 生成物が陳腐化している\n"
            + "\n".join(d[:40]) + "\n")
        return 1
    sys.stdout.write(
        "a1_p4_rpc_proto_extract: 合格（envelope %d field・RpcId %d 個から抽出）\n"
        % (text.count("HOSTED_RPC_FIELD_") + text.count("HOSTED_RPC_PAYLOAD_"),
           len(WANTED_IDS)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
