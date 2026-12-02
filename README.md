# ESP32-C6 ネオンサイン風 LED＆サウンドコントローラ

ESP32-C6 を使用してフレキシブルLEDフィラメントおよび砲弾LEDをネオンサイン風に不規則点滅させ、I2Sアンプ（MAX98357A）経由で「ジジジ…」という常時音と点滅に連動した「パチッ」というスパーク音をリアルタイム合成・再生する Arduino IDE 用スケッチです。

---

## ファイル構成

```text
.
├── neon_sign.ino    # ESP32-C6 用 Arduino メインスケッチ
├── convert_wav.py   # WAV ファイルを sound_data.h に変換する Python スクリプト
├── buzz.wav         # 音源1 各自用意
├── spark.wav        # 音源2 各自用意
└── sound_data.h     # convert_wav.py によって生成される音声データヘッダ
```

---

## 動作環境・想定ハードウェア

- **マイコン**: ESP32-C6（デフォルトのピン定義は Seeed Studio XIAO ESP32C6 の `D0`〜`D9` 表記を想定）
- **オーディオ**: MAX98357A（I2S モノラルアンプ）＋ スピーカー
- **LED**:
  - フレキシブルLEDフィラメント（MOSFET 等で駆動）
  - 通常の砲弾LED
- **ソフトウェア**:
  - Arduino IDE（ESP32 Arduino Core 3.x 系：`ESP_I2S.h` および `ledcAttach` API を使用）
  - Python 3（標準ライブラリ `wave`, `struct` のみ使用するため追加パッケージ不要）

---

## 使い方

### 1. 2種類の WAV ファイルを用意する

`convert_wav.py` と同じフォルダに、以下の名前で2種類の WAV ファイルを配置します。

| ファイル名 | 用途 |
| :--- | :--- |
| `buzz.wav` | 常時鳴っている「ジジジ…」という音（無限ループ再生） |
| `spark.wav` | ネオン点滅（スパーク・失火）時に鳴る「パチッ」という音 |

> [!NOTE]
> - **8bit または 16bit の無圧縮 PCM 形式**の WAV ファイルに対応しています。
> - ステレオ音源や 16kHz 以外のサンプリングレートでも、変換時に自動でモノラル化・16kHz へのリサンプリングが行われます。
> - 音声データは `sound_data.h` としてマイコンのフラッシュメモリ（`PROGMEM`）に埋め込まれるため、長すぎる音源はメモリを圧迫します。数秒程度の短めの音源をおすすめします。

---

### 2. `convert_wav.py` を実行する

ターミナル（またはコマンドプロンプト）で対象フォルダに移動し、以下のコマンドを実行します。

```bash
python convert_wav.py
```

成功すると、同じフォルダに `sound_data.h` が生成されます。

---

### 3. `neon_sign.ino` の値を任意で変更する

利用環境や好みに合わせて、`neon_sign.ino` 内の設定値を変更します。

#### ① LED のピン配置・本数 / 個数（`LED_CONFIGS[]`）

`LED_CONFIGS[]` 配列に行を追加・削除することで、フィラメント（`LED_FILAMENT`）と通常LED（`LED_NORMAL`）の本数・個数を任意に変更できます（合計数 `LED_COUNT` は自動計算されます）。

```cpp
// LED出力ピン一覧（行の追加・削除で任意の本数/個数に変更可能）
// ※ESP32-C6のLEDC(PWM)上限により、独立制御は合計6系統までを前提とする
const LedConfig LED_CONFIGS[] = {
  { D0, LED_FILAMENT }, // 左MOSFET (GPIO0)
  { D2, LED_FILAMENT }, // 中MOSFET (GPIO2)
  { D4, LED_FILAMENT }, // 右MOSFET (GPIO22)
  { D5, LED_NORMAL   }, // 通常LED  (GPIO23)
};
```

> [!IMPORTANT]
> ESP32-C6 のハードウェア PWM（LEDC）のチャンネル上限により、独立して点滅制御できる LED は**合計 6 系統まで**を前提としています。

#### ② MAX98357A（I2S オーディオ）のピン配置

配線に合わせてピン番号を変更できます。

| 定数名 | デフォルト値 | 接続先（MAX98357A） |
| :--- | :--- | :--- |
| `PIN_I2S_LRC` | `D9`（GPIO20） | LRC / WS / LRCLK |
| `PIN_I2S_BCLK` | `D8`（GPIO19） | BCLK / SCK |
| `PIN_I2S_DIN` | `D7`（GPIO17） | DIN |

#### ③ 音量・PWM・オーディオパラメータ

| 定数名 | デフォルト値 | 説明・調整の目安 |
| :--- | :--- | :--- |
| `SAMPLE_RATE` | `16000` | 音源のサンプリングレート（Hz）。変更する場合は `convert_wav.py` 内の `TARGET_RATE` も同じ値に変更してください。 |
| `VOLUME_BUZZ` | `0.35f` | 常時鳴る「ジジジ…」音の音量（`0.0f` 〜 `1.0f`）。 |
| `VOLUME_SPARK` | `0.90f` | 「パチッ」というスパーク音の最大音量（`0.0f` 〜 `1.0f`）。 |
| `PWM_FREQ` | `20000` | LED の PWM 周波数（Hz）。可聴域外（20kHz）に設定することでスピーカーへのノイズ干渉を防いでいます。 |
| `PWM_RESOLUTION` | `8` | PWM 分解能（bit、8bit の場合 `0` 〜 `255`）。変更する場合は `updateNeonChannel()` 内の輝度指定範囲も合わせて調整してください。 |
| `MAX_SPARK_VOICES` | `4` | 「パチッ」音の最大同時発音数。 |

#### ④ （任意）点滅演出のカスタマイズ

より細かく光り方を調整したい場合は、`neon_sign.ino` 内の `updateNeonChannel()` にある4つの状態ごとの遷移確率・継続時間・輝度範囲を変更できます。

- `STATE_STABLE`：安定点灯（微かな電圧のゆらぎ）
- `STATE_FLICKER`：不安定な激しい明滅
- `STATE_SURGE`：「パチッ！」という音と同期した瞬断＆再点火スパーク
- `STATE_DROPOUT`：一時的な失火（消灯・ごく僅かな種火）

---

### 4. Arduino IDE で書き込み

1. Arduino IDE で `neon_sign.ino` を開きます（同じフォルダ内の `sound_data.h` も自動で読み込まれます）。
2. ボードマネージャで ESP32 ボード（例：`XIAO_ESP32C6` など使用している ESP32-C6 ボード）を選択します。
3. コンパイルしてマイコンへ書き込みます。
