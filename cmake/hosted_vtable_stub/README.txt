段7b H1 の「configure 時の抽出」専用のスタブ。

`esp/p4hosted/p4hosted_osi.h`（B）は <kernel.h>/<t_syslog.h> を引くが、
`hosted_osi_funcs_t` の**宣言そのもの**はカーネル型を 1 つも使わない。
configure 時にはビルド生成物（kernel_cfg.h 等）がまだ無いので、
宣言を読むのに必要な最小限だけをここで供給する。

**これは検査の本体ではない。** 本体は `generated/hosted_vtable_contract.h` を
実ビルドの TU（実物の include path）でコンパイルすることであり、
ここのスタブは「名前・順序の食い違いを configure で早く落とす」ためだけにある。
