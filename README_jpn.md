<!-- =============================================================================
SYNWAVE-ENCODER
Copyright (C) JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
GPL-3.0-or-later - see LICENSE
============================================================================= -->

<p align="center">
  <img src="images/SYNWAVE_BANNER.svg" alt="SYNWAVE-ENCODER banner" width="100%">
</p>

# SYNWAVE-ENCODER

<p align="center">
  <a href="README.md">English</a> |
  <a href="README_spa.md">Español</a> |
  <a href="README_deu.md">Deutsch</a> |
  <a href="README_fra.md">Français</a> |
  <a href="README_ita.md">Italiano</a> |
  <b>日本語</b> |
  <a href="README_zho.md">简体中文</a> |
  <a href="README_por.md">Português</a>
</p>

**プロジェクトで独自開発する SYNWAVE の符号化エンジンです。**

<p align="center">
  <img src="https://img.shields.io/badge/License-GPL%203.0--or--later-D90429.svg" alt="GPL-3.0-or-later">
  <img src="https://img.shields.io/badge/Language-C%2B%2B20-5E656E.svg" alt="Language: C++20">
  <img src="https://img.shields.io/badge/Version-0.0.9-D90429.svg" alt="Version: 0.0.9">
  <img src="https://img.shields.io/badge/Maturity-functional-0B0B0D.svg" alt="Maturity: functional">
</p>

---

**現状の正直な説明:** このリポジトリは初期段階です。実装されているのは以下に挙げる内容だけで、SYNWAVE の実機で動かしたものもありません。

---

## 📋 概要

| | |
|---|---|
| バージョン | `0.0.9` |
| 成熟度 | 動作する段階 |
| 技術構成 | C++20 |
| 対象 | 演算モジュール上の Linux |
| ライセンス | GPL-3.0-or-later |
| テスト | 39 (`ctest`) |

## 📡 これは何か

プロジェクトで独自開発する SYNWAVE の符号化エンジンです。

SYNWAVE は、外部増幅器向けの小信号 RF 出力を持つデジタル FM（87-108 MHz）と DAB（174-230 MHz）の送信機・励振器のプロジェクトです。数値は設計目標であり、実測値ではありません。

## 🧩 アーキテクチャ

<p align="center">
  <img src="images/architecture.svg" alt="アーキテクチャ" width="100%">
</p>

SYNWAVE-MEDIA からサンプルを受け取り、SYNWAVE-MUX にフレームを渡します。DAB+ の音声は独自の AAC LC エンコーダーか外部エンコーダーで符号化でき、多重は符号化済み（ETI または EDI）で受け取ることもできます。FM 用のマルチバンド音声プロセッサはライブラリとして書かれており、コンピューター上でしか動かしていません。

### 最初の実験段階の範囲

FM のみ、搬送波は 1 つ、電力増幅器なし。作業は FM 経路（コンポジット用に整えたステレオ音声）と DAB+ のデータモデルから同時に始めます。FM コンポジットと RDS データは SYNWAVE-MUX が作り、このリポジトリは音声とサービス信号の符号化と準備だけを行います。

### 差し替え可能なコーデックインターフェース

`include/synwave/codec.hpp` は音声コーデックの取り付け方を定義します。SYNWAVE は他者のコーデックをリンクも配布もしません。このリポジトリの AAC LC / HE-AAC エンコーダーは独自のものです（特許の注意は `docs/CODEC_STAGES.md`）。利用者が別途用意したコーデックをこのインターフェースで接続することもできます。

- `CodecConfig`：PCM のサンプルレート、チャンネル数（1 または 2）、目標ビットレート（8～384 kbps）、1 フレームのチャンネルあたりサンプル数（DAB+ のフレーム長は 960）。`validate()` が範囲を検査します。
- `PcmFrame`：-1 から +1 の間のインターリーブ浮動小数点 1 フレーム分で、値の数はちょうど `frame_samples * channels` です。
- `AccessUnit`：コーデックが 1 フレームについて出力したバイト列です。
- `Codec`（抽象）：`name()`、`test_only()`、`state()`、`configure()`、`encode()`、`flush()`、`reset()`。失敗しうるメソッドは、成功なら空文字列、そうでなければ問題の内容を返します。状態は `Unconfigured`、`Ready`、`Failed` のいずれかで、符号化に失敗するとコーデックは `Failed` のまま何も追加せず、`reset()` だけが元に戻します。
- `NullTestCodec`（`null-test`）：圧縮しません。各アクセスユニットは 16 ビットのリトルエンディアン PCM のフレームそのものです。ホストのテスト専用で、`test_only()` を報告し、`allow_test_codecs` がオンでない限りカタログに拒否されます。送信には絶対に使わないでください。
- `CodecCatalog`：登録されたファクトリから、名前を指定して設定済みのコーデックを作ります。名前 `none`（既定）は何も作りません。
- `parse_codec_selection()`：コーデック名、`allow_test_codecs`、`CodecConfig` の値を設定テキストから読み込みます（`docs/examples/codec.conf` を参照）。値はすべてファイルにあり、コードには含まれません。

