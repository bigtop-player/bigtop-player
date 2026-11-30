# Beat model

Bigtop Player finds beats and downbeats with [Beat This!](https://github.com/CPJKU/beat_this) by the Institute of Computational Perception, JKU Linz, run through ONNX Runtime.
The model file is not in the repository.
`tools/build-beat-model.py` makes it from CPJKU's published checkpoint.

## Building it

The CMake build runs the script by itself when it finds Python 3.12 or 3.13 (target `bigtop_beat_model`; `-DBIGTOP_BUILD_BEAT_MODEL=OFF` turns that off). By hand:

```
python -m venv .venv
.venv/bin/pip install --require-hashes -r tools/beat-model-requirements.txt
.venv/bin/python tools/build-beat-model.py
```

On Windows use `.venv\Scripts\pip` and `.venv\Scripts\python`.
Python 3.12 or 3.13 on Windows x64 or Linux x64; PyTorch is CPU-only.

The script:

1. Downloads the checkpoint from CPJKU's host (`cloud.cp.jku.at`) into `build/beat-model/`, or uses `--checkpoint FILE` (or `BIGTOP_BEAT_CHECKPOINT`) for an offline build.
   The SHA-256 is checked either way.
2. Exports it to ONNX (opset 17) with the log mel spectrogram inside the graph, and stores the transformer's weights as int8.
3. Runs the result through ONNX Runtime on a generated 4-minute groove (4/4 at 120 BPM, 3/4 at 120 BPM, 4/4 at 96 BPM) and exits 1 if fewer than 98 % of the beats are found within 20 ms, or fewer than 98 % of the found beats are true, or the downbeats in 4/4 are more than 2 points worse than the full-precision model.

`--measure` also prints the scores, the time, the peak memory and the file size.
`--variant final0|final0-int8|small0` picks another model; `final0-int8` is the default.

## The model

`build/beat-model/beat-this.onnx`:

| Name | Direction | Type | Shape |
|---|---|---|---|
| `samples` | input | float32 | `[n]`: mono audio at 22 050 Hz |
| `beat` | output | float32 | `[n / 441 + 1]`: logits, 50 frames a second |
| `downbeat` | output | float32 | `[n / 441 + 1]`: logits, 50 frames a second |

Frame `i` is centred on sample `i * 441`.
`n` must be at least 513.
The model was trained on excerpts of 1500 frames (30 s), so longer audio goes in chunks of 1500 frames that overlap by 12 frames; each chunk's first and last 6 frames are dropped.
A frame is a beat when its logit is above 0 and the largest within 3 frames on either side.

## Sources and licence

- Code: beat-this 1.1.0 from PyPI, published by CPJKU from git commit `ad7974846029835307ba19a3d5cefbf40b243041`.
- Weights: the `final0` checkpoint, SHA-256 `8c328b45f59d8dd3dff219253ff6a8d6482be57d0133a29140e2febbf8eb8331`.
- Both are under the MIT licence, Copyright (c) 2024 Institute of Computational Perception, JKU Linz, Austria.

Paper: Francesco Foscarin, Jan Schlüter, Gerhard Widmer, "Beat This! Accurate Beat Tracking Without DBN Postprocessing", ISMIR 2024.
