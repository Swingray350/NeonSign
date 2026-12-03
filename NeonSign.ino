#include <Arduino.h>
#include <ESP_I2S.h>
#include "sound_data.h"

// =========================================================
// 1. ピン配置定義
// =========================================================
// LED種別（将来の演出分岐や識別用）
enum LedType {
  LED_FILAMENT, // フレキシブルLEDフィラメント
  LED_NORMAL    // 通常の砲弾LED
};

// LEDピン設定
struct LedConfig {
  uint8_t pin;
  LedType type;
};

// LED出力ピン一覧（行の追加・削除で任意の本数/個数に変更可能）
// ※ESP32-C6のLEDC(PWM)上限により、独立制御は合計6系統までを前提とする
const LedConfig LED_CONFIGS[] = {
  { D0, LED_FILAMENT }, // 左MOSFET (GPIO0)
  { D2, LED_FILAMENT }, // 中MOSFET (GPIO2)
  { D4, LED_FILAMENT }, // 右MOSFET (GPIO22)
  { D5, LED_NORMAL   }, // 通常LED  (GPIO23)
};

// 定義されたLEDの合計数（配列サイズから自動計算）
constexpr size_t LED_COUNT = sizeof(LED_CONFIGS) / sizeof(LED_CONFIGS[0]);

// MAX98357A I2Sピン
const int8_t PIN_I2S_LRC  = D9;    // E13 (WS / LRCLK : GPIO20)
const int8_t PIN_I2S_BCLK = D8;    // E14 (BCLK / SCK : GPIO19)
const int8_t PIN_I2S_DIN  = D7;    // E15 (DIN / DOUT : GPIO17)

// =========================================================
// 2. 音量・PWM・演出パラメータ設定（調整可能）
// =========================================================
const uint32_t SAMPLE_RATE     = 16000; // 音源のサンプリングレート (16kHz)
const float    VOLUME_BUZZ     = 0.35f; // 常時鳴る「ジジジ」の音量 (0.0 〜 1.0)
const float    VOLUME_SPARK    = 0.90f; // 「パチッ」の最大音量 (0.0 〜 1.0)

const uint32_t PWM_FREQ        = 20000; // 20kHz（可聴域外にしてスピーカーへの干渉を防止）
const uint8_t  PWM_RESOLUTION  = 8;     // 8bit (0 〜 255)

// =========================================================
// 3. データ型・構造体の定義（Arduino IDEの自動宣言エラー防止のため関数より前に配置）
// =========================================================
struct SparkVoice {
  volatile bool     active;
  volatile uint32_t pos;
  volatile float    gain;
};

enum NeonState {
  STATE_STABLE,   // 安定点灯（微かなゆらぎ）
  STATE_FLICKER,  // ジジジ…と不安定に明滅
  STATE_SURGE,    // パチッ！と瞬断・スパーク（効果音連動）
  STATE_DROPOUT   // 一時的な失火（消灯・微光）
};

struct NeonChannel {
  uint8_t   pin;
  LedType   type;
  NeonState state;
  uint32_t  stateEndTime;   // 現在のモードが終わる時刻(ms)
  uint32_t  nextStepTime;   // 次の輝度更新時刻(ms)
  uint8_t   currentDuty;
  uint8_t   surgeStep;
};

// 関数のプロトタイプ宣言（明示）
void triggerSparkSound(float intensity = 1.0f);
void updateNeonChannel(NeonChannel &ch, uint32_t now);

// =========================================================
// 4. オーディオミキサー処理（常時ループ＋4重スパーク合成）
// =========================================================
I2SClass i2s;

constexpr int MAX_SPARK_VOICES = 4;
SparkVoice sparkVoices[MAX_SPARK_VOICES];
uint32_t buzzPos = 0;

