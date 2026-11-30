"""Builds build/beat-model/beat-this.onnx from CPJKU's Beat This! checkpoint and checks it.

    python tools/build-beat-model.py [--checkpoint FILE] [--variant final0|final0-int8|small0]
                                     [--out DIR] [--measure]

Install the pinned packages first (Python 3.12 or 3.13, Windows or Linux x64):
    pip install --require-hashes -r tools/beat-model-requirements.txt

The exported model takes `samples` (float32 [n], mono at 22.05 kHz) and returns the logits
`beat` and `downbeat` (float32 [n // 441 + 1], one frame per 441 samples, 50 frames a second).
The log mel spectrogram is part of the graph, so a caller needs no FFT of its own.

Without --checkpoint (or BIGTOP_BEAT_CHECKPOINT) the checkpoint is downloaded from CPJKU's host
into the output folder. Its SHA-256 is checked either way. The script ends by running the exported
model through ONNX Runtime on a generated 4-minute groove and exits 1 if the accuracy is too low.

Beat This! source: the beat-this 1.1.0 wheel pinned in the requirements file, built by CPJKU's
release workflow from git commit ad7974846029835307ba19a3d5cefbf40b243041 (tag v1.1.0).
`postp_minimal` below follows beat_this/model/postprocessor.py and the chunking follows
split_piece / aggregate_prediction in beat_this/inference.py of that commit.
"""
import argparse
import hashlib
import json
import os
import subprocess
import sys
import tempfile
import time
import urllib.request

import numpy as np

BEAT_THIS_COMMIT = "ad7974846029835307ba19a3d5cefbf40b243041"
CHECKPOINT_URL = "https://cloud.cp.jku.at/public.php/dav/files/7ik4RrBKTS273gp/{}.ckpt"
CHECKPOINTS = {
    "final0": "8c328b45f59d8dd3dff219253ff6a8d6482be57d0133a29140e2febbf8eb8331",
    "small0": "6074be2c4d490c5f6101fcc374a1ec72ae93456e23bb6019783b849f5dc7d47b",
}
# variant -> (checkpoint, int8 weights)
VARIANTS = {"final0": ("final0", False), "final0-int8": ("final0", True), "small0": ("small0", False)}
DEFAULT_VARIANT = "final0-int8"  # smallest variant that passes the accuracy check

SR = 22050          # model sample rate
HOP = 441           # samples per frame
FPS = SR / HOP      # 50 frames a second
CHUNK = 1500        # frames per model run, as the model was trained
BORDER = 6          # frames dropped at each chunk edge

# Accuracy thresholds on the generated groove: share of true beats found within 20 ms and share of
# found beats that are true. Downbeats in the 4/4 sections may be at most 2 points worse than final0
# (its numbers measured with this script, which the generated groove makes repeatable).
MIN_BEATS = 0.98
FINAL0_DOWNBEATS_44 = (0.976, 0.953)  # found, true
MAX_DOWNBEAT_LOSS = 0.02

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def sha256(path):
    """SHA-256 of a file as hex."""
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def get_checkpoint(name, given, out_dir):
    """Path of the checkpoint, downloaded if none is given; exits if its SHA-256 is wrong."""
    path = given or os.path.join(out_dir, f"beat_this-{name}.ckpt")
    if not given and not os.path.exists(path):
        url = CHECKPOINT_URL.format(name)
        print(f"downloading {url}")
        part = path + ".part"
        urllib.request.urlretrieve(url, part)
        os.replace(part, path)
    digest = sha256(path)
    if digest != CHECKPOINTS[name]:
        sys.exit(f"error: {path} has SHA-256 {digest}, expected {CHECKPOINTS[name]} for {name}")
    return path


# ---------------------------------------------------------------- generated groove and scoring