プラグインは `Codec` を実装し、カタログにファクトリを登録して、`codec = <名前>` で選びます。このリポジトリの AAC エンコーダーもこの形式のプラグインとして提供しており、PC 上のテストで確認しています。SYNWAVE のハードウェア上ではまだ動かしていません。

### FM 用マルチバンド音声プロセッサ

`include/synwave/fm_processor.hpp` は、48 kHz のきれいなステレオ音声をプリエンファシス済みの 192 kHz の処理音声に変換し、SYNWAVE-MUX のステレオジェネレーターに渡せる形にします。内容はローカット、位相ローテーター、無音ゲート付きの緩やかなレベル制御、コンプレッサーと先読みリミッターを持つ 5 帯域、プリエンファシス、オーバーシュート補正付きクリッパー、そして設定した上限を超えるサンプルを通さない最終リミッターです。遅延は固定です（既定の設定で 4.5 ms）。DAB+ は通りません。動かしたのはコンピューター上だけで、装置上でこれを呼び出すものはまだなく、音を聴いて評価した人もいません。`docs/PROCESSOR.md` を参照してください。各帯域には専用の緩やかなレベル制御を追加でき（既定はオフ）、帯域ごとのコンプレッサーとリミッターはオフにできます。

### DAB+ 音声スーパーフレーム

`include/synwave/dabplus_superframe.hpp` は 120 ms 分の音声のアクセスユニットを ETSI TS 102 563 のスーパーフレームに収めます。ヘッダー（音声パラメーター、アクセスユニットの位置、Fire 符号）、CRC 付きの各アクセスユニット、仮想インターリーブを用いる Reed-Solomon RS(120, 110) の検査バイト（サブチャンネルの 8 kbit/s ごとに 120 バイト）で構成します。アクセスユニットの合計は `au_payload_bytes()` と一致する必要があるため、コーデックプラグインがそれに合わせて大きさを決めます。`read_super_frame` は検査と展開を行いますが、誤り訂正はしません。組み立て側はアクセスユニットをそのまま受け取るので、番組付随データはあらかじめ含めておく必要があります。このリポジトリの AAC エンコーダーを使った場合は、CI でソフトウェア受信機 dablin が復号しています。無線の受信機では試していません。

### 番組付随データ：ダイナミックラベルと DL Plus

`include/synwave/dab_pad.hpp` は音声とともに文字を送ります。ETSI EN 300 401（7.4 節）のダイナミックラベルと、ETSI TS 102 980 の DL Plus タグコマンドです。

- `Inserter::set_message` は最大 128 バイトのラベル（UTF-8、または 1 文字 1 バイトの EBU Latin 文字集合）と最大 4 つの DL Plus タグを受け取ります。`next_pad_field` は次の音声フレームまたはアクセスユニットの X-PAD と F-PAD のバイトを返し、ラベルが変わるまで繰り返します。`clear_display` は受信機に表示の消去を求めます。
- ラベルは CRC 付きの 16 バイトのセグメントで送り、ラベル全体を送ってから DL Plus コマンドを送ります。トグルビットとリンクビットは変更に追随します。短い X-PAD と可変長 X-PAD に対応し、1 フィールドにつきデータサブフィールドは 1 つです。
- `data_stream_element` は PAD フィールドを DAB+ アクセスユニットの最初の要素として包みます（ETSI TS 102 563 の 5.4 節）。コーデックプラグインはその分の空きを残す必要があり、あるアクセスユニットの PAD は次のアクセスユニットの音声に対応します。
- 設定とラベルはテキストから読み込みます（`docs/examples/pad.conf` を参照）。

