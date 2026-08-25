"""Per-part charts: the BASS line for bassists, the DRUM hits for drummers.

WHY THIS EXISTS
---------------
Every instrument used to practise the VOCAL melody, because stage 0-2 chart the
vocal stem and nothing else. A bassist loading such a chart is being handed
somebody else's part. This module produces sibling charts from their OWN part:

    songs/<id>/chart.json         vocal melody (stages 0-5, unchanged)
    songs/<id>/chart-bass.json    the bass line  (HDemucs stem -> pyin -> notes)
    songs/<id>/chart-drums.json   the drum hits (HDemucs stem -> onsets -> rhythm)

All three reference the same backing.wav and share the song folder; only the
chart file differs, so the app loads any of them through the existing chart
path machinery with no new storage concepts.

WHAT EACH PART ACTUALLY IS
--------------------------
bass   HDemucs' bass stem (real four-way separation - audio-separator's registry
       has no multi-stem models), then librosa.pyin pitched down to 35 Hz so the
       open E string exists (SwiftF0 floors at 46.9 Hz = B1). Notes are built by
       a small dedicated segmenter: a bass line is monophonic by definition, so
       "voiced run, split on pitch jumps" beats the syllable-oriented vocal
       segmenter here.

drums  HDemucs' drums stem, then onset TIMES only. A drum has no pitch; the
       chart is a rhythm line on one display lane, and the app's onset-mode
       scoring measures WHEN each hit landed. No lyrics, no contour.

Both parts keep lyrics OFF and write no UltraStar sidecar: neither is a sung
line, and pretending otherwise would put nonsense text over the notes.
"""

from __future__ import annotations

import json
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Callable, Optional

import numpy as np

from . import __version__
from .chart import Chart, Contour, Generator, Note, Phrase, Song, Timing, Warning
from .f0 import F0Result, load_audio_16k
from .paths import SongPaths, file_fingerprint, is_cache_fresh

__all__ = [
    "BASS_FMIN_HZ",
    "BASS_FMAX_HZ",
    "DRUM_LANE_MIDI",
    "PartChartResult",
    "available_parts",
    "part_chart_path",
    "build_bass_part",
    "build_drums_part",
]

Progress = Callable[[str], None]

# pyin reaches well below SwiftF0's 46.875 Hz floor. 35 Hz covers the low B of
# a five-string; 300 Hz is comfortably above any fretted bass note that matters.
BASS_FMIN_HZ = 35.0
BASS_FMAX_HZ = 300.0

# The single display lane a drum rhythm chart lives on. Nothing about a kick
# "is" MIDI 60 - this only decides where the bar is drawn.
DRUM_LANE_MIDI = 60

# Bumped when the meaning of the part caches changes.
#   2 - drum onsets: `wait` was being passed in seconds where librosa wants
#       frames, so cached onset trains from format 1 have no refractory applied.
_PARTS_CACHE_FORMAT = 2

_BASS_NOTE_MIN_SECONDS = 0.10     # shorter than this is finger noise
_BASS_MERGE_GAP_SECONDS = 0.055   # re-articulated same pitch within this = one note
_BASS_JUMP_SEMITONES = 0.7        # intra-run pitch move bigger than this splits


@dataclass
class PartChartResult:
    """What one part build produced."""

    part: str                      # "bass" | "drums"
    chart_path: Path
    notes: int
    phrases: int
    skipped_separation: bool


def part_chart_path(song: SongPaths, part: str) -> Path:
    """Sibling of chart.json: chart-bass.json / chart-drums.json."""
    return song.root / f"chart-{part}.json"


def available_parts(song: SongPaths) -> list[str]:
    """Parts with a chart present in this song folder, voice first."""
    parts = ["voice"] if song.chart_json.exists() else []
    for name in ("bass", "drums"):
        if part_chart_path(song, name).exists():
            parts.append(name)
    return parts


# --------------------------------------------------------------------------- #
# shared plumbing
# --------------------------------------------------------------------------- #