def groove(sr=44100):
    """4 minutes of drums and chord pad at sr: 2:00 of 4/4 at 120 BPM, 1:00 of 3/4 at 120 BPM,
    1:00 of 4/4 at 96 BPM, fixed seed. Returns samples, true beat times and true downbeat times."""
    rng = np.random.default_rng(1)
    beats, downs, meters = [], [], []
    t = 0.5
    for dur, bpm, meter in [(120, 120, 4), (60, 120, 3), (60, 96, 4)]:
        end, k = t + dur, 0
        while t < end - 1e-9:
            beats.append(t)
            meters.append((k % meter, meter, 60.0 / bpm))
            if k % meter == 0:
                downs.append(t)
            t += 60.0 / bpm
            k += 1
    n = int((t + 1.0) * sr)
    y = np.zeros(n)

    def env(sec, rate):
        tt = np.arange(int(sec * sr)) / sr
        return tt, np.exp(-tt * rate)
    kt, ke = env(0.2, 20)
    kick = np.sin(2 * np.pi * (45 + 90 * np.exp(-kt * 35)) * kt) * ke
    st, se = env(0.18, 25)
    snare = (rng.standard_normal(len(st)) * 0.6 + np.sin(2 * np.pi * 190 * st)) * se * 0.6
    ht, he = env(0.05, 80)
    hat = rng.standard_normal(len(ht)) * he * 0.12
    ct, ce = env(1.0, 4)
    crash = rng.standard_normal(len(ct)) * ce * 0.25
    chords = [(220, 277.2, 329.6), (196, 246.9, 293.7), (174.6, 220, 261.6), (196, 246.9, 329.6)]
    bar = -1

    def add(sample, at):
        s = int(at * sr)
        e = min(n, s + len(sample))
        y[s:e] += sample[: e - s]
    for b, (pos, meter, period) in zip(beats, meters):
        if pos == 0:
            bar += 1
            add(crash, b)
            tt = np.arange(int(period * meter * sr)) / sr
            add(sum(np.sin(2 * np.pi * f * tt) for f in chords[bar % 4]) * 0.04, b)
        add(kick if pos == 0 or (meter == 4 and pos == 2) else snare, b)
        add(hat, b)
        add(hat * 0.7, b + period / 2)
    y /= np.abs(y).max() * 1.1
    return y.astype(np.float32), np.array(beats), np.array(downs)


def groove_22k():
    """The groove resampled to the model rate, as the app hands it to the helper."""
    import soxr
    y, beats, downs = groove()
    return soxr.resample(y, in_rate=44100, out_rate=SR).astype(np.float32), beats, downs


def score(found, truth, tol=0.020):
    """Share of true times found within tol, and share of found times that are true."""
    if len(found) == 0 or len(truth) == 0:
        return 0.0, 0.0
    hit = sum(np.min(np.abs(found - b)) <= tol for b in truth)
    good = sum(np.min(np.abs(truth - f)) <= tol for f in found)
    return hit / len(truth), good / len(found)


def in_44(times):
    """Only the times inside the two 4/4 sections of the groove."""
    times = np.asarray(times)
    return times[(times < 120.5) | (times >= 180.5)]


# ---------------------------------------------------------------- what the helper does

def predict(sess, samples):
    """Frame logits for a whole file, run in chunks of CHUNK frames that overlap by 2 * BORDER.

    The signal gets BORDER frames of silence on both sides (silence gives a zero spectrogram, as
    beat_this zero-pads the spectrogram), so every chunk is a full CHUNK frames except for a file
    shorter than one chunk; the last chunk is moved left to end at the file's end. Each chunk keeps
    its frames BORDER .. CHUNK - BORDER, an earlier chunk wins where two overlap (keep_first)."""
    pad = np.zeros(BORDER * HOP, np.float32)
    padded = np.concatenate([pad, samples.astype(np.float32), pad])
    total = len(padded) // HOP + 1
    frames = len(samples) // HOP + 1
    starts = list(range(0, total - 2 * BORDER, CHUNK - 2 * BORDER))
    if total > CHUNK:
        starts[-1] = total - CHUNK
    else:
        starts = [0]
    beat = np.full(total, -1000.0, np.float32)
    down = np.full(total, -1000.0, np.float32)
    for s in reversed(starts):
        n = min(CHUNK, total - s)
        # (n - 1) * HOP + 1 samples make exactly n frames
        b, d = sess.run(None, {"samples": padded[s * HOP:(s + n - 1) * HOP + 1]})
        beat[s + BORDER:s + n - BORDER] = b[BORDER:n - BORDER]
        down[s + BORDER:s + n - BORDER] = d[BORDER:n - BORDER]
    return beat[BORDER:BORDER + frames], down[BORDER:BORDER + frames]


