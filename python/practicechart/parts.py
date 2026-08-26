"""Per-part charts: the BASS line for bassists, the DRUM hits for drummers.

WHY THIS EXISTS
---------------
Every instrument used to practise the VOCAL melody, because stage 0-2 chart the
vocal stem and nothing else. A bassist loading such a chart is being handed
somebody else's part. This module produces sibling charts from their OWN part:

    songs/<id>/chart.json          vocal melody (stages 0-5, unchanged)
    songs/<id>/chart-bass.json     the bass line  (HDemucs stem -> pyin -> notes)
    songs/<id>/chart-guitar.json   the guitar line (htdemucs_6s stem -> pyin)
    songs/<id>/chart-piano.json    the piano line  (htdemucs_6s stem -> pyin)
    songs/<id>/chart-drums.json    the drum hits (HDemucs stem -> onsets -> rhythm)

All three reference the same backing.wav and share the song folder; only the
chart file differs, so the app loads any of them through the existing chart
path machinery with no new storage concepts.

WHAT EACH PART ACTUALLY IS
--------------------------
bass   HDemucs' bass stem (real four-way separation, from the model bundled in
       torchaudio), then librosa.pyin pitched down to 35 Hz so the open E string
       exists (SwiftF0 floors at 46.9 Hz = B1). Notes are built by a small
       dedicated segmenter: a bass line is monophonic by definition, so "voiced
       run, split on pitch jumps" beats the syllable-oriented vocal segmenter
       here.

guitar The same segmenter and the same pyin, from stems/guitar.wav and
piano  stems/piano.wav -- which need the SIX-source checkpoint htdemucs_6s,
       since the four-source model puts both instruments inside "other". It is
       in audio-separator's registry (declared stems: vocals, drums, bass,
       guitar, piano, other), so no new package is involved; separate.py
       promotes to it only when one of these two parts is asked for, because it
       scores worse than the four-source model on bass and drums.

       BOTH ARE MONOPHONIC REDUCTIONS AND SAY SO. A guitar and a piano are
       polyphonic and chart.validate() forbids overlapping notes, so a chord
       becomes one wandering line rather than several notes. Honest for a riff
       or a right-hand melody, misleading for rhythm playing - hence the
       MONOPHONIC_REDUCTION warning on every chart these produce. Real chord
       charts need the schema to grow simultaneous notes first.

drums  HDemucs' drums stem, then onset TIMES only. A drum has no pitch; the
       chart is a rhythm line on one display lane, and the app's onset-mode
       scoring measures WHEN each hit landed. No lyrics, no contour.

No part keeps lyrics ON or writes an UltraStar sidecar: none of them is a sung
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
    "GUITAR_FMIN_HZ",
    "GUITAR_FMAX_HZ",
    "PIANO_FMIN_HZ",
    "PIANO_FMAX_HZ",
    "PITCHED_PART_RANGES",
    "DRUM_LANE_MIDI",
    "PartChartResult",
    "available_parts",
    "part_chart_path",
    "build_bass_part",
    "build_guitar_part",
    "build_piano_part",
    "build_pitched_part",
    "build_drums_part",
]

Progress = Callable[[str], None]

# pyin reaches well below SwiftF0's 46.875 Hz floor. 35 Hz covers the low B of
# a five-string; 300 Hz is comfortably above any fretted bass note that matters.
BASS_FMIN_HZ = 35.0
BASS_FMAX_HZ = 300.0

# Guitar: open low E is 82.4 Hz, and 1400 Hz clears the 24th fret of the high E
# (E6, 1319 Hz) with room for a bend on top of it.
GUITAR_FMIN_HZ = 75.0
GUITAR_FMAX_HZ = 1400.0

# Piano: NOT the instrument's full range. A0 is 27.5 Hz and C8 is 4186, but this
# tracks ONE line out of a separated piano stem, and widening a monophonic
# tracker's search to eight octaves buys octave errors, not notes. Two octaves
# either side of middle C is where a practised line lives.
PIANO_FMIN_HZ = 55.0
PIANO_FMAX_HZ = 2100.0

#: Per-part pyin search range and the stem it reads.
PITCHED_PART_RANGES: dict[str, tuple[float, float]] = {
    "bass":   (BASS_FMIN_HZ, BASS_FMAX_HZ),
    "guitar": (GUITAR_FMIN_HZ, GUITAR_FMAX_HZ),
    "piano":  (PIANO_FMIN_HZ, PIANO_FMAX_HZ),
}

# WHAT A GUITAR OR PIANO PART CHART HONESTLY IS.
#
# Both instruments are POLYPHONIC and the chart schema is not: chart.validate()
# enforces that notes may abut but never overlap, and every consumer downstream
# - the highway's one bar at a time, the octave-folded trace, TakeScorer's
# single active note - is built on that. So a strummed chord does not become six
# notes here. pyin reports ONE f0 per frame, and on a chord that is whichever
# partial dominates, wandering between voices as the strum decays.
#
# That is genuinely useful for a single-note line - a riff, a lead break, a
# right-hand melody - and genuinely misleading for rhythm playing, so the chart
# says so in a warning the app shows rather than quietly presenting a guess as a
# part. Real chord charts need the schema to grow simultaneous notes first.
_POLYPHONIC_PARTS = ("guitar", "piano")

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
    for name in ("bass", "guitar", "piano", "drums"):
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

def _part_cache_path(song: SongPaths, part: str) -> Path:
    return song.cache_dir / f"f0-{part}.npz"


def _bass_cache_path(song: SongPaths) -> Path:
    return _part_cache_path(song, "bass")


def pitched_f0_for_song(song: SongPaths, part: str, force: bool = False,
                        progress: Optional[Progress] = None) -> F0Result:
    """pyin over stems/<part>.wav, cached at cache/f0-<part>.npz.

    ONE tracker for bass, guitar and piano rather than three near-copies. The
    only thing that differs between them is the search range, and three copies
    of this function would be three places to fix the next time pyin's defaults
    move. What is NOT shared is the segmenter's constants - see
    notes_from_pitched_f0.
    """
    say = progress or (lambda _msg: None)

    try:
        fmin_hz, fmax_hz = PITCHED_PART_RANGES[part]
    except KeyError:
        raise ValueError(
            f"{part!r} is not a pitched part; expected one of "
            f"{', '.join(sorted(PITCHED_PART_RANGES))}") from None

    audio_path = song.stems_dir / f"{part}.wav"

    if not audio_path.exists():
        raise FileNotFoundError(
            f"{audio_path} does not exist - run the part separation first "
            f"(practicechart build --part {part}).")

    cache_path = _part_cache_path(song, part)
    cache_tag = f"{part}-{_PARTS_CACHE_FORMAT}"

    if not force and is_cache_fresh(cache_path, audio_path):
        try:
            from .f0 import load_f0_cache

            cached = load_f0_cache(cache_path)
        except Exception:                          # noqa: BLE001
            cached = None
        if cached is not None and cached.meta.get("format") == cache_tag:
            say(f"{part} f0 cache hit: {cache_path}")
            return cached

    import librosa

    say(f"decoding {audio_path.name} to mono 16 kHz")
    audio = load_audio_16k(audio_path)
    tuning_hz = _load_tuning_hz(song)

    say(f"tracking {part} pitch (librosa.pyin, {fmin_hz:g}-{fmax_hz:g} Hz)")
    hop_length = 256                               # 16 ms at 16 kHz, matches SwiftF0's hop scale
    f0, voiced_flag, voiced_prob = librosa.pyin(
        audio, sr=16000,
        fmin=fmin_hz, fmax=fmax_hz,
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
        fmin_hz=fmin_hz,
        fmax_hz=fmax_hz,
        meta={
            "format": cache_tag,
            "model": "librosa.pyin",
            "source": audio_path.name,
            "sourceFingerprint": file_fingerprint(audio_path),
        },
    )
    say(f"{part} pitch tracked")
    return result


def bass_f0_for_song(song: SongPaths, force: bool = False,
                     progress: Optional[Progress] = None) -> F0Result:
    """pyin over stems/bass.wav. Kept as a name of its own because it is the
    one every caller and test already uses."""
    return pitched_f0_for_song(song, "bass", force=force, progress=progress)


#: Segmenter constants per part. The ALGORITHM is shared; these are not.
#:
#: A guitar's minimum note is shorter than a bass's because a pick attack is
#: shorter than a finger pluck, and its merge gap is tighter because a
#: re-picked string at the same pitch is a second note where a bass's finger
#: bounce usually is not. A piano note cannot be re-articulated faster than the
#: escapement allows, so its floor sits between the two, and its jump threshold
#: is tightest of the three: a piano is fretless-free - the pitch does not slide
#: at all - so any real pitch movement inside a run IS a new note.
_PITCHED_SEGMENTER = {
    "bass":   dict(min_note_seconds=_BASS_NOTE_MIN_SECONDS,
                   merge_gap_seconds=_BASS_MERGE_GAP_SECONDS,
                   jump_semitones=_BASS_JUMP_SEMITONES),
    "guitar": dict(min_note_seconds=0.07,
                   merge_gap_seconds=0.035,
                   jump_semitones=0.7),
    "piano":  dict(min_note_seconds=0.08,
                   merge_gap_seconds=0.030,
                   jump_semitones=0.55),
}


def notes_from_pitched_f0(
    f0: F0Result,
    *,
    confidence_threshold: float = 0.5,
    min_note_seconds: float = _BASS_NOTE_MIN_SECONDS,
    merge_gap_seconds: float = _BASS_MERGE_GAP_SECONDS,
    jump_semitones: float = _BASS_JUMP_SEMITONES,
) -> list[Note]:
    """Segment a monophonic f0 track into notes.

    Deliberately NOT the vocal segmenter: an instrument line has no syllables or
    consonant gaps to reason about. Voiced runs are split wherever the pitch
    moves more than `jump_semitones` from the running median - which is what a
    fretted or struck articulation looks like in f0 space - then short fragments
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


