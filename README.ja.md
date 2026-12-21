# FastOTA · ESP32-C3 の Bluetooth LE ファームウェア更新

[English](README.md) · [简体中文](README.zh-CN.md) · **日本語** · [Español](README.es.md) · [Deutsch](README.de.md)

[ダウンロード](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/releases/latest) · [初期設定](docs/installation.md) · [実測条件](docs/benchmarks.md) · [通信仕様](docs/protocol.md)

FastOTA は BLE だけで ESP32-C3 のアプリを更新します。受信しながらデータを展開または復元し、実行中でない側のスロットを消去して書き込み、読み戻して照合します。イメージ全体の検証に成功してから起動先を切り替えます。初回起動の自己診断で問題が見つかれば、直前の正常なアプリに戻せます。Wi-Fi や圧縮ファイル用の一時パーティションは不要です。

## 実機試験で最速だった構成

Apple M4 搭載 Mac と 4 MiB の ESP32-C3 を使用し、起動可能な **1,894 KiB** のイメージを転送しました。各行はリリース候補の実機試験 3 回の中央値です。BEGIN から検証と起動スロットの選択が終わる READY までを計測しました。試験用受信機は事前に登録したテストイメージのみを受け付けます。探索、接続、手動確認、再起動と自己診断には別途時間がかかります。

| 条件 | BLE 転送量 | 中央値 | 構成 |
|---|---:|---:|---|
| 小規模な差分、書き込み先に類似データあり | 41,825 B | **2.116 秒** | DP02 汎用 |
| 反復の多い変換表を含む全体更新、消去済み | 296,924 B | **4.865 秒** | XZ01 汎用 |
| コードを含む全体更新、使用済みスロット | 774,368 B | **10.264 秒** | XZ01 XMC-D |
| 圧縮しにくいデータをそのまま送信 | 1,939,456 B | **23.972 秒** | RAW XMC-D |

コードを含む全体更新は、この 3 回のうち最短で 10.159 秒でした。5 秒以内の結果は圧縮率と書き込み先の状態に依存します。対象機器をそろえた他製品との比較は行っていません。[全試行の記録](bench/results)には 1,984 KiB のスロット全体を使う試験や A/B を 16 回連続で切り替えた記録もあります。

## 初回の更新

1. [導入手順](docs/installation.md)を読み、基板とパーティションを確認します。既存の Flash をバックアップします。対応する開発ボードに初回のみ USB で `embedded` を書き込みます。
2. 通常起動してから **BOOT（GPIO9）を 1.2 秒以上**押して離します。ソフトウェアリセット後に更新モード（FBL）に入り、`FastOTA-C3` を広告します。リセット中は BOOT を押し続けないでください。
3. 送信アプリで基板を選び、更新先のアプリ全体を含む `.bin` を指定します。必要に応じて `.fxz` または旧版に合う `.dp2` を追加します。自動モードで開始します。
4. 送信側と基板のコンソールに表示された 16 桁のハッシュを照合します。一致した場合のみ GPIO9 を押し直し、短く押して離します。確定前は長押しで中止できます。
5. READY の後に再起動し、自己診断後の **VALID** を確認します。切断した場合は実際の起動スロットを確認してから最初からやり直します。

| 構成 | 1 スロット | 特徴 |
|---|---:|---|
| embedded | 1,984 KiB | 全機能。アプリのメニューからも FBL を要求可能 |
| minimal | 1,984 KiB | RAW、ZL01、DP01、DP02 に対応する小型版 |
| fbl | 1,792 KiB | 384 KiB の独立した TEST 領域。業務アプリに BLE スタックは不要 |

独立版では GPIO3 を Low にしてリセットし、RESET を離してからも 2 秒間 Low を保持します。承認には GPIO9 を使います。独立版はパーティションと製品識別子が異なります。FBL 本体や工場書き込み用イメージを OTA で送信しないでください。

## 送信アプリと配布ファイル

[Windows / Linux](clients/desktop/README.md) は Qt と Bleak、[macOS / iOS](clients/apple/README.md) は SwiftUI と CoreBluetooth、[Android 8 以降](clients/android/README.md) は Java を使います。iPhone へは Xcode で開発チームを選んで署名します。Apple 版では大きなファイルに RV01 を試せます。小さな差分は通常接続のほうが早く完了する場合があります。

```sh
python3 tools/compress.py --best new.bin
python3 tools/pack.py old.bin new.bin --format both
./fastota --scan --timeout 15
./fastota --device UUID --bin new.bin --xz new.fxz --mode full --turbo --reboot
```

圧縮と差分作成はリリース時に行います。元の `.bin` を必ず同梱してください。SHA-256 だけでは配布元の身元を確認できません。信頼できるファイルのみ使用し、製品では署名とセキュアブートを別途検討してください。

オリジナル部分は[独自の MIT-NC 非商用ライセンス](LICENSE)で公開しています。商用利用には別途許可が必要です。標準 MIT や [OSI の定義](https://opensource.org/osd)とは異なります。[第三者のライセンス](NOTICE.md)はそのまま適用されます。