def deduplicate_peaks(peaks, width=1):
    """Groups of peak frames at most `width` apart become their mean frame (beat_this's own)."""
    result = []
    it = iter(int(p) for p in peaks)
    p = next(it, None)
    if p is None:
        return np.array(result)
    c = 1
    for p2 in it:
        if p2 - p <= width:
            c += 1
            p += (p2 - p) / c
        else:
            result.append(p)
            p = p2
            c = 1
    result.append(p)
    return np.array(result)


def postp_minimal(beat, downbeat, fps=FPS):
    """Beat and downbeat times in seconds from frame logits: a frame is a peak when it is the
    maximum within +/- 3 frames and its logit is above 0 (probability above 0.5); adjacent peaks
    merge; each downbeat moves to the nearest beat."""
    def peaks(x):
        padded = np.concatenate([np.full(3, -np.inf), x, np.full(3, -np.inf)])
        window_max = np.lib.stride_tricks.sliding_window_view(padded, 7).max(axis=1)
        return deduplicate_peaks(np.nonzero((x == window_max) & (x > 0))[0])
    beat_time = peaks(beat) / fps
    down_time = peaks(downbeat) / fps
    if len(beat_time) > 0:
        for i, d in enumerate(down_time):
            down_time[i] = beat_time[np.argmin(np.abs(beat_time - d))]
    return beat_time, np.unique(down_time)


def peak_mb():
    """Peak memory of this process in MB."""
    if sys.platform == "win32":
        import ctypes
        import ctypes.wintypes as wt

        class Counters(ctypes.Structure):
            _fields_ = [("cb", wt.DWORD), ("PageFaultCount", wt.DWORD)] + [
                (f, ctypes.c_size_t) for f in ("PeakWorkingSetSize", "WorkingSetSize", "a", "b", "c", "d",
                                               "PagefileUsage", "PeakPagefileUsage")]
        c = Counters()
        c.cb = ctypes.sizeof(Counters)
        get = ctypes.WinDLL("psapi").GetProcessMemoryInfo
        get.argtypes = [wt.HANDLE, ctypes.c_void_p, wt.DWORD]
        me = ctypes.WinDLL("kernel32").GetCurrentProcess
        me.restype = wt.HANDLE
        get(me(), ctypes.byref(c), c.cb)
        return c.PeakWorkingSetSize / 1e6
    import resource
    return resource.getrusage(resource.RUSAGE_SELF).ru_maxrss / 1e3


def check_model(model_path, logits_path):
    """Child process: runs the model as the helper will (no PyTorch loaded, so the peak memory is
    ONNX Runtime's) and prints the scores as JSON."""
    import onnxruntime as ort
    samples, beats_true, downs_true = groove_22k()
    t0 = time.perf_counter()
    so = ort.SessionOptions()
    so.enable_cpu_mem_arena = False
    so.intra_op_num_threads = 2
    sess = ort.InferenceSession(model_path, so, providers=["CPUExecutionProvider"])
    beat, down = predict(sess, samples)
    seconds = time.perf_counter() - t0
    np.savez(logits_path, beat=beat, down=down)
    beats, downs = postp_minimal(beat, down)
    print(json.dumps({
        "beats": score(beats, beats_true),
        "downbeats_44": score(in_44(downs), in_44(downs_true)),
        "downbeats_all": score(downs, downs_true),
        "seconds": seconds, "audio_seconds": len(samples) / SR, "peak_mb": peak_mb(),
    }))


# ---------------------------------------------------------------- export