def _load_tuning_hz(song: SongPaths) -> float:
    """Reuse the vocal pipeline's tuning measurement where it exists.

    Same record, same concert A. Re-measuring per part would produce slightly
    different numbers and a part chart subtly detuned against the vocal chart.
    """
    from .f0 import load_f0_cache

    if song.f0_npz.exists():
        try:
            return float(load_f0_cache(song.f0_npz).tuning_hz)
        except Exception:                          # noqa: BLE001 - fall through
            pass

    try:
        from .f0 import estimate_tuning_hz

        source = song.source()
        if source is not None:
            return float(estimate_tuning_hz(load_audio_16k(source)))
    except Exception:                              # noqa: BLE001
        pass

    return 440.0


def _duration_seconds(song: SongPaths) -> float:
    import soundfile as sf

    for candidate in (song.backing_wav, song.source()):
        if candidate is not None and Path(candidate).exists():
            info = sf.info(str(candidate))
            return float(info.frames / info.samplerate)
    raise FileNotFoundError(f"no audio in {song.root} to measure a duration from")


def _phrases_from_notes(notes: list[Note], gap_seconds: float) -> list[Phrase]:
    """Same gap-based phrasing rule as the vocal pipeline, kept consistent."""
    phrases: list[Phrase] = []
    current: list[int] = []

    def flush() -> None:
        if not current:
            return
        members = [n for n in notes if n.id in current]
        phrases.append(Phrase(
            id=len(phrases),
            startSeconds=round(min(n.startSeconds for n in members), 3),
            endSeconds=round(max(n.endSeconds for n in members), 3),
            text="",
            noteIds=list(current),
        ))
        current.clear()

    previous_end: Optional[float] = None
    for n in notes:
        if previous_end is not None and n.startSeconds - previous_end > gap_seconds:
            flush()
        current.append(n.id)
        previous_end = n.endSeconds

    flush()
    return phrases


def _assemble_part_chart(
    song: SongPaths,
    *,
    part: str,
    notes: list[Note],
    phrase_gap: float,
    title_suffix: str,
    pitch_model: str,
    separator: str,
    contour: Optional[Contour],
    extra_warnings: Optional[list[Warning]] = None,
) -> Chart:
    duration = round(_duration_seconds(song), 3)

    # The part's own stem is its reference audio: turning the Guide knob up on a
    # bass chart plays the actual bass line, perfectly aligned - exactly what a
    # player wants to hear, and the same guarantee the guide vocal gives singers.
    reference_rel = f"stems/{part}.wav"
    backing_rel = "backing.wav" if song.backing_wav.exists() else None

    chart = Chart(
        song=Song(
            id=song.song_id,
            title=f"{title_suffix} ({part})" if title_suffix else f"({part})",
            artist=None,
            durationSeconds=duration,
            referenceAudio=reference_rel,
            backingAudio=backing_rel,
            tuningHz=_load_tuning_hz(song),
        ),
        generator=Generator(
            tool="practicechart",
            version=__version__,
            pitchModel=pitch_model,
            lyricSource="none",
            lyricModel=None,
            separator=separator,
            generatedAt=datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        ),
        timing=Timing(unit="seconds", epoch="referenceAudioStart",
                      arrangementAnchorSeconds=None, rateFactor=1.0, tempoMap=[]),
        phrases=_phrases_from_notes(notes, phrase_gap),
        notes=notes,
        contour=contour,
        warnings=extra_warnings or [],
    )

    for index, note in enumerate(sorted(chart.notes, key=lambda n: n.startSeconds)):
        note.id = index
        note.phraseId = next((p.id for p in chart.phrases
                              if p.startSeconds <= note.startSeconds < p.endSeconds),
                             None)
    chart.notes.sort(key=lambda n: n.id)
    return chart


# --------------------------------------------------------------------------- #
# bass
# --------------------------------------------------------------------------- #

def _bass_cache_path(song: SongPaths) -> Path:
    return song.cache_dir / "f0-bass.npz"