未対応：1 フィールドあたり複数のデータサブフィールド、FIC でのアプリケーションの通知（これは多重化器の担当）。ラベルは CI で SYNWAVE-TOOLS のソフトウェア受信機により読み返しています。無線の受信機では試していません。

### 音声入力、EDI、番組データ

`include/synwave/stream_input.hpp` はサービスに音声を供給します。繰り返し再生するファイル、TCP の非圧縮 PCM、L16 または L24 の RTP、SDP ファイルで記述した AES67、ALSA 経由のサウンドカード（USB を含む）、Icecast 風の HTTP ストリーム、利用者のプログラムに対応します。独自のクロックを持つ入力はサービスのクロックへリサンプリングし、VU メーター（ピーク、RMS、ピークホールド、クリップ）と無音を報告します。圧縮音声のデコーダーは含みません。多重化装置へは TCP または UDP の EDI で送り、必要に応じて PFT と Reed-Solomon を付けます。ダイナミックラベルは曲名と局のメッセージを交互に表示でき、スライドは監視フォルダーから読み込みます。詳細は `docs/RUNNING.md` を参照してください。 GStreamer のパイプライン（`gst:`）、VLC が再生できるもの（`vlc:`）、JACK クライアント（`jack:`）も、それぞれのプロジェクトのプログラムを介して入力できます。いずれも同梱もリンクもしていません。

### チャンネルモード：対応表

| モード | AAC LC / HE-AAC（DAB+） | HE-AAC v2（DAB+） | Layer II（DAB） |
|---|---|---|---|
| `mono` | 対応 | 非対応 | 対応 |
| `stereo` | 対応 | 非対応 | 対応 |
| `joint_stereo` | 対応 | 非対応 | 対応 |
| `dual_mono` | 非対応 | 非対応 | 対応 |
| `parametric_stereo` | 非対応 | 対応 | 非対応 |

モードは `channel_mode` で選びます（初期値 `auto`）。符号化できない組み合わせは理由を示して拒否します。DAB+ は毎秒 48000 または 32000 サンプル、Layer II は 48000 または 24000 です。3～8 チャンネルの入力はステレオにダウンミックスできます（初期状態はオフ）。MPEG Surround は実装していません。`docs/SUPPORT_MATRIX.md` に全ビットレートを載せ、それぞれ他者のデコーダーで復号して確認しています。

## 🔧 現時点の内容

- 音声入力：インターリーブ PCM（16 ビット、24 ビット、32 ビット浮動小数点、1～8 チャンネル）を浮動小数点に変換します。受け付けるサンプルレートは設定テキストから読み込みます。
- FM 経路：50 us（既定）または 75 us のプリエンファシス、またはなし。96 kHz 以上で動作し、それ以外のレートの音声は先にリサンプリングが必要です。
- DAB+：アンサンブル、サービス、コンポーネント、ダイナミックラベルのデータモデルと、検証およびテキスト読み込み、符号化済みアクセスユニットの音声スーパーフレームへの収納、番組付随データとしての DL Plus タグ付きダイナミックラベル。音声の符号化は AAC LC、HE-AAC、HE-AAC v2 と、従来の DAB 向けの MPEG Layer II です。パラメトリックステレオはありません。
- FM 用マルチバンド音声プロセッサ（入力 48 kHz、出力 192 kHz）。ライブラリで、合成信号で試しています。
- 独自の AAC LC エンコーダーが DAB+ 用に音声を符号化します（サービスでは `source = aac`、48 kHz）。AAC LC はステレオで約 96 kbit/s 以上、HE-AAC（SBR、初期状態はオフ、48 kbit/s 以下では常に使用）は約 32～80 kbit/s、HE-AAC v2（パラメトリックステレオ、初期状態はオフ）は約 24～48 kbit/s を想定しています。確認はソフトウェアデコーダーで行ったもので、試聴や受信機では行っていません。
- サービスが両方の系統を動かします。無音、または利用者が選んだ外部エンコーダーの DAB+ スーパーフレームに、ダイナミックラベルとスライドショーを付けて、ファイルまたは TCP 上の EDI に出力します。
- `synwave-dabframes` は、アクセスユニットのファイルを中身を解釈しないバイト列として SYNWAVE-MUX 向けの DAB+ スーパーフレームに詰め、検査します。従来の DAB 音声（MPEG Layer II）のフレーム層もあります。どちらも音声の符号化はしません。そのスーパーフレームにダイナミックラベルと MOT スライドショーを入れることもできます（受信機では未確認）。

