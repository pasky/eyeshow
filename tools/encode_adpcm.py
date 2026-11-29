#!/usr/bin/env python3
"""
EyeShow IMA-ADPCM (.adp) audio encoder & demo Void SFX generator for Vel'Koz.

Usage:
  python3 tools/encode_adpcm.py <src_dir> <out_dir> [--rate 24000] [--gen-demo]

- Converts any .wav/.mp3/.m4a/.aiff/.flac/.ogg/.webm files in <src_dir> into
  normalized mono 4-bit block-framed IMA-ADPCM (.adp) files in <out_dir>.
- Naming convention recognized automatically by Vel'Koz firmware:
    boot.*      -> /boot.adp        (played once on power-on)
    surge_*.*   -> /surge_*.adp     (played on Disintegration Ray eye bursts)
    voice_*.*   -> /voice_*.adp     (or any other *.adp: random voice lines)
- If <src_dir> has no audio files (or --gen-demo is passed), synthesizes built-in
  Vel'Koz Void SFX (boot.adp, surge_beam.adp, voice_scan.adp) so you can test the
  speaker immediately.
"""

import argparse
import math
import os
import random
import shutil
import struct
import subprocess
import sys
import tempfile
import wave

IMA_INDEX_TABLE = [
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8,
]

IMA_STEP_TABLE = [
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
    19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
    130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
    337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
    5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
]

SUPPORTED_EXTS = {".wav", ".mp3", ".m4a", ".aiff", ".aif", ".flac", ".ogg", ".webm", ".opus"}


def encode_ima_adpcm_blocks(samples, sample_rate, block_align=256):
    """Encode signed 16-bit mono PCM list into VADP block-framed IMA-ADPCM bytes."""
    total_samples = len(samples)
    if total_samples == 0:
        return b""

    samples_per_block = (block_align - 4) * 2 + 1  # 505 for block_align=256
    out = bytearray()
    out.extend(struct.pack("<4sIIHH", b"VADP", sample_rate, total_samples, block_align, 0))

    step_idx = 0
    pos = 0
    while pos < total_samples:
        chunk = samples[pos : pos + samples_per_block]
        pos += len(chunk)

        pred = chunk[0]
        # Block header: int16 predictor, uint8 step_index, uint8 reserved
        block = bytearray(struct.pack("<hBB", pred, step_idx, 0))

        # Pad odd trailing sample count inside final block cleanly with last value
        rem = chunk[1:]
        if len(rem) % 2 == 1:
            rem.append(rem[-1] if rem else pred)

        for i in range(0, len(rem), 2):
            nibbles = []
            for s in (rem[i], rem[i + 1]):
                step = IMA_STEP_TABLE[step_idx]
                diff = s - pred
                sign = 0
                if diff < 0:
                    sign = 8
                    diff = -diff

                code = 0
                vpdiff = step >> 3
                if diff >= step:
                    code |= 4
                    diff -= step
                    vpdiff += step
                step >>= 1
                if diff >= step:
                    code |= 2
                    diff -= step
                    vpdiff += step
                step >>= 1
                if diff >= step:
                    code |= 1
                    vpdiff += step

                if sign:
                    pred -= vpdiff
                else:
                    pred += vpdiff
                if pred > 32767:
                    pred = 32767
                elif pred < -32768:
                    pred = -32768

                code |= sign
                step_idx += IMA_INDEX_TABLE[code]
                if step_idx < 0:
                    step_idx = 0
                elif step_idx > 88:
                    step_idx = 88

                nibbles.append(code)

            block.append((nibbles[0] & 0x0F) | ((nibbles[1] & 0x0F) << 4))

        # Pad final block to block_align if short
        if len(block) < block_align:
            block.extend(b"\x00" * (block_align - len(block)))
        out.extend(block)

    return bytes(out)


def normalize_pcm(samples, target_peak=29000):
    if not samples:
        return samples
    peak = max(abs(s) for s in samples)
    if peak < 100:
        return samples
    scale = target_peak / float(peak)
    return [max(-32768, min(32767, int(round(s * scale)))) for s in samples]