def bass_f0_for_song(song: SongPaths, force: bool = False,
                     progress: Optional[Progress] = None) -> F0Result:
    """pyin over stems/bass.wav, cached at cache/f0-bass.npz."""
    say = progress or (lambda _msg: None)
    audio_path = song.vocals_wav.parent / "bass.wav"

    if not audio_path.exists():
        raise FileNotFoundError(
            f"{audio_path} does not exist - run the part separation first "
            f"(practicechart build --part bass).")

    cache_path = _bass_cache_path(song)

    if not force and is_cache_fresh(cache_path, audio_path):
        try:
            from .f0 import load_f0_cache

            cached = load_f0_cache(cache_path)
        except Exception:                          # noqa: BLE001
            cached = None
        if cached is not None and cached.meta.get("format") == f"bass-{_PARTS_CACHE_FORMAT}":
            say(f"bass f0 cache hit: {cache_path}")
            return cached

    import librosa

    say(f"decoding {audio_path.name} to mono 16 kHz")
    audio = load_audio_16k(audio_path)
    tuning_hz = _load_tuning_hz(song)

    say(f"tracking bass pitch (librosa.pyin, {BASS_FMIN_HZ:g}-{BASS_FMAX_HZ:g} Hz)")
    hop_length = 256                               # 16 ms at 16 kHz, matches SwiftF0's hop scale
    f0, voiced_flag, voiced_prob = librosa.pyin(
        audio, sr=16000,
        fmin=BASS_FMIN_HZ, fmax=BASS_FMAX_HZ,
        frame_length=2048, hop_length=hop_length,
        fill_na=np.nan,
    )
    times = librosa.times_like(f0, sr=16000, hop_length=hop_length)

    hz = np.nan_to_num(np.asarray(f0, dtype=np.float64), nan=0.0)
    confidence = np.nan_to_num(np.asarray(voiced_prob, dtype=np.float64), nan=0.0)

    result = F0Result(
        times=np.asarray(times, dtype=np.float64),
        hz=hz,
        confidence=confidence,
        hop_seconds=float(hop_length / 16000),   # seconds between frames, like SwiftF0's
        tuning_hz=tuning_hz,
        fmin_hz=BASS_FMIN_HZ,
        fmax_hz=BASS_FMAX_HZ,
        meta={
            "format": f"bass-{_PARTS_CACHE_FORMAT}",
            "model": "librosa.pyin",
            "source": audio_path.name,
            "sourceFingerprint": file_fingerprint(audio_path),
        },
    )
    say("bass pitch tracked")
    return result


def notes_from_bass_f0(
    f0: F0Result,
    *,
    confidence_threshold: float = 0.5,
    min_note_seconds: float = _BASS_NOTE_MIN_SECONDS,
    merge_gap_seconds: float = _BASS_MERGE_GAP_SECONDS,
    jump_semitones: float = _BASS_JUMP_SEMITONES,
) -> list[Note]:
    """Segment a bass f0 track into notes.

    Deliberately NOT the vocal segmenter: a bass line is monophonic and has no
    syllables or consonant gaps to reason about. Voiced runs are split wherever
    the pitch moves more than `jump_semitones` from the running median - which
    is what a fretted articulation looks like in f0 space - then short fragments
    are dropped and same-pitch neighbours across a tiny gap are merged.
    """
    midi = np.full(len(f0), np.nan)

    voiced = (f0.confidence >= confidence_threshold) & (f0.hz > 0.0)
    midi[voiced] = 69.0 + 12.0 * np.log2(f0.hz[voiced] / f0.tuning_hz)

    raw: list[tuple[float, float, float]] = []      # (start, end, median midi)
    run_start = None
    run_values: list[float] = []

    for i, m in enumerate(midi):
        if np.isnan(m):
            if run_values:
                raw.append((f0.times[run_start],                            # type: ignore[index]
                            f0.times[i],
                            float(np.median(run_values))))
                run_start, run_values = None, []
            continue

        if run_values and abs(m - float(np.median(run_values))) > jump_semitones:
            raw.append((f0.times[run_start],                                # type: ignore[index]
                        f0.times[i],
                        float(np.median(run_values))))
            run_start, run_values = i, []

        if not run_values:
            run_start = i
        run_values.append(m)

    if run_values:
        raw.append((f0.times[run_start],                                    # type: ignore[index]
                    f0.times[-1] + f0.hop_seconds,
                    float(np.median(run_values))))

    # Drop fragments, then merge same-pitch neighbours separated by a hair.
    kept = [(s, e, m) for s, e, m in raw if e - s >= min_note_seconds]

    merged: list[tuple[float, float, float]] = []
    for s, e, m in kept:
        if merged and abs(m - merged[-1][2]) <= 0.5 \
                and s - merged[-1][1] <= merge_gap_seconds:
            ps, pe, _ = merged[-1]
            merged[-1] = (ps, e, m)
        else:
            merged.append((s, e, m))

    notes: list[Note] = []
    for index, (start, end, median_midi) in enumerate(merged):
        midi_int = int(round(median_midi))
        cents = (median_midi - midi_int) * 100.0
        notes.append(Note(
            id=index,
            startSeconds=round(float(start), 3),
            durationSeconds=round(float(end - start), 3),
            midi=midi_int,
            centsOffset=round(cents, 1),
            type="normal",
            syllable=None,
            syllableRole="none",
            confidence=0.8,
        ))

    return notes