// LED側から「パチッ」を発火させる関数
void triggerSparkSound(float intensity) {
  for (int i = 0; i < MAX_SPARK_VOICES; i++) {
    if (!sparkVoices[i].active) {
      sparkVoices[i].pos    = 0;
      sparkVoices[i].gain   = VOLUME_SPARK * intensity;
      sparkVoices[i].active = true;
      return;
    }
  }
  // 全ボイス使用中の場合は0番を上書きして発火
  sparkVoices[0].pos    = 0;
  sparkVoices[0].gain   = VOLUME_SPARK * intensity;
  sparkVoices[0].active = true;
}

// オーディオ合成・出力タスク（バックグラウンドで常時実行）
void audioTask(void *pvParameters) {
  constexpr size_t DMA_BUF_SAMPLES = 128; // 1回あたり8ms分のバッファ
  int16_t mixBuffer[DMA_BUF_SAMPLES];

  while (true) {
    for (size_t i = 0; i < DMA_BUF_SAMPLES; i++) {
      // ① 常時鳴らす「ジジジ」音の取得（無限ループ）
      int32_t mixedSample = 0;
      if (BUZZ_SAMPLES_COUNT > 0) {
        mixedSample += (int32_t)(buzz_samples[buzzPos] * VOLUME_BUZZ);
        buzzPos++;
        if (buzzPos >= BUZZ_SAMPLES_COUNT) {
          buzzPos = 0;
        }
      }

      // ② 各LEDのチラつきで発火した「パチッ」音の加算合成
      for (int v = 0; v < MAX_SPARK_VOICES; v++) {
        if (sparkVoices[v].active) {
          uint32_t p = sparkVoices[v].pos;
          if (p < SPARK_SAMPLES_COUNT) {
            mixedSample += (int32_t)(spark_samples[p] * sparkVoices[v].gain);
            sparkVoices[v].pos = p + 1;
          } else {
            sparkVoices[v].active = false;
          }
        }
      }

      // ③ 音割れ防止のクリッピング処理（16bit範囲内に収める）
      if (mixedSample > 32767)  mixedSample = 32767;
      if (mixedSample < -32768) mixedSample = -32768;

      mixBuffer[i] = (int16_t)mixedSample;
    }

    // I2S DMAバッファへ書き込み
    i2s.write((const uint8_t *)mixBuffer, sizeof(mixBuffer));
  }
}

// =========================================================
// 5. LED独立ネオンチラつき制御（ステートマシン）
// =========================================================
// ピン設定配列の数に応じて初期化するためsetup()で各要素を設定する
NeonChannel channels[LED_COUNT];