def export(checkpoint, int8, path):
    """Writes the ONNX model: samples -> log mel spectrogram -> Beat This! -> beat, downbeat."""
    import torch
    import torch.nn.functional as F
    from beat_this.inference import load_model
    from beat_this.preprocessing import LogMelSpect

    reference = LogMelSpect()   # sample_rate 22050, n_fft 1024, hop 441, f 30..11000, 128 slaney bands
    mel = reference.spect_class

    class Spect(torch.nn.Module):
        """LogMelSpect as plain ops: the STFT as a strided convolution with a windowed DFT basis
        (complex STFT does not export to ONNX), then |X|, the mel matrix and log1p(1000 x)."""

        def __init__(self):
            super().__init__()
            n_fft = mel.spectrogram.n_fft
            k = torch.arange(n_fft // 2 + 1, dtype=torch.float64)[:, None]
            t = torch.arange(n_fft, dtype=torch.float64)[None, :]
            # normalized="frame_length" scales the STFT by n_fft ** -0.5
            w = mel.spectrogram.window.double()[None, :] / n_fft ** 0.5
            basis = torch.cat([torch.cos(2 * torch.pi * k * t / n_fft) * w,
                               -torch.sin(2 * torch.pi * k * t / n_fft) * w])
            self.register_buffer("basis", basis.float()[:, None, :])
            self.register_buffer("fb", mel.mel_scale.fb.clone())
            self.bins = n_fft // 2 + 1
            self.half = n_fft // 2

        def forward(self, samples):
            x = F.pad(samples[None, None, :], (self.half, self.half), mode="reflect")
            y = F.conv1d(x, self.basis, stride=HOP)[0]
            mag = torch.sqrt(y[:self.bins] ** 2 + y[self.bins:] ** 2)
            return torch.log1p(reference.log_multiplier * (mag.T @ self.fb))

    class Model(torch.nn.Module):
        def __init__(self):
            super().__init__()
            self.spect = Spect()
            self.model = load_model(checkpoint, "cpu")

        def forward(self, samples):
            out = self.model(self.spect(samples)[None])
            return out["beat"][0], out["downbeat"][0]

    model = Model().eval()
    with torch.inference_mode():
        samples = torch.from_numpy(groove_22k()[0])
        diff = (model.spect(samples) - reference(samples)).abs().max().item()
    print(f"spectrogram in the graph vs beat_this LogMelSpect: max difference {diff:.2e}")
    if diff > 1e-3:
        sys.exit("error: the spectrogram in the graph differs from beat_this's")

    fp32 = path + ".fp32" if int8 else path
    import warnings
    with warnings.catch_warnings():
        # PyTorch's generic tracing cautions about beat_this's and rotary_embedding_torch's code
        # ("might not generalize to other inputs"), its note on skipped constant folding, and the
        # notice that this exporter is the legacy one (kept on purpose: it is the one the model
        # was validated with). Each is a third-party remark, not a fault: the accuracy check below
        # runs the exported model at another length and is what decides. Anything else still shows.
        warnings.filterwarnings("ignore", category=torch.jit.TracerWarning)
        warnings.filterwarnings("ignore", message="Constant folding - Only steps=1", category=UserWarning)
        warnings.filterwarnings("ignore", message="You are using the legacy TorchScript-based ONNX export",
                                category=DeprecationWarning)
        torch.onnx.export(model, (torch.zeros(CHUNK * HOP),), fp32, input_names=["samples"],
                          output_names=["beat", "downbeat"],
                          dynamic_axes={"samples": {0: "n"}, "beat": {0: "frames"}, "downbeat": {0: "frames"}},
                          opset_version=17, dynamo=False)
    if int8:
        import onnx
        from onnxruntime.quantization import QuantType, quantize_dynamic
        from onnxruntime.quantization.shape_inference import quant_pre_process
        # The quantizer wants shapes inferred first: ONNX's own inference only (the symbolic one
        # gives up on the dynamic length), without graph optimisation, so the node names below
        # stay as exported.
        pre = path + ".pre"
        quant_pre_process(fp32, pre, skip_optimization=True, skip_symbolic_shape=True)
        # int8 weights for the transformer's matrix products only; the spectrogram stays float
        names = [n.name for n in onnx.load(pre).graph.node
                 if n.op_type == "MatMul" and not n.name.startswith("/spect/")]
        assert names and len(names) < sum(1 for n in onnx.load(pre).graph.node if n.op_type == "MatMul"), \
            "the spectrogram's MatMul nodes must be found by name and left out"
        quantize_dynamic(pre, path, weight_type=QuantType.QInt8, nodes_to_quantize=names)
        os.remove(fp32)
        os.remove(pre)


def check_postprocessing(logits_path):
    """Our postp_minimal gives the same times as beat_this's Postprocessor on the same logits."""
    import torch
    from beat_this.model.postprocessor import Postprocessor
    z = np.load(logits_path)
    ours = postp_minimal(z["beat"], z["down"])
    theirs = Postprocessor("minimal", fps=FPS)(torch.from_numpy(z["beat"]), torch.from_numpy(z["down"]))
    if not all(np.array_equal(a, b) for a, b in zip(ours, theirs)):
        sys.exit("error: postp_minimal differs from beat_this's Postprocessor")


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--checkpoint", default=os.environ.get("BIGTOP_BEAT_CHECKPOINT"),
                        help="local checkpoint file instead of the download (or BIGTOP_BEAT_CHECKPOINT)")
    parser.add_argument("--variant", choices=VARIANTS, default=DEFAULT_VARIANT)
    parser.add_argument("--out", default=os.path.join(REPO, "build", "beat-model"))
    parser.add_argument("--measure", action="store_true", help="print scores, time, memory and size")
    parser.add_argument("--check-model", nargs=2, help=argparse.SUPPRESS)
    args = parser.parse_args()
    if args.check_model:
        return check_model(*args.check_model)

    name, int8 = VARIANTS[args.variant]
    os.makedirs(args.out, exist_ok=True)
    checkpoint = get_checkpoint(name, args.checkpoint, args.out)
    path = os.path.join(args.out, "beat-this.onnx")
    passed = False
    try:
        export(checkpoint, int8, path)

        with tempfile.TemporaryDirectory() as tmp:
            logits = os.path.join(tmp, "logits.npz")
            run = subprocess.run([sys.executable, os.path.abspath(__file__), "--check-model", path, logits],
                                 capture_output=True, text=True)
            if run.returncode != 0:
                sys.exit(f"error: the model check failed:\n{run.stderr}")
            r = json.loads(run.stdout.strip().splitlines()[-1])
            check_postprocessing(logits)

        beats, d44 = r["beats"], r["downbeats_44"]
        if args.measure:
            print(f"variant {args.variant}: {os.path.getsize(path) / 1e6:.1f} MB")
            print(f"beats within 20 ms: {beats[0]:.1%} found, {beats[1]:.1%} true")
            print(f"downbeats in 4/4: {d44[0]:.1%} found, {d44[1]:.1%} true "
                  f"(whole groove with 3/4: {r['downbeats_all'][0]:.1%} / {r['downbeats_all'][1]:.1%})")
            print(f"time: {r['seconds']:.1f} s for {r['audio_seconds']:.0f} s of audio (2 threads, arena off); "
                  f"peak memory {r['peak_mb']:.0f} MB")
        failed = beats[0] < MIN_BEATS or beats[1] < MIN_BEATS or any(d < ref - MAX_DOWNBEAT_LOSS for d, ref in zip(d44, FINAL0_DOWNBEATS_44))
        if failed:
            sys.exit(f"error: {args.variant} misses the accuracy thresholds (beats {beats}, 4/4 downbeats {d44})")
        passed = True
    finally:
        # A model that failed any check (or a half-written one) must never be copied next to the app.
        if not passed:
            for f in (path, path + ".fp32", path + ".pre"):
                if os.path.exists(f):
                    os.remove(f)
    print(f"wrote {path} ({args.variant}), accuracy check passed")


if __name__ == "__main__":
    main()