def build_bass_part(
    song: SongPaths,
    rep_progress: Progress,
    *,
    force: bool = False,
    phrase_gap: float = 2.0,
) -> PartChartResult:
    """Stage set for the bass part chart. Assumes stems/bass.wav already exists."""
    f0 = bass_f0_for_song(song, force=force, progress=rep_progress)
    notes = notes_from_bass_f0(f0)
    rep_progress(f"{len(notes)} bass notes segmented")

    if not notes:
        raise RuntimeError("no bass notes were found in stems/bass.wav - "
                           "the separation may have failed on this recording.")

    # The ghost contour shows the player exactly how the original line sits
    # between the semitones, same as it does for singers.
    frac_midi = np.full(len(f0), np.nan)
    voiced = (f0.confidence >= 0.5) & (f0.hz > 0.0)
    frac_midi[voiced] = 69.0 + 12.0 * np.log2(f0.hz[voiced] / f0.tuning_hz)

    chart = _assemble_part_chart(
        song, part="bass", notes=notes, phrase_gap=phrase_gap,
        title_suffix=song.song_id,
        pitch_model="librosa.pyin",
        separator="htdemucs (torchaudio)",
        contour=Contour(
            # Frames per SECOND, derived from the actual grid rather than the
            # nominal hop - pyin's frame count can disagree with the file
            # duration by a few percent, and validate() checks this product.
            rateHz=round((len(f0.times) - 1) / float(f0.times[-1] - f0.times[0]), 6)
                     if len(f0) > 1 else 100.0,
            startSeconds=round(float(f0.times[0]), 3) if len(f0) else 0.0,
            fracMidi=[None if np.isnan(v) else round(float(v), 2) for v in frac_midi],
            confidence=[round(float(c), 3) for c in f0.confidence],
        ),
    )
    chart.validate()

    out = part_chart_path(song, "bass")
    chart.write_json(out)
    rep_progress(f"wrote {out}")
    return PartChartResult(part="bass", chart_path=out, notes=len(notes),
                           phrases=len(chart.phrases), skipped_separation=False)


# --------------------------------------------------------------------------- #
# drums
# --------------------------------------------------------------------------- #

_DRUM_HIT_MIN_GAP_SECONDS = 0.06   # one flammed pair is two hits; faster is one
_DRUM_NOTE_SECONDS = 0.15          # drawn width of a hit; scoring is onset-based

_DRUM_SR = 16000
_DRUM_ONSET_HOP = 512              # librosa's default, named so the wait can be derived

# librosa's `wait` is in ONSET-ENVELOPE FRAMES, not seconds. Handing it the gap
# in seconds passes 0.06, and peak_pick's `n - previous_n > wait` then admits
# ADJACENT frames - no refractory at all, so one attack can register twice at
# the same timestamp and a 32 ms bounce survives as a second hit. The overlap
# guard in build_drums_part() drops the exact duplicates, which is what kept
# this quiet; it cannot recover the ones that land a frame apart.
_DRUM_HIT_MIN_GAP_FRAMES = max(
    1, round(_DRUM_HIT_MIN_GAP_SECONDS * _DRUM_SR / _DRUM_ONSET_HOP))


