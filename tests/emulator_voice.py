"""Host-only Android EmulatorController test. The app receives ordinary AAudio PCM."""
import hashlib
import math
import os
from pathlib import Path
import re
import struct
import subprocess
import time

import grpc
from PIL import Image

PACKAGE = "org.isomorphismes.fouriersound.voice"
SOURCE = os.environ["VOICE_SOURCE"]
VERSION = int(os.environ["VOICE_VERSION"])
ADB = [os.environ["ANDROID_HOME"] + "/platform-tools/adb", "-s", "emulator-5554"]
OUT = Path("observed")
OUT.mkdir(exist_ok=True)


def adb(*args):
    return subprocess.check_output([*ADB, *args], timeout=30).decode().strip()


def log():
    return adb("logcat", "-d", "-v", "threadtime", "FourierVoice:I",
               "FourierVoiceGPU:I", "FourierMic:I", "AndroidRuntime:E", "*:S")


def packet(bin_number):
    # EmulatorController.injectAudio, 48 kHz mono signed little-endian PCM.
    # One packet is exactly 1024 samples. AudioFormat fields 1,3,4 set
    # rate, signed16 and real-time mode. AudioPacket fields 1 and 3
    # carry that format and a length-delimited 2048-byte block.
    samples = (round(12000 * math.sin(math.tau * bin_number * n / 1024))
               for n in range(1024))
    return bytes.fromhex("0a 08 08 80 f7 02 18 01 20 01 1a 80 10") + struct.pack("<1024h", *samples)


def photograph(name):
    png = OUT / (name + ".png")
    png.write_bytes(subprocess.check_output([*ADB, "exec-out", "screencap", "-p"], timeout=20))
    frame = Image.open(png).convert("RGB")
    w, h = frame.size
    # Sample the centers of the 23 expected columns, away from blended edges.
    # Measure the length of each green column without assuming an inset height.
    heights = []
    for k in range(23):
        x = int(w * (3.5 + 4*k) / 96)
        height = 0
        for y in range(int(0.68*h), h):
            r, g, b = frame.getpixel((x, y))
            if abs(r-168) < 6 and abs(g-213) < 6 and abs(b-186) < 6:
                height += 1
        heights.append(height)
    print(name, w, h, "meter heights", heights, flush=True)
    return heights


def trial(variant):
    stem = Path("candidate") / f"fourier-voice-{variant}-x86_64-v{VERSION}"
    apk = stem.with_suffix(".apk")
    receipt = dict(row.split("\t", 1) for row in stem.with_suffix(".receipt.tsv").read_text().splitlines())
    digest = hashlib.sha256(apk.read_bytes()).hexdigest()
    assert receipt["source_commit"] == SOURCE and receipt["apk_sha256"] == digest
    assert receipt["abi"] == "x86_64" and receipt["package"] == PACKAGE
    assert int(receipt["version_code"]) == VERSION
    cert = subprocess.check_output([os.environ["ANDROID_HOME"]+"/build-tools/36.0.0/apksigner",
                                    "verify", "--print-certs", str(apk)], text=True)
    assert "de9b1d47c5a65e6d46a204b79dd9ee566b9d3c9832ba81ebc4213d3392e92ff9" in cert
    print("APK", variant, SOURCE, digest, flush=True)
    assert "Success" in adb("install", "-r", "-g", str(apk))
    installed = adb("shell", "pm", "path", PACKAGE).removeprefix("package:")
    assert adb("shell", "sha256sum", installed).split()[0] == digest
    adb("logcat", "-c")
    activity = PACKAGE + "/android.app.NativeActivity"
    print(adb("shell", "am", "start", "-W", "-n", activity), flush=True)
    time.sleep(3)
    print(log()[-1600:], flush=True)
    assert "VOICE_STARTED" in log()
    if variant == "gpu":
        assert "GPU_READY" in log()

    # Keep sending during screenshots. Switch the signal without restarting
    # the stream, as reconnecting would introduce spurious discontinuities.
    tones = {k: packet(k) for k in (0, 4, 12)}
    tone = 0
    def blocks():
        while tone is not None:
            yield tones[tone]
            time.sleep(1024/48000)

    with grpc.insecure_channel("127.0.0.1:8554") as channel:
        grpc.channel_ready_future(channel).result(timeout=10)
        microphone = channel.stream_unary("/android.emulation.control.EmulatorController/injectAudio")
        injection = microphone.future(blocks(), timeout=50)
        images, levels, peaks = [], [], []
        for label, tone in (("quiet", 0), ("low", 4), ("high", 12), ("rest", 0)):
            time.sleep(1)
            if injection.done():
                injection.result()
                raise RuntimeError("Injection stopped before screenshot")
            before = len(log().splitlines())
            time.sleep(2)
            images.append(photograph(variant + "-" + label))
            records = "\n".join(log().splitlines()[before:])
            rms = [float(x) for x in re.findall(r"input_rms=([0-9.eE+-]+)", records)]
            peaks.append([int(k) for k in re.findall(r"p1=(\d+):", records)])
            levels.append(max(rms, default=-1))
            print(label, "frames", records.count("VOICE_FRAME"), "maximum RMS", levels[-1],
                  "strongest bins", peaks[-1], flush=True)
        tone = None
        injection.result(timeout=8)
    assert 0 <= levels[0] < 0.01 and 0 <= levels[3] < 0.01, levels
    assert min(levels[1:3]) > 0.05, levels
    if variant == "cpu":
        assert 4 in peaks[1] and 12 in peaks[2], peaks
    if VERSION >= 9:
        for image, expected in zip(images, (0, 4, 12, 0)):
            if expected:
                assert max(image) >= 20 and image.index(max(image))+1 == expected, image
            else:
                assert max(image) < 10, image
    adb("shell", "input", "keyevent", "KEYCODE_HOME")
    time.sleep(2)
    assert "VOICE_MIC_CLOSE stop=audio ready close=audio ready" in log()
    adb("shell", "am", "start", "-W", "-n", activity)
    time.sleep(3)
    assert log().count("VOICE_STARTED") >= 2 and "VOICE_FRAME" in log().rsplit("VOICE_STARTED", 1)[1]
    assert "_ERROR" not in log()
    print("EMULATOR_TESTED", variant, "signal, quiet recovery, pause and reacquisition", flush=True)


assert adb("shell", "getprop", "ro.kernel.qemu") == "1"
assert adb("shell", "getprop", "ro.product.cpu.abi") == "x86_64"
print(adb("shell", "getprop", "ro.build.fingerprint"), flush=True)
failed = []
for variant in ("cpu", "gpu"):
    try:
        trial(variant)
    except Exception:
        import traceback
        traceback.print_exc()
        failed.append(variant)
    finally:
        (OUT / (variant+".log")).write_text(log())
        adb("shell", "am", "force-stop", PACKAGE)
assert not failed, failed
