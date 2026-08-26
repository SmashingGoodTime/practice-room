"""Standalone driver that runs audio-separator inside the ISOLATED venv.

This file is executed by a different interpreter from the rest of practicechart:

    <.venv-separate>/Scripts/python.exe -P _sep_driver.py --input ... --output-dir ...

Two consequences shape everything in here.

1. **It may import nothing from `practicechart`.** That package is not installed in
   the separation venv and never will be - the whole point of the split is that
   torch (2.5 GB, CUDA) stays out of the ONNX-only analysis venv. Stdlib plus
   `audio_separator` only.

2. **It is invoked with `-P`** so that this file's own directory does NOT go on
   `sys.path`. Its siblings are `chart.py`, `cli.py`, `paths.py`, `segment.py` -
   names generic enough to shadow a third-party import somewhere inside
   audio-separator's dependency tree. `-P` needs Python >= 3.11, which both venvs
   are pinned to.

Protocol: one JSON object per line on STDOUT, nothing else.

    {"event": "status", "message": "loading BS-Roformer"}
    {"event": "result", "outputs": ["...(Vocals)....wav", "...(Instrumental)....wav"],
     "device": "cuda", "model": "..."}
    {"event": "error", "message": "...", "traceback": "..."}

Everything audio-separator itself logs goes to STDERR untouched, so the caller
can scrape tqdm percentages off it without corrupting the protocol.
"""

from __future__ import annotations

import argparse
import json
import logging
import os
import sys
import traceback
from pathlib import Path


def emit(**payload: object) -> None:
    """One JSON object, one line, flushed. The caller reads this incrementally."""
    sys.stdout.write(json.dumps(payload, ensure_ascii=False) + "\n")
    sys.stdout.flush()