def drum_onsets_for_song(song: SongPaths, force: bool = False,
                         progress: Optional[Progress] = None) -> np.ndarray:
    """Onset times (seconds) from stems/drums.wav, cached as JSON."""
    say = progress or (lambda _msg: None)
    audio_path = song.stems_dir / "drums.wav"

    if not audio_path.exists():
        raise FileNotFoundError(
            f"{audio_path} does not exist - run the part separation first.")

    cache_path = song.cache_dir / "drums-onsets.json"

    if not force and is_cache_fresh(cache_path, audio_path):
        try:
            payload = json.loads(Path(cache_path).read_text(encoding="utf-8"))
        except Exception:                          # noqa: BLE001
            payload = None
        if isinstance(payload, dict) and payload.get("format") == _PARTS_CACHE_FORMAT:
            say(f"drum onset cache hit: {cache_path}")
            return np.asarray(payload["times"], dtype=np.float64)

    import librosa

    say(f"decoding {audio_path.name} to mono 16 kHz")
    audio = load_audio_16k(audio_path)

    say("detecting drum onsets")
    times = librosa.onset.onset_detect(
        y=audio, sr=_DRUM_SR, units="time", backtrack=True,
        hop_length=_DRUM_ONSET_HOP,
        delta=0.04, wait=_DRUM_HIT_MIN_GAP_FRAMES,
    )
    times = np.asarray(times, dtype=np.float64)
    say(f"{len(times)} drum onsets")

    cache_path.parent.mkdir(parents=True, exist_ok=True)
    cache_path.write_text(json.dumps({
        "format": _PARTS_CACHE_FORMAT,
        "source": audio_path.name,
        "sourceFingerprint": file_fingerprint(audio_path),
        "times": [round(float(t), 4) for t in times],
    }, indent=1) + "\n", encoding="utf-8")
    return times


def build_drums_part(
    song: SongPaths,
    rep_progress: Progress,
    *,
    force: bool = False,
    phrase_gap: float = 2.5,
) -> PartChartResult:
    """Stage set for the drums rhythm chart. Assumes stems/drums.wav exists."""
    onsets = drum_onsets_for_song(song, force=force, progress=rep_progress)
    duration = _duration_seconds(song)

    if len(onsets) == 0:
        raise RuntimeError("no drum onsets were found in stems/drums.wav - "
                           "the separation may have failed on this recording.")

    notes: list[Note] = []
    previous_end = -1.0

    for index, t in enumerate(onsets):
        end = float(onsets[index + 1]) if index + 1 < len(onsets) else duration
        # Drawn width: the full hit width where the grid allows it, squeezed
        # down when the next hit lands inside that window - notes may never
        # overlap, which validate() enforces.
        width = min(_DRUM_NOTE_SECONDS, max(0.005, end - t))

        # Onset detection is not guaranteed monotone-friendly: a backtrack can
        # land one hit a few milliseconds INSIDE the previous hit's window. A
        # hit that cannot fit is dropped rather than nudged - moving it would
        # lie about where the drummer actually struck.
        start = round(float(t), 3)
        if start < previous_end:
            continue

        notes.append(Note(
            id=len(notes),
            startSeconds=start,
            durationSeconds=round(width, 3),
            midi=DRUM_LANE_MIDI,
            centsOffset=0.0,
            type="normal",
            syllable="x",
            syllableRole="none",
            confidence=0.9,
        ))
        previous_end = start + width
    rep_progress(f"{len(notes)} drum hits detected")

    chart = _assemble_part_chart(
        song, part="drums", notes=notes, phrase_gap=phrase_gap,
        title_suffix=song.song_id,
        pitch_model="onsets (rhythm-only)",
        separator="htdemucs (torchaudio)",
        # NO contour, rather than a full-length one made entirely of nulls.
        # There is no pitch here to draw a ghost line FOR, and the schema makes
        # contour optional precisely so a chart can say that: the app guards
        # with contour.isEmpty() and skips the ghost pass. Spelling the same
        # "nothing" out as duration*100 nulls plus duration*100 zeroes made a
        # 274-note chart a 385 KB file, ~95% of it carrying no information.
        contour=None,
        extra_warnings=[Warning(
            code="RHYTHM_ONLY_CHART",
            startSeconds=0.0,
            endSeconds=float(duration),
            message=(
                "This is a RHYTHM chart built from the drum stem: every note is "
                "a HIT on one lane, scored on timing only. Select the Drums "
                "instrument before practising it - a pitched instrument will "
                'find nothing melodic here. ("x" marks each hit.)'
            ),
        )],
    )
    chart.validate()

    out = part_chart_path(song, "drums")
    chart.write_json(out)
    rep_progress(f"wrote {out}")
    return PartChartResult(part="drums", chart_path=out, notes=len(notes),
                           phrases=len(chart.phrases), skipped_separation=False)
