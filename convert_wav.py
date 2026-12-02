import wave
import struct

TARGET_RATE = 16000

def load_and_convert_wav(filename):
    with wave.open(filename, 'rb') as wf:
        channels = wf.getnchannels()
        sampwidth = wf.getsampwidth()
        framerate = wf.getframerate()
        nframes = wf.getnframes()
        raw_data = wf.readframes(nframes)

    # 16bit または 8bit PCMを -32768〜32767 のリストに変換
    samples = []
    if sampwidth == 2:
        fmt = f"<{nframes * channels}h"
        unpacked = struct.unpack(fmt, raw_data)
        for i in range(0, len(unpacked), channels):
            # ステレオの場合は左右平均をとってモノラル化
            mono = sum(unpacked[i:i+channels]) // channels
            samples.append(mono)
    elif sampwidth == 1:
        for i in range(0, len(raw_data), channels):
            mono = sum(raw_data[i:i+channels]) // channels
            samples.append((mono - 128) * 256)
    else:
        raise ValueError("8bit または 16bit の無圧縮WAVファイルを使用してください。")

    # サンプリングレートを 16000Hz にリサンプリング（線形補間）
    if framerate != TARGET_RATE:
        ratio = framerate / TARGET_RATE
        new_length = int(len(samples) / ratio)
        resampled = []
        for i in range(new_length):
            src_idx = i * ratio
            idx_int = int(src_idx)
            frac = src_idx - idx_int
            if idx_int + 1 < len(samples):
                val = int(samples[idx_int] * (1.0 - frac) + samples[idx_int + 1] * frac)
            else:
                val = samples[idx_int]
            resampled.append(max(-32768, min(32767, val)))
        samples = resampled

    return samples

def format_c_array(name, count_name, samples):
    lines = [f"const uint32_t {count_name} = {len(samples)};"]
    lines.append(f"const int16_t {name}[{len(samples)}] PROGMEM = {{")
    for i in range(0, len(samples), 12):
        chunk = ", ".join(str(s) for s in samples[i:i+12])
        lines.append(f"  {chunk},")
    lines.append("};\n")
    return "\n".join(lines)

if __name__ == "__main__":
    print("変換中...")
    buzz_samples = load_and_convert_wav("buzz.wav")
    spark_samples = load_and_convert_wav("spark.wav")

    with open("sound_data.h", "w", encoding="utf-8") as f:
        f.write("#pragma once\n#include <Arduino.h>\n\n")
        f.write("// 常時鳴らす「ジジジ」音\n")
        f.write(format_c_array("buzz_samples", "BUZZ_SAMPLES_COUNT", buzz_samples))
        f.write("\n// チラつきに合わせて鳴らす「パチッ」音\n")
        f.write(format_c_array("spark_samples", "SPARK_SAMPLES_COUNT", spark_samples))

    print(f"完了！ sound_data.h を生成しました。")
    print(f" - buzz.wav : {len(buzz_samples)} サンプル ({len(buzz_samples)/TARGET_RATE:.2f}秒)")
    print(f" - spark.wav: {len(spark_samples)} サンプル ({len(spark_samples)/TARGET_RATE:.2f}秒)")
