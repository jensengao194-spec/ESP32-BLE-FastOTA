# FastOTA · ESP32-C3 の Bluetooth LE ファームウェア更新

[English](README.md) · [简体中文](README.zh-CN.md) · **日本語** · [Español](README.es.md) · [Deutsch](README.de.md)

[ダウンロード](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/releases/latest) · [初期設定](docs/installation.md) · [実測条件](docs/benchmarks.md) · [通信仕様](docs/protocol.md) · [AI 導入ガイド](README.ai.md) · [Android RC5 · XMC-D](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/releases/tag/v1.3.0-rc.5)

**1.99 MB の全体更新、5 回すべて 11 秒未満**

Android と ESP32-C3 の BLE 接続を準備し、2 種類のファームウェアを 5 回ずつ更新しました。BEGIN から READY までの平均は実用アプリが **3.516 秒**、画像入りのテスト版が **10.713 秒** でした。テスト版の最短は **10.588 秒**。圧縮データの平均転送速度は **148.17 kB/s**、元のサイズで計算した実効速度は平均 **185.53 kB/s**、最高 **187.71 kB/s** です。事前圧縮、接続、手動確認、再起動の時間は含みません。Mac は以前の測定値です。

![FastOTA · ESP32-C3 Super Mini · Android TX18 · 1.99 MB の全体更新、5 回すべて 11 秒未満](docs/images/fastota-esp32-c3-super-mini.png)

TX18 は検証済みの 4 MiB XMC-D（JEDEC `46 40 16`）用の実験版です。アンテナ、電源、地域の無線規制を確認してください。 [測定条件](docs/benchmarks.md#android-rc5-benchmarks)

最初に USB で FastOTA を書き込むと、次回からはパソコンやスマートフォンで ESP32-C3 を更新できます。アプリの `.bin` を一つ選び、**自動圧縮**のまま送信します。受信側は空いているスロットに書き込み、検証後に起動先を切り替えます。Wi-Fi は不要です。

**1.2 の新機能** · BOOT に手が届かない場合は、[署名による更新手順](docs/signed-entry.md)で独自の公開鍵を設定し、Python から更新できます。配布済みバイナリではボタン操作が必要です。

**スキャンしても見つからないとき**　通常起動後に BOOT を 1.2 秒以上押して離します。自動的に再起動したら `FastOTA-C3` を探してください。リセット中は BOOT を離しておきます。

## 初めて使うとき

[ダウンロードページ](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/releases/latest)の Assets から次の二つを選びます。対象は USB Serial/JTAG と GPIO9 の BOOT ボタンを備えた 4 MiB の ESP32-C3（リビジョン v0.3 以降）です。

1. 基板には **FastOTA-C3-embedded.zip** を使います。初回はブートローダーとパーティションテーブルを上書きします。[手順書](docs/installation.md)に従い、バックアップを取ってから `factory/` のファイルを USB で書き込んでください。
2. [Windows・Linux](clients/desktop/README.md) は x64 版を展開し、[Apple シリコンの Mac](clients/apple/README.md) は arm64 版の FastOTA.app を開きます。[Android](clients/android/README.md) はデバッグ APK、[iPhone](clients/apple/README.md) は Xcode で署名したアプリを使います。シミュレータ版は実機にはインストールできません。

## Bluetooth で更新する

1. 上記の BOOT 操作か、USB コンソール（115200 bps）で `fbl` を入力して Enter を押し、更新モードに入ります。
2. 機器の ID を確認し、更新先の **`ota/fastota_demo.bin`** を選んで送信します。初回の練習には同じバージョンでも構いません。
3. `FastOTA CONFIRM` が出たら、送信側と基板の 16 桁の値がすべて一致する場合だけ BOOT を短く押して離します。
4. `READY` は書き込みと検証の完了です。再起動後、コンソールに **`FastOTA VALID`** と出れば新しいアプリの自己診断も完了です。転送中の切断は最初からやり直し、確定時の切断はまず起動したバージョンを調べます。

## 構成の選び方

`embedded` と `minimal` は各スロット 1,984 KiB です。軽量版の `minimal` では XZ と逆接続を省きます。独立した `fbl` 版はローダーに 384 KiB、各アプリに 1,792 KiB を割り当てます。GPIO3 を Low にしてリセットし、RESET を離してからも 2 秒以上保ちます。確認は GPIO9、送信するファイルは `ota/fastota_app.bin` です。異なる構成の工場出荷用ファイルを混ぜないでください。

v1.1.0 の [Mac 実測](bench/results/v1.1-app.csv)では 372,896 バイトが 212,448 バイトになり、各 3 回の中央値は通常 4.995 秒、Turbo 3.121 秒でした。探索、接続、手動確認、再起動を除きます。FT2 は進捗通知をまとめ、受信中に書き込み先の消去を進めます。[計測条件](docs/benchmarks.md) · [製品への組み込み](docs/installation.md#building-and-integrating)

## ライセンス

独自部分は [MIT + NO CLAUDE（MITNC-1.0）](LICENSE) です。独立した利用者は条件に従って商用利用できます。Anthropic などの除外対象と再配布条件は第 2 条をご覧ください。[第三者のライセンス](NOTICE.md)は引き続き適用されます。