void updateNeonChannel(NeonChannel &ch, uint32_t now) {
  // 状態遷移のタイミング判定
  if (now >= ch.stateEndTime && ch.state != STATE_SURGE) {
    uint32_t r = random(100);

    if (ch.state == STATE_STABLE) {
      // 安定状態から「不安定チラつき(65%)」または「突発スパーク(35%)」へ遷移
      if (r < 65) {
        ch.state = STATE_FLICKER;
        ch.stateEndTime = now + random(250, 1200);
      } else {
        ch.state = STATE_SURGE;
        ch.surgeStep = 0;
      }
    } else if (ch.state == STATE_FLICKER) {
      // チラつき状態から「安定復帰(50%)」「スパーク(35%)」「一時失火(15%)」へ遷移
      if (r < 50) {
        ch.state = STATE_STABLE;
        ch.stateEndTime = now + random(1500, 5000);
      } else if (r < 85) {
        ch.state = STATE_SURGE;
        ch.surgeStep = 0;
      } else {
        ch.state = STATE_DROPOUT;
        ch.stateEndTime = now + random(150, 800);
        triggerSparkSound(0.7f); // 失火する瞬間に小さく「パチッ」
      }
    } else if (ch.state == STATE_DROPOUT) {
      // 失火（消灯）からの復帰時は必ずスパーク（再点火の「パチッ」）を経由
      ch.state = STATE_SURGE;
      ch.surgeStep = 0;
    }
  }

  // 各状態ごとの細かい輝度（PWM）更新
  if (now >= ch.nextStepTime) {
    switch (ch.state) {
      case STATE_STABLE:
        // 安定点灯中もわずかに電圧が揺らいでいる質感を出す
        ch.currentDuty = random(235, 256);
        ch.nextStepTime = now + random(40, 100);
        break;

      case STATE_FLICKER:
        // 不規則な激しい明滅
        ch.currentDuty = random(25, 220);
        // まれに深く落ち込んだ瞬間に小さな「パチッ」を鳴らす
        if (ch.currentDuty < 45 && random(100) < 25) {
          triggerSparkSound(random(40, 80) / 100.0f);
        }
        ch.nextStepTime = now + random(15, 55);
        break;

      case STATE_SURGE:
        // 「パチッ！」という音と完全に同期した瞬断＆再点火アクション
        if (ch.surgeStep == 0) {
          triggerSparkSound(random(80, 101) / 100.0f); // 強い「パチッ」を発火
          ch.currentDuty = 0;                          // 一瞬完全に消える
          ch.nextStepTime = now + random(25, 65);
          ch.surgeStep = 1;
        } else if (ch.surgeStep == 1) {
          ch.currentDuty = 255;                        // バチッと最大輝度で閃く
          ch.nextStepTime = now + random(30, 80);
          ch.surgeStep = 2;
        } else {
          // スパーク終了後、安定点灯または余韻チラつきへ移行
          if (random(100) < 70) {
            ch.state = STATE_STABLE;
            ch.stateEndTime = now + random(1500, 6000);
          } else {
            ch.state = STATE_FLICKER;
            ch.stateEndTime = now + random(200, 700);
          }
        }
        break;

      case STATE_DROPOUT:
        // 放電が途切れている状態（完全消灯またはごく僅かな種火）
        ch.currentDuty = (random(100) < 80) ? 0 : random(5, 20);
        ch.nextStepTime = now + random(50, 150);
        break;
    }

    ledcWrite(ch.pin, ch.currentDuty);
  }
}

// =========================================================
// 6. 初期化とメインループ
// =========================================================
void setup() {
  Serial.begin(115200);
  randomSeed(esp_random()); // ESP32内蔵のハードウェア乱数生成器を使用

  // 各LEDピンをPWM初期化（最初からバラバラに動くよう初期タイマーをずらす）
  uint32_t now = millis();
  for (size_t i = 0; i < LED_COUNT; i++) {
    channels[i].pin          = LED_CONFIGS[i].pin;
    channels[i].type         = LED_CONFIGS[i].type;
    channels[i].state        = STATE_STABLE;
    channels[i].stateEndTime = now + random(500, 4000);
    channels[i].nextStepTime = 0;
    channels[i].currentDuty  = 255;
    channels[i].surgeStep    = 0;

    if (!ledcAttach(channels[i].pin, PWM_FREQ, PWM_RESOLUTION)) {
      Serial.printf("LEDC attach failed for pin %u\n", channels[i].pin);
    }
    ledcWrite(channels[i].pin, channels[i].currentDuty);
  }

  // I2Sオーディオの初期化
  i2s.setPins(PIN_I2S_BCLK, PIN_I2S_LRC, PIN_I2S_DIN);
  if (!i2s.begin(I2S_MODE_STD, SAMPLE_RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO, I2S_STD_SLOT_BOTH)) {
    Serial.println("I2S initialization failed!");
  }

  // オーディオ出力専用タスクを起動
  xTaskCreate(audioTask, "AudioTask", 4096, NULL, 2, NULL);
}

void loop() {
  uint32_t now = millis();
  for (size_t i = 0; i < LED_COUNT; i++) {
    updateNeonChannel(channels[i], now);
  }
  delay(2); // タスク切り替え用の微小ウェイト
}