設定はすべて設定テキストから読み込みます（`docs/examples/` を参照）。すべてホスト上の合成データで動作し、SYNWAVE のハードウェア上ではまだ何も動かしていません。
- ライブ入力（ALSA と USB のサウンドカード、AES67、RTP）はクロックのずれを補正し、レベルと無音を検出します。EDI は TCP と UDP で出力します。CI でループバック経由の他のプログラムにより確認したもので、実機では未確認です。
- AAC LC と HE-AAC は既定で 2 つ目の心理音響モデルを使います（`psy_model = improved`。`classic` は最初のモデル）。最初のモデルより原音に近づきますが、参照エンコーダーにはまだ及びません。

## 📊 プロジェクトの状況

| 項目 | 状態 |
|---|---|
| 構成、テスト、CI | 🟡 |
| 機能 | 🟡 |
| 実機での検証 | 🔴 |

🟡 着手済み、💡 予定、🔴 未実施。

## 📂 リポジトリ構成

```text
SYNWAVE-ENCODER/
├── .github/
│       # ワークフローとテンプレート
├── docs/
│       # ドキュメントと図の元データ
├── images/
│       # バナー、アイコン、図
├── include/
│       # 公開ヘッダー
├── tests/
│       # テスト
├── tools/
│       # ツールと検証スクリプト
├── README.md, README_deu.md, README_fra.md, README_ita.md
│   README_jpn.md, README_por.md, README_spa.md, README_zho.md
│       # この文書の 8 言語版
├── CODE_OF_CONDUCT.md, CONTRIBUTING.md, SECURITY.md
│   SUPPORT.md
│       # 貢献、行動規範、セキュリティ、サポート
├── .gitattributes, .gitignore
│       # Git の設定
├── CMakeLists.txt
│       # ビルド設定
├── build-test.bat, build-test.sh, build.bat, build.sh
│   test.bat, test.sh
│       # ビルド・テスト・実行用スクリプト
├── CHANGELOG.md
│       # 変更履歴
├── LICENSE
│       # ライセンス本文
└── synwave.project.json
        # プロジェクトマニフェスト
```

<p align="center">
  <img src="images/repository-structure.svg" alt="リポジトリ構成" width="100%">
</p>

## 🚀 はじめに

リポジトリを検査してから、ビルドとテストを行います。ビルドは GitHub Actions でも実行されます。

```bash
python tools/synwave_ci_validate.py
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
```

## 🛡️ 安全

既定では何も送信しません。アームは設定とは別の操作で、独立したハードウェアの RF 禁止が最終決定権を持ちます。古い値や欠けた値は不明であり、正常とは扱いません。多くの国で送信には免許が必要です。

## 🔗 関連リポジトリ

**SYNWAVE** は独立したリポジトリで構成されています。それぞれに固有のバージョン、テスト、README があります。全体は次のとおりです。