def detect_device() -> str:
    try:
        import torch
    except Exception:                                  # noqa: BLE001
        return "unknown"
    try:
        if torch.cuda.is_available():
            return f"cuda ({torch.cuda.get_device_name(0)})"
    except Exception:                                  # noqa: BLE001
        pass
    return "cpu"


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="audio-separator driver (isolated venv)")
    ap.add_argument("--input", required=True)
    ap.add_argument("--output-dir", required=True)
    ap.add_argument("--model", required=True)
    ap.add_argument("--model-dir", required=True)
    ap.add_argument("--engine", default="roformer",
                    choices=["roformer", "demucs", "demucs6"],
                    help="roformer: audio-separator BS-Roformer, two stems "
                         "(vocals/instrumental). demucs: torchaudio HDemucs, four "
                         "stems (Vocals/Drums/Bass/Other) for the per-part charts. "
                         "demucs6: audio-separator htdemucs_6s, SIX stems - the "
                         "same four plus Guitar and Piano.")
    args = ap.parse_args(argv)

    out_dir = Path(args.output_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    Path(args.model_dir).mkdir(parents=True, exist_ok=True)

    if args.engine == "demucs":
        return _run_demucs(args, out_dir)

    # roformer and demucs6 are the SAME code path: both are audio-separator
    # checkpoints and the driver only ever hands it a filename. The engine name
    # survives as a separate choice because the caller picks the model, and a
    # caller that had to know "roformer means whatever --model says" would be
    # one typo away from charting a guitar part off a vocal separator.
    return _run_audio_separator(args, out_dir)


def _run_demucs(args, out_dir: Path) -> int:
    """Four-stem separation via torchaudio's bundled HDemucs.

    Kept as the BASS AND DRUMS path even though audio-separator's registry does
    carry Demucs models (see --engine demucs6): on those two stems htdemucs_6s
    scores measurably worse than the four-source model, because splitting
    "other" into guitar and piano costs it everywhere else. MUSDB SDR, from the
    registry's own numbers:

        stem     htdemucs    htdemucs_6s
        bass      11.64         10.10
        drums      9.45          8.47
        vocals     9.87          9.57

    So: four stems for the parts that four stems does better, six only when
    guitar or piano is actually being asked for. This path also needs no new
    package - HDemucs is bundled inside the torchaudio this venv already has.

    Weights download on first use (~160 MB) into TORCHAUDIO model dir; after
    that it is a cache hit.
    """
    try:
        import torch
        import torchaudio
        from torchaudio.pipelines import HDEMUCS_HIGH_MUSDB
    except Exception as exc:                           # noqa: BLE001
        emit(event="error",
             message=f"torchaudio/torch are not importable in {sys.executable}: {exc}",
             traceback=traceback.format_exc())
        return 2

    device = detect_device()
    emit(event="status", message=f"separation device: {device} (engine: demucs)")

    # A real torch.device, not the human-readable description detect_device()
    # emits - "cuda (GeForce ...)" is a status line, not something .to() takes.
    torch_device = torch.device("cuda" if torch.cuda.is_available() else "cpu")

    try:
        bundle = HDEMUCS_HIGH_MUSDB
        emit(event="status", message="loading HDemucs weights")
        model = bundle.get_model()

        emit(event="status", message="decoding input")
        wav, source_rate = torchaudio.load(args.input)

        # Demucs wants mono->stereo shaped [batch, channels, time] at its own
        # preferred rate; resample anything else.
        rate = bundle.sample_rate
        if source_rate != rate:
            resampler = torchaudio.transforms.Resample(source_rate, rate)
            wav = resampler(wav)
        if wav.shape[0] == 1:
            wav = wav.expand(2, -1)

        model.to(torch_device)
        wav = wav.to("cpu")   # chunks are staged from CPU memory; only the
                              # piece being processed goes to the device

        emit(event="status", message="separating")

        # CHUNKED INFERENCE, not one pass.
        #
        # Demucs holds the whole spectrogram at once, which is several GB of
        # GPU - a full song does not fit a 4 GB card, and the failure mode is
        # the driver dying mid-song with nothing written. Fixed-length chunks
        # bound the working set; a short linear crossfade at each seam hides
        # the cut.
        #
        # If CUDA runs out even for one chunk, the model moves to CPU and
        # stays there: slower, but it always completes.
        chunk = rate * 40
        fade = rate // 2

        total = wav.shape[1]
        stem_names = list(model.sources)      # ['drums', 'bass', 'other', 'vocals']
        stem_count = len(stem_names)
        result = torch.zeros(stem_count, wav.shape[0], total)

        window_start = 0
        while window_start < total:
            window_end = min(total, window_start + chunk)

            try:
                with torch.no_grad():
                    separated = model(wav[:, window_start:window_end]
                                        .to(torch_device).unsqueeze(0))[0].cpu()
            except torch.cuda.OutOfMemoryError:
                emit(event="status", message="CUDA out of memory; finishing on CPU")
                torch.cuda.empty_cache()
                torch_device = torch.device("cpu")
                with torch.no_grad():
                    separated = model(wav[:, window_start:window_end]
                                        .unsqueeze(0))[0]

            core = separated[:, :, :window_end - window_start]

            gain = torch.ones(core.shape[-1])
            head = min(fade, core.shape[-1])
            tail_len = min(fade, core.shape[-1])
            if window_start > 0:
                gain[:head] *= torch.linspace(0.0, 1.0, head)
            if window_end < total:
                gain[core.shape[-1] - tail_len:] *= torch.linspace(1.0, 0.0, tail_len)

            result[:, :, window_start:window_end] += core * gain

            emit(event="status",
                 message=f"separating {min(window_end, total) / rate:.0f}s / {total / rate:.0f}s")
            window_start = window_end

        sources = result

        base = Path(args.input).stem

        outputs: list[str] = []
        for i, name in enumerate(stem_names):
            dest = out_dir / f"{base}_({name.capitalize()})_htdemucs.wav"
            torchaudio.save(str(dest), sources[i].cpu(), rate, format="wav")
            outputs.append(str(dest))
            emit(event="status", message=f"wrote {dest.name}")
    except Exception as exc:                           # noqa: BLE001
        emit(event="error",
             message=f"{type(exc).__name__}: {exc}",
             traceback=traceback.format_exc())
        return 1

    emit(event="result", outputs=outputs, device=device, model="htdemucs (torchaudio)")
    return 0


def _run_audio_separator(args, out_dir: Path) -> int:
    """Any audio-separator checkpoint, named by --model.

    Model-agnostic on purpose: BS-Roformer (two stems) and htdemucs_6s (six)
    differ only in what comes out, and audio-separator labels every stem in the
    file name, so the caller matches by label rather than by position.
    """
    try:
        from audio_separator.separator import Separator
    except Exception as exc:                           # noqa: BLE001
        emit(event="error",
             message=f"audio-separator is not importable in {sys.executable}: {exc}",
             traceback=traceback.format_exc())
        return 2

    device = detect_device()
    emit(event="status", message=f"separation device: {device}")

    try:
        # Only the four arguments that have been stable across audio-separator
        # releases are passed. Everything else keeps its default, so a signature
        # change upstream cannot break the call.
        separator = Separator(
            log_level=logging.INFO,
            model_file_dir=str(args.model_dir),
            output_dir=str(out_dir),
            output_format="WAV",
        )

        emit(event="status", message=f"loading {args.model}")
        # First run downloads the checkpoint (~600 MB) into --model-dir; every
        # run after that is a cache hit.
        separator.load_model(model_filename=args.model)

        emit(event="status", message="separating")
        outputs = separator.separate(str(args.input))
    except Exception as exc:                           # noqa: BLE001
        emit(event="error", message=f"{type(exc).__name__}: {exc}",
             traceback=traceback.format_exc())
        return 1

    # separate() returns bare file names in some releases and absolute paths in
    # others. Normalise to absolute paths against the output dir either way.
    resolved: list[str] = []
    for name in outputs or []:
        p = Path(name)
        if not p.is_absolute():
            p = out_dir / p
        resolved.append(str(p))

    emit(event="result", outputs=resolved, device=device, model=args.model)
    return 0


if __name__ == "__main__":
    # Unbuffered-ish stdout: the caller streams our lines while we are still
    # running, and a buffered pipe would hold status lines back for minutes.
    os.environ.setdefault("PYTHONUNBUFFERED", "1")
    sys.exit(main())
