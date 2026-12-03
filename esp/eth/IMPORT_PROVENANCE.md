# esp/eth/ 取り込み元（出典と sha256）

- 取り込み: 2026-08-15（段E・Unit PoE-P4 の Ethernet 載せ替え）
- 移植元: `~/TOPPERS/ESP32/esp32_p4`（HEAD `b298550`）——**読み取りのみ。1 バイトも変更していない**
- 実機 PASS の根拠: `esp32_p4/HANDOFF.md:1249-1263`（DHCP/ping/UDP/TCP/HTTP、240 秒 3060 パケット 0% ロス）。
  **その実績と同一個体**（MAC `xx:xx:xx:xx:b6:3e`）で本 repo 側を確かめる。

**この表は `cmake/a1_p4_eth_import_audit.sh` が configure 時に検査する**（乖離したら止まる）。
取り込み後に本 repo 側で改変したファイルは「改変」列に理由を書く（改変ゼロが既定）。

| 本 repo | 移植元（esp32_p4 配下） | 行 | sha256（取り込み時＝移植元） | 改変 |
|---|---|---:|---|---|
| `esp/eth/os/eth_os_fmp3.c` | `eth_p4_module/eth_os/eth_os_fmp3.c` | 814 | `4b1f73f7b47ee0b4f8a3e5a12f31c0800e248a98deb533423d83f45ae9c14328` | 無 |
| `esp/eth/os/fmp3_eth_pools.c` | `eth_p4_module/eth_os/fmp3_eth_pools.c` | 343 | `d6edd6a6f0e893d7f4541ae2e7a7ae47ec1a936cf0177ef67e59e4143cf25bf3` | 無 |
| `esp/eth/os/fmp3_eth_pools.h` | `eth_p4_module/eth_os/fmp3_eth_pools.h` | 193 | `d51c79c6f33e65b867e64dad0fc66e1de66f29a0cb6eca7ea503c20ed65d2a17` | 無 |
| `esp/eth/os/fmp3_eth_pools.cfg` | `eth_p4_module/eth_os/fmp3_eth_pools.cfg` | 89 | `8c3a39418821e95ea3964372cca41c804c72c08d563f9a51908f442aa0e602fa` | 無 |
| `esp/eth/os/mapping.md` | `eth_p4_module/eth_os/mapping.md` | 185 | `d6f840d49d667ff7445a2e2911783c73013f8b6436d5c53f74863b0d43458d37` | 無 |
| `esp/eth/os/shim_include/freertos/FreeRTOS.h` | `eth_p4_module/eth_os/shim_include/freertos/FreeRTOS.h` | 41 | `797b6017585dafe72c8f707bbe6ac844d4d48a82f27d6a650a55125ded9ec04d` | 無 |
| `esp/eth/os/shim_include/freertos/portmacro.h` | `eth_p4_module/eth_os/shim_include/freertos/portmacro.h` | 37 | `a1ff3eeb752c459d890572e6c965b9039ba8ff1682b8903a90b3297bec1fc8a3` | 無 |
| `esp/eth/os/shim_include/freertos/projdefs.h` | `eth_p4_module/eth_os/shim_include/freertos/projdefs.h` | 35 | `84de8bf5e3830c8e49b280e34af85a23f44231141f985ebf341b873b6026e441` | 無 |
| `esp/eth/os/shim_include/freertos/queue.h` | `eth_p4_module/eth_os/shim_include/freertos/queue.h` | 46 | `9114ea902be016c5db13691ae1b8af05714e1d46ae71d09b70ce134f322d0ab4` | 無 |
| `esp/eth/os/shim_include/freertos/semphr.h` | `eth_p4_module/eth_os/shim_include/freertos/semphr.h` | 40 | `e80442fcbedbcccaf2b3b32dd626ea9738e2ce7cce13982efebd090d03005148` | 無 |
| `esp/eth/os/shim_include/freertos/task.h` | `eth_p4_module/eth_os/shim_include/freertos/task.h` | 59 | `5253dcf8db2d78d22bcc3c129f917cd1e2562615bbdc4c1dc0afff8cca562432` | 無 |
| `esp/eth/net/netif_esp_eth.c` | `eth_p4_module/lwip_port/netif_esp_eth.c` | 282 | `64f274d16523bbd1563b4fc5c084912d8e645858013090fc8cdf9ca3215f4390` | 無 |
| `esp/eth/net/netif_esp_eth.h` | `eth_p4_module/lwip_port/netif_esp_eth.h` | 87 | `ef4c85c1834da1b560f6732b28d650898dedbd4b20f7780897e8172fc855408a` | 無 |
| `esp/eth/lwip_port/sys_arch.c` | `wifi_p4_module/lwip_port/sys_arch.c` | 553 | `a87ee2c185819fe86e888664f85da646e7194bd6e7b3aedb085601cefe7ea71d` | 無 |
| `esp/eth/lwip_port/fmp3_lwip_pools.c` | `wifi_p4_module/lwip_port/fmp3_lwip_pools.c` | 652 | `9830ecbc2f866e916ff9074320b42d5b17804e989f3094346c251c4ae8869410` | 無 |
| `esp/eth/lwip_port/fmp3_lwip_pools.h` | `wifi_p4_module/lwip_port/fmp3_lwip_pools.h` | 217 | `d630ab0c95bf1bec20e137768b77dbeb3f7ccb939e541c2088d4df4e67a4bca9` | 無 |
| `esp/eth/lwip_port/fmp3_lwip_pools.cfg` | `wifi_p4_module/lwip_port/fmp3_lwip_pools.cfg` | 132 | `1033a5e618aef6773f1bd5df37fdd8a7efc89f4f7523dcd5f374b1168bb6e178` | 無 |
| `esp/eth/lwip_port/include/lwipopts.h` | `wifi_p4_module/lwip_port/include/lwipopts.h` | 225 | `4ef55749cc7d6e59271d6a231a1a3a19bad4158c62dc93f1556122852af85b68` | 無 |
| `esp/eth/lwip_port/include/arch/cc.h` | `wifi_p4_module/lwip_port/include/arch/cc.h` | 130 | `97844f038d16e5342151689af9d051db33e101e9c54b38c367c228c435055f77` | 無 |
| `esp/eth/lwip_port/include/arch/sys_arch.h` | `wifi_p4_module/lwip_port/include/arch/sys_arch.h` | 61 | `6f56f5f7543e96ad0ec6f43c5ead941067f0d485697ca9fbb638f0dba8f53dd7` | 無 |
| `esp/eth/app/eth_conn_common.c` | `eth_p4_module/apps/common/eth_conn_common.c` | 111 | `0cf1e2e4b14b8f0b18a3857eb4a8777647a8486f1b91b6ec0c388a7f053200f4` | 無 |
| `esp/eth/app/eth_conn_common.h` | `eth_p4_module/apps/common/eth_conn_common.h` | 101 | `123ae869b199191b244ab53cb57525174a50681e5bba334a1905d44a63ee712d` | 無 |
| `esp/eth/app/net_probe_tests.c` | `wifi_p4_module/net/net_probe_tests.c` | 353 | `a7ea3db152fea19d8af1ac4319b3e599fd2898a92e7d3f328b35983d67f9e641` | 無 |
| `esp/eth/app/net_probe_tests.h` | `wifi_p4_module/net/net_probe_tests.h` | 53 | `ba775d46ecfeda71e5feeec6039dbb1ef61f99063a6f578c398617577041519a` | 無 |
| `esp/eth/app/fmp_eth_sta/fmp_eth_sta.c` | `eth_p4_module/apps/fmp_eth_sta/fmp_eth_sta.c` | 209 | `6ea3270d73f3afc927fc1d51d24ce1746801ad6d4eb485c124a4b1938ea96a85` | **有**（下記 1 箇所） |
| `esp/eth/app/fmp_eth_sta/fmp_eth_sta.h` | `eth_p4_module/apps/fmp_eth_sta/fmp_eth_sta.h` | 26 | `d3de4e341495b249f20cb0e5ba5e03af2b2c1c4c1e4d74063ff12a6728605f9c` | 無 |
| `esp/eth/app/fmp_eth_sta/fmp_eth_sta.cfg` | `eth_p4_module/apps/fmp_eth_sta/fmp_eth_sta.cfg` | 31 | `b1985664d64d376cdcb776ae8b998d836b2567edd9fc20076efd3f4416f65b6f` | 無 |
| `esp/eth/app/fmp_eth_sta/idf_link_stubs.c` | `eth_p4_module/apps/fmp_eth_sta/idf_link_stubs.c` | 175 | `f0f9fed80ddac66c7e373d69b60cb84f9d2683f4fa6a39266835744af44e045b` | 無 |
| `esp/eth/esp_event/esp_event_override.c` | `wifi_p4_module/esp_event/esp_event_override.c` | 427 | `516e80f311f59d62204835a85cf1767dd1eaef5a30c9f0c102044c7cfc7be3d0` | 無 |
| `esp/eth/app/fmp_eth_probe/fmp_eth_probe.c` | `eth_p4_module/apps/fmp_eth_probe/fmp_eth_probe.c` | 108 | `1cbbd8f9bc06d38f731261f20bcddd444331b507ad6c6d9a9e4262b3a81e6b44` | 無 |
| `esp/eth/app/fmp_eth_probe/fmp_eth_probe.h` | `eth_p4_module/apps/fmp_eth_probe/fmp_eth_probe.h` | 27 | `de5e7db32ec1e015bac6b56b8bfb90f8715a5f2110aa2e2b166a64f214b09844` | 無 |
| `esp/eth/app/fmp_eth_probe/fmp_eth_probe.cfg` | `eth_p4_module/apps/fmp_eth_probe/fmp_eth_probe.cfg` | 29 | `e77bacd9a53629f3ff52b215837e6b8a58dd0bee385da5d0b56c5711b1da81fa` | 無 |
| `esp/eth/app/fmp_eth_probe/idf_link_stubs.c` | `eth_p4_module/apps/fmp_eth_probe/idf_link_stubs.c` | 148 | `7ce039b8d470036a82f643f5b7e1d8fc021a1634cfa8c6421f55d9a4d77c9c57` | 無 |