def decode_to_mono_pcm(src_path, target_rate):
    """Convert any supported audio file to mono 16-bit PCM using afconvert or ffmpeg."""
    with tempfile.NamedTemporaryFile(suffix=".wav", delete=False) as tf:
        tmp_wav = tf.name
    try:
        ext = os.path.splitext(src_path)[1].lower()
        used_ffmpeg = False
        if shutil.which("ffmpeg") and ext in {".ogg", ".webm", ".opus", ".flac", ".mp3", ".m4a"}:
            cmd = [
                "ffmpeg", "-y", "-loglevel", "error",
                "-i", src_path,
                "-ac", "1", "-ar", str(target_rate),
                "-c:a", "pcm_s16le", tmp_wav,
            ]
            subprocess.run(cmd, check=True)
            used_ffmpeg = True
        if not used_ffmpeg:
            if shutil.which("afconvert"):
                cmd = [
                    "afconvert", "-f", "WAVE", "-d", f"LEI16@{target_rate}",
                    "-c", "1", src_path, tmp_wav,
                ]
                subprocess.run(cmd, check=True)
            elif shutil.which("ffmpeg"):
                cmd = [
                    "ffmpeg", "-y", "-loglevel", "error",
                    "-i", src_path,
                    "-ac", "1", "-ar", str(target_rate),
                    "-c:a", "pcm_s16le", tmp_wav,
                ]
                subprocess.run(cmd, check=True)
            else:
                raise RuntimeError("Need macOS 'afconvert' or 'ffmpeg' to convert audio files")

        with wave.open(tmp_wav, "rb") as wf:
            n = wf.getnframes()
            raw = wf.readframes(n)
            samples = list(struct.unpack(f"<{n}h", raw))
        return normalize_pcm(samples)
    finally:
        if os.path.exists(tmp_wav):
            os.remove(tmp_wav)


def synth_boot_sfx(rate):
    """Deep ominous Void wake-up resonance + crystalline alien chime (~1.1s)."""
    dur = 1.15
    n = int(dur * rate)
    out = []
    phase1 = 0.0
    phase2 = 0.0
    for i in range(n):
        t = i / float(rate)
        env = min(1.0, t / 0.12) * math.exp(-max(0.0, t - 0.35) * 3.4)
        # Rising Void sub-bass + detuned alien fifths
        f1 = 110.0 + 75.0 * (1.0 - math.exp(-t * 3.5))
        f2 = f1 * 1.498 + 4.0 * math.sin(2.0 * math.pi * 6.5 * t)
        phase1 += 2.0 * math.pi * f1 / rate
        phase2 += 2.0 * math.pi * f2 / rate
        # Crystalline high harmonic shimmer
        shimmer = math.sin(2.0 * math.pi * (880.0 + 420.0 * t) * t) * math.exp(-max(0.0, t - 0.15) * 5.0)
        v = (0.50 * math.sin(phase1) + 0.35 * math.sin(phase2) + 0.22 * shimmer) * env
        out.append(int(max(-32767, min(32767, v * 28000))))
    return normalize_pcm(out, 27000)


def synth_surge_beam_sfx(rate):
    """Life Form Disintegration Ray: crystalline charge -> roaring Void laser -> cool (~1.75s)."""
    dur = 1.75
    n = int(dur * rate)
    rng = random.Random(42)
    out = []
    ph_main = 0.0
    ph_sub = 0.0
    ph_hi = 0.0
    lp = 0.0
    for i in range(n):
        t = i / float(rate)
        noise = rng.uniform(-1.0, 1.0)
        lp = lp * 0.82 + noise * 0.18

        if t < 0.28:
            # Phase 1: taut crystalline energy charge rising in pitch
            u = t / 0.28
            f_hi = 340.0 + 1350.0 * (u * u)
            f_sub = 95.0 + 90.0 * u
            env = u * u
            ph_hi += 2.0 * math.pi * f_hi / rate
            ph_sub += 2.0 * math.pi * f_sub / rate
            v = (0.55 * math.sin(ph_hi) + 0.35 * math.sin(ph_sub) + 0.18 * lp) * env * 0.85
        elif t < 0.78:
            # Phase 2: blazing Disintegration Ray harmonic roar + electric plasma crackle
            u = (t - 0.28) / 0.50
            env = min(1.0, u / 0.04) * (1.0 - 0.22 * u)
            f_sub = 135.0 - 25.0 * u + 12.0 * math.sin(2.0 * math.pi * 24.0 * t)
            f_main = 410.0 + 55.0 * math.sin(2.0 * math.pi * 19.0 * t)
            f_hi = 1480.0 - 380.0 * u
            ph_sub += 2.0 * math.pi * f_sub / rate
            ph_main += 2.0 * math.pi * f_main / rate
            ph_hi += 2.0 * math.pi * f_hi / rate
            # Soft-clipped plasma buzz + crystalline overtone + electric crackle
            buzz = math.tanh(2.4 * (math.sin(ph_sub) + 0.65 * math.sin(ph_main)))
            crackle = noise * (0.35 if abs(noise) > 0.78 else 0.10)
            v = (0.62 * buzz + 0.26 * math.sin(ph_hi) + 0.28 * lp + crackle) * env
        else:
            # Phase 3: resonant Void power-down sweep
            u = (t - 0.78) / (dur - 0.78)
            env = math.exp(-u * 3.8)
            f_sub = 110.0 * (1.0 - 0.45 * u)
            f_main = 380.0 * math.exp(-u * 1.4)
            ph_sub += 2.0 * math.pi * f_sub / rate
            ph_main += 2.0 * math.pi * f_main / rate
            v = (0.55 * math.sin(ph_sub) + 0.35 * math.sin(ph_main) + 0.22 * lp) * env

        out.append(int(max(-32767, min(32767, v * 29000))))
    return normalize_pcm(out, 29000)