def notes_from_bass_f0(f0: F0Result, **kwargs) -> list[Note]:
    """The bass spelling of notes_from_pitched_f0, whose defaults ARE the bass
    constants. Kept because it is the name the tests and callers already use."""
    return notes_from_pitched_f0(f0, **kwargs)


def build_pitched_part(
    song: SongPaths,
    part: str,
    rep_progress: Progress,
    *,
    force: bool = False,
    phrase_gap: float = 2.0,
) -> PartChartResult:
    """Stage set for a monophonic part chart. Assumes stems/<part>.wav exists.

    One builder for bass, guitar and piano. They differ in the pyin range
    (PITCHED_PART_RANGES), the segmenter's constants (_PITCHED_SEGMENTER), the
    separator that produced the stem, and - for the two polyphonic instruments -
    a warning saying what the chart can and cannot be. Nothing else about
    turning an f0 track into a chart is instrument-specific, and three copies of
    this function would be three places for the contour's rateHz arithmetic to
    drift.
    """
    if part not in PITCHED_PART_RANGES:
        raise ValueError(
            f"{part!r} is not a pitched part; expected one of "
            f"{', '.join(sorted(PITCHED_PART_RANGES))}")

    f0 = pitched_f0_for_song(song, part, force=force, progress=rep_progress)
    notes = notes_from_pitched_f0(f0, **_PITCHED_SEGMENTER[part])
    rep_progress(f"{len(notes)} {part} notes segmented")

    if not notes:
        raise RuntimeError(f"no {part} notes were found in stems/{part}.wav - "
                           f"the separation may have failed on this recording.")

    # The ghost contour shows the player exactly how the original line sits
    # between the semitones, same as it does for singers.
    frac_midi = np.full(len(f0), np.nan)
    voiced = (f0.confidence >= 0.5) & (f0.hz > 0.0)
    frac_midi[voiced] = 69.0 + 12.0 * np.log2(f0.hz[voiced] / f0.tuning_hz)

    from .separate import PARTS6_SEPARATOR_ID, PARTS_SEPARATOR_ID

    separator = PARTS6_SEPARATOR_ID if part in _POLYPHONIC_PARTS else PARTS_SEPARATOR_ID

    warnings: list[Warning] = []

    if part in _POLYPHONIC_PARTS:
        duration = _duration_seconds(song)
        warnings.append(Warning(
            code="MONOPHONIC_REDUCTION",
            startSeconds=0.0,
            endSeconds=float(duration),
            message=(
                f"This {part} chart is a SINGLE LINE. The {part} is polyphonic and "
                f"the chart format is not - notes may abut but never overlap - so "
                f"a chord is not six notes here: the tracker reports one pitch per "
                f"frame and on a chord that is whichever voice dominates. Trust it "
                f"on single-note playing (riffs, lead lines, a right-hand melody); "
                f"do not read it as a chord chart."
            ),
        ))

    chart = _assemble_part_chart(
        song, part=part, notes=notes, phrase_gap=phrase_gap,
        title_suffix=song.song_id,
        pitch_model="librosa.pyin",
        separator=separator,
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
        extra_warnings=warnings,
    )
    chart.validate()

    out = part_chart_path(song, part)
    chart.write_json(out)
    rep_progress(f"wrote {out}")
    return PartChartResult(part=part, chart_path=out, notes=len(notes),
                           phrases=len(chart.phrases), skipped_separation=False)


def build_bass_part(song: SongPaths, rep_progress: Progress, *,
                    force: bool = False, phrase_gap: float = 2.0) -> PartChartResult:
    """The bass spelling of build_pitched_part."""
    return build_pitched_part(song, "bass", rep_progress,
                              force=force, phrase_gap=phrase_gap)


def build_guitar_part(song: SongPaths, rep_progress: Progress, *,
                      force: bool = False, phrase_gap: float = 2.0) -> PartChartResult:
    """The guitar spelling. Needs stems/guitar.wav, which only htdemucs_6s makes."""
    return build_pitched_part(song, "guitar", rep_progress,
                              force=force, phrase_gap=phrase_gap)


def build_piano_part(song: SongPaths, rep_progress: Progress, *,
                     force: bool = False, phrase_gap: float = 2.0) -> PartChartResult:
    """The piano spelling. Needs stems/piano.wav, which only htdemucs_6s makes."""
    return build_pitched_part(song, "piano", rep_progress,
                              force=force, phrase_gap=phrase_gap)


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