### 申告した改変（1 件）

`esp/eth/app/fmp_eth_sta/fmp_eth_sta.c` — **`#ifdef NET_PING_EXTRA_IP` の 8 行を 1 箇所追加した**（他は無改変）。

- **理由**: 段E の判定 E-3 は「ゲートウェイ **と PC** の両方へ ping が届くこと」を要求する
  （`非公開作業記録/20260815-poep4-stageE/AC.md` §4-2）。移植元はゲートウェイにしか撃たないので、
  PC 宛が測れない。
- **射程**: `NET_PING_EXTRA_IP` が定義されたときだけ増える。**`pass` の式は 1 文字も変えていない**
  ——移植元との surface 比較（判定 E-5）が意味を保つように、追加した ping の結果は
  **報告のみで判定に入れない**。
- ⇒ 監査（`cmake/a1_p4_eth_import_audit.sh`）はこの行を「改変」として照合対象から外す。

---

## 取り込まなかったもの（と、その理由）

| 移植元 | 理由 |
|---|---|
| `eth_p4_module/apps/_build_eth_common.sh`（598 行）・`apps/*/build_eth_*.sh` | **`configure.rb`+make（classic）前提**。本 repo の classic は 2026-07-20 に全廃済みで、FMP3 側は CMake が正準。IDF 側（`--wrap` ＋ `--whole-archive` ＋ 6 本の post-link 監査）の作法だけを `esp/eth/build_eth_app_p4.sh` へ写した |
| `eth_p4_module/eth_os/build_eth_lib.sh` | 同上。ninja からコンパイル命令を採取する**機構は写した**（`esp/eth/build_eth_lib_espidf_esp32p4.sh`） |
| （`fmp_eth_probe` は **2026-08-15 に追加取り込みした**——判定 E-1 が要求するリンク速度・全二重の読み出し（`ETH_CMD_G_SPEED`/`G_DUPLEX`）を持つのが移植元ではこのアプリだけだったため） | — |
| **素の lwIP 2.2.1 ツリー**（`~/TOPPERS/asp3_esp_idf/lwip`） | 本 repo は「ESP-IDF only」。lwIP 本体は **submodule `esp-idf`(v5.5.4) の `components/lwip/lwip`** から供給する。S3/LX6 側に同じ形の実績がある（`esp/boot/build_lwip_lib_espidf_esp32s3.sh`）。**新しい外部依存を増やさない** |
| `wifi_p4_module/esp_netif/include/**`（IDF ヘッダ 2,540 行の複製） | 複製せず、override コンポーネントの `INCLUDE_DIRS` を **submodule の実ヘッダ**（`esp-idf/components/esp_netif/include`）へ向ける。同じ理由で `esp_event/include/**` も複製しない |
| `wifi_p4_module/lwip/CMakeLists.txt`・`esp_netif/CMakeLists.txt`・`esp_event/CMakeLists.txt` | 中身が `$HOME/TOPPERS/fmp3_3.4` 等を指しているので**書き直した**（本 repo 版は `esp/eth/{lwip,esp_netif,esp_event}/CMakeLists.txt`）。方式（同名 override で本物のソースをビルドさせない）はそのまま |