def synth_voice_scan_sfx(rate):
    """Eerie analytical Void specimen-scan ping (~0.95s)."""
    dur = 0.95
    n = int(dur * rate)
    out = []
    ph1 = 0.0
    ph2 = 0.0
    for i in range(n):
        t = i / float(rate)
        # Double eerie harmonic alien sonar ping
        e1 = math.exp(-t * 6.5) * min(1.0, t / 0.015)
        e2 = (math.exp(-(t - 0.26) * 5.2) * min(1.0, (t - 0.26) / 0.015)) if t >= 0.26 else 0.0
        f1 = 520.0 + 180.0 * math.sin(2.0 * math.pi * 4.5 * t)
        f2 = 778.0 - 110.0 * t
        ph1 += 2.0 * math.pi * f1 / rate
        ph2 += 2.0 * math.pi * f2 / rate
        v = (0.55 * math.sin(ph1) + 0.45 * math.sin(ph2)) * (e1 * 0.75 + e2)
        out.append(int(max(-32767, min(32767, v * 28000))))
    return normalize_pcm(out, 27000)


def sanitize_name(stem):
    clean = "".join(c if (c.isalnum() or c in "_-") else "_" for c in stem).strip("_")
    if not clean:
        clean = "clip"
    return clean[:38]


def main():
    ap = argparse.ArgumentParser(description="Encode audio clips to Vel'Koz IMA-ADPCM (.adp)")
    ap.add_argument("src_dir", help="Input directory containing .wav/.mp3/.ogg/.m4a/.adp clips")
    ap.add_argument("out_dir", help="Output directory to pack into LittleFS image")
    ap.add_argument("--rate", type=int, default=24000, choices=[16000, 22050, 24000],
                    help="Target sample rate in Hz (default: 24000)")
    ap.add_argument("--gen-demo", action="store_true",
                    help="Also generate built-in demo Void SFX if not already present")
    args = ap.parse_args()

    os.makedirs(args.src_dir, exist_ok=True)
    if os.path.exists(args.out_dir):
        shutil.rmtree(args.out_dir)
    os.makedirs(args.out_dir, exist_ok=True)

    encoded_count = 0
    total_bytes = 0
    total_sec = 0.0

    for fname in sorted(os.listdir(args.src_dir)):
        if fname.startswith("."):
            continue
        src_path = os.path.join(args.src_dir, fname)
        if not os.path.isfile(src_path):
            continue
        stem, ext = os.path.splitext(fname)
        ext_l = ext.lower()
        out_name = sanitize_name(stem) + ".adp"
        out_path = os.path.join(args.out_dir, out_name)

        if ext_l == ".adp":
            shutil.copy2(src_path, out_path)
            sz = os.path.getsize(out_path)
            print(f"  [copy]   {fname} -> {out_name} ({sz/1024:.1f} KB)")
            encoded_count += 1
            total_bytes += sz
        elif ext_l in SUPPORTED_EXTS:
            pcm = decode_to_mono_pcm(src_path, args.rate)
            adp = encode_ima_adpcm_blocks(pcm, args.rate)
            with open(out_path, "wb") as f:
                f.write(adp)
            dur = len(pcm) / float(args.rate)
            print(f"  [encode] {fname} -> {out_name} ({dur:.2f}s, {len(adp)/1024:.1f} KB @ {args.rate} Hz)")
            encoded_count += 1
            total_bytes += len(adp)
            total_sec += dur

    # If user hasn't dropped clips yet (or --gen-demo requested), synthesize Void SFX so speaker works right away!
    if encoded_count == 0 or args.gen_demo:
        demos = [
            ("boot.adp", synth_boot_sfx(args.rate)),
            ("surge_beam.adp", synth_surge_beam_sfx(args.rate)),
            ("voice_scan.adp", synth_voice_scan_sfx(args.rate)),
        ]
        for out_name, pcm in demos:
            out_path = os.path.join(args.out_dir, out_name)
            if os.path.exists(out_path):
                continue
            adp = encode_ima_adpcm_blocks(pcm, args.rate)
            with open(out_path, "wb") as f:
                f.write(adp)
            dur = len(pcm) / float(args.rate)
            print(f"  [demo]   {out_name} ({dur:.2f}s, {len(adp)/1024:.1f} KB @ {args.rate} Hz)")
            encoded_count += 1
            total_bytes += len(adp)
            total_sec += dur

    print(f"Encoded {encoded_count} clip(s): {total_sec:.1f}s total, {total_bytes/1024:.1f} KB "
          f"(partition capacity: 13184 KB -> {100.0 * total_bytes / (0xCE0000):.1f}% used)")


if __name__ == "__main__":
    main()