* **[SYNWAVE-CORE](https://github.com/JuanenRac/SYNWAVE-CORE)** - SYNWAVE の共通モデル。他のリポジトリが土台にする契約と定義です。
* **[SYNWAVE-DOCS](https://github.com/JuanenRac/SYNWAVE-DOCS)** - SYNWAVE の公開ドキュメントと、ブランド画像と全リポジトリの README を生成するツールです。
* **[SYNWAVE-SERVER](https://github.com/JuanenRac/SYNWAVE-SERVER)** - SYNWAVE のサーバー。API、状態、オーケストレーションについてクライアントが接続する唯一の窓口です。
* **[SYNWAVE-STUDIO](https://github.com/JuanenRac/SYNWAVE-STUDIO)** - コンピューターから SYNWAVE を設定・操作する Web アプリケーションです。
* **[SYNWAVE-HMI](https://github.com/JuanenRac/SYNWAVE-HMI)** - ESP32-P4 タッチディスプレイ上の、装置のローカル操作卓です。
* **[SYNWAVE-HMI-NETWORK](https://github.com/JuanenRac/SYNWAVE-HMI-NETWORK)** - 作業台や壁に置く独立型の操作パネルです。10.1 インチの ESP32-P4 タッチスクリーンが単独で動作し、Ethernet または Wi-Fi でサーバーに接続します。
* **[SYNWAVE-ANDROID](https://github.com/JuanenRac/SYNWAVE-ANDROID)** - スマートフォンやタブレットから SYNWAVE を監視・操作する Android アプリです。
* **[SYNWAVE-IOS](https://github.com/JuanenRac/SYNWAVE-IOS)** - SYNWAVE を監視・操作する iPhone アプリです。Android 版を移植したものです。
* **[SYNWAVE-WATCH-ANDROID](https://github.com/JuanenRac/SYNWAVE-WATCH-ANDROID)** - 手首でアラートと簡単な状態を確認する Wear OS アプリです。
* **[SYNWAVE-MEDIA](https://github.com/JuanenRac/SYNWAVE-MEDIA)** - メディアの取り込み。符号化の前段となる入力、バッファ、リサンプリング、メタデータを担当します。
* **SYNWAVE-ENCODER** (このリポジトリ) - プロジェクトで独自開発する SYNWAVE の符号化エンジンです。
* **[SYNWAVE-MUX](https://github.com/JuanenRac/SYNWAVE-MUX)** - 放送方式ごとの多重化を担当します。対象は FM と DAB です。
* **[SYNWAVE-BROADCAST](https://github.com/JuanenRac/SYNWAVE-BROADCAST)** - 放送サービスの編成と調整。プロファイル、継続性、切り替えを扱います。
* **[SYNWAVE-CONTROL](https://github.com/JuanenRac/SYNWAVE-CONTROL)** - サービスとハードウェアの境界。抽象化、ドライバー、監視を担当します。
* **[SYNWAVE-FPGA](https://github.com/JuanenRac/SYNWAVE-FPGA)** - FPGA 設計。信号経路のリアルタイム部分とハードウェア保護を担当します。
* **[SYNWAVE-RF](https://github.com/JuanenRac/SYNWAVE-RF)** - RF 制御。プロファイル、送信許可、校正データ、テレメトリを扱います。
* **[SYNWAVE-RF-ANALYZER](https://github.com/JuanenRac/SYNWAVE-RF-ANALYZER)** - 出力信号から結合して取り出したサンプルの取得と測定を担当します。
* **[SYNWAVE-HARDWARE](https://github.com/JuanenRac/SYNWAVE-HARDWARE)** - キャリア基板の設計ファイル。変換器、クロック、小信号 RF、インターロックを含みます。
* **[SYNWAVE-PA](https://github.com/JuanenRac/SYNWAVE-PA)** - FM と DAB を分けた電力増幅段と、そのフィルター・冷却の設計です。
* **[SYNWAVE-POWER](https://github.com/JuanenRac/SYNWAVE-POWER)** - 電源、直流配電、保護、電源投入順序の設計です。
* **[SYNWAVE-FIRMWARE](https://github.com/JuanenRac/SYNWAVE-FIRMWARE)** - モジュール内のコントローラー用ファームウェアです。増幅段、電源、補助監視を対象とします。
* **[SYNWAVE-OS](https://github.com/JuanenRac/SYNWAVE-OS)** - 演算モジュール用の Linux イメージ。サービス、更新、復旧を含みます。
* **[SYNWAVE-INFRA](https://github.com/JuanenRac/SYNWAVE-INFRA)** - 配布まわり。パッケージ化、署名、構成部品一覧、展開、切り戻しを担当します。
* **[SYNWAVE-TOOLS](https://github.com/JuanenRac/SYNWAVE-TOOLS)** - 開発ツール。検証、診断、ログ解析、実験室向けの補助を提供します。
* **[SYNWAVE-TEST](https://github.com/JuanenRac/SYNWAVE-TEST)** - エコシステム全体向けのシミュレーター、適合性テストベクトル、試験ベンチです。
* **[SYNWAVE-SDK](https://github.com/JuanenRac/SYNWAVE-SDK)** - SYNWAVE の公開 API を使うプログラム向けのクライアントライブラリです。
* **[SYNWAVE-UPDATER](https://github.com/JuanenRac/SYNWAVE-UPDATER)** - コンピューター上の SYNWAVE リポジトリを、コマンドラインまたは 8 言語のウィンドウから、1 プロジェクトずつ検出・インストール・更新します。

## 👤 作者

**JuanenRac (Electro Hobby 3D)** · electrohobby3d@gmail.com

## 📄 ライセンス

詳細は [LICENSE](LICENSE) (GPL-3.0-or-later).
