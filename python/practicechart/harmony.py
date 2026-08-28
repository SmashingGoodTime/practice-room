"""Bars, key and chords — the musical context ``chart.json`` deliberately lacks.

WHY THIS EXISTS
---------------
DESIGN.md section 3 settled the chart format on ABSOLUTE SECONDS and gave five
reasons beats were rejected. Every one of them still holds for the runtime: the
app scrolls a highway against a recording, and seconds are what a recording has.

Paper is the opposite. "Come in on beat 2 of bar 9, over the B flat" is how a
musician learns a song; "come in at 21.184 seconds" is not. So this module
measures, from the audio, exactly the four things the chart does not carry —
a beat grid, where the bar lines fall inside it, the key, and one chord per
beat — and hands them to ``leadsheet.py`` to draw.

NONE OF IT IS WRITTEN BACK INTO chart.json. These are estimates: good enough to
practise from, nowhere near good enough to be normative. They live in
``cache/harmony.json``, which is a cache in the same sense as ``cache/f0.npz`` —
delete it and the next run rebuilds it.

WHAT IS ESTIMATED, AND HOW WRONG EACH ONE CAN BE
------------------------------------------------
beats   ``librosa.beat.beat_track``. Solid on anything with a drummer or a
        click. Rubato, a free intro, or a big ritardando produce a grid that
        drifts against the record, and every bar number after the drift is off
        by however many beats it lost. Beat times are also quantised to the
        23.2 ms hop, so the printed tempo lands on discrete values — a true 120
        BPM reads as 117.5 (22 hops a beat rather than 21.5) — which is why the
        page says "estimated" and why nothing downstream computes anything from
        that number.

bars    Nothing here detects a downbeat directly — that is a research problem
        and the honest tools for it (madmom) are a hard Windows blocker and
        non-commercially licensed (DESIGN.md section 4). The bar PHASE is
        instead chosen as the offset whose beats carry the most onset energy
        AND catch the most chord changes, which is right most of the time and
        off by a beat or two when a song leans on the backbeat. A phase error
        shifts every bar line; it does not move the notes relative to each
        other.

key     Krumhansl-Kessler profile correlation over the mean chroma. A relative
        major/minor pair shares almost the same pitch content, so expect that
        confusion specifically (A minor read as C major). It only decides how
        accidentals are SPELLED and what the Nashville numbers are relative to,
        so being a third out costs spelling, not pitches.

chords  Beat-synchronous chroma against binary chord templates, smoothed with a
        Viterbi pass so the label stops flapping every beat. It hears pitch
        classes and nothing else, which means: no inversions (``C/E`` reads as
        ``C``), no distinction between a triad and its added-note relatives
        beyond the templates asked for, and a bass line that walks away from
        the root drags the label with it. Treat it as a good first guess that
        saves you the transcription, not as a transcription.

WHICH AUDIO IT LISTENS TO
-------------------------
``backing.wav`` first, because the vocal is the one part of the arrangement
that does NOT state the harmony — it decorates it, holds suspensions, and slides
between notes, all of which is poison to a chroma template. The full ``source.*``
mix is second choice, and a bare vocal stem is a last resort that will produce
nonsense chords (and says so, in the sheet's own header).
"""

from __future__ import annotations

import bisect
import json
import math
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Callable, Optional

from .paths import SongPaths, atomic_write_text, file_fingerprint, is_cache_fresh

__all__ = [
    "ANALYSIS_SR",
    "DEFAULT_BEATS_PER_BAR",
    "CHORD_VOCABULARIES",
    "ChordSpan",
    "KEY_PRIOR_BONUS",
    "MusicalContext",
    "analyse_harmony",
    "harmony_for_song",
    "pitch_class_name",
]

# --------------------------------------------------------------------------- #
# constants
# --------------------------------------------------------------------------- #

ANALYSIS_SR = 22050          # chroma does not care about anything above 11 kHz
HOP_LENGTH = 512             # 23.2 ms at 22.05 kHz
DEFAULT_BEATS_PER_BAR = 4

# Viterbi self-transition bonus, in the same units as the cosine similarity the
# templates score with (0..1). At 0.25 a chord has to beat the incumbent by a
# quarter of a full match to take over, which is what stops the label flapping
# between C and Am on every passing tone. Raised until a hand-checked verse
# stopped alternating; higher than ~0.4 starts swallowing real changes.
CHORD_SELF_TRANSITION = 0.25

# Emission score of the "no chord" state, and the one number here that was
# tuned against real output rather than reasoned about. At 0.58 — plausible,
# since an ambiguous beat scores about that — a whole 26-second verse of a test
# song came out as N.C.: a constant emission plus a self-transition bonus is an
# ABSORBING STATE, because the thing you have to beat to escape it never drops
# the way a real chord's score does when the harmony moves. Hence 0.45, and
# hence no self-transition bonus for it below. Silence is still caught, by the
# energy gate, which is the mechanism that should have been catching it all
# along.
NO_CHORD_SCORE = 0.45

# A beat quieter than this fraction of the song's median beat energy is silence
# (count-in, gap, fade), and silence has no chord however the chroma reads.
SILENT_BEAT_RATIO = 0.12

_PITCH_SHARP = ("C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B")
_PITCH_FLAT = ("C", "Db", "D", "Eb", "E", "F", "Gb", "G", "Ab", "A", "Bb", "B")

# Krumhansl & Kessler (1982) probe-tone profiles, major and minor.
KRUMHANSL_MAJOR = (6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88)
KRUMHANSL_MINOR = (6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17)

# Major keys spelled with flats, and their relative minors. Everything else gets
# sharps. This is the only thing the key estimate is load-bearing for.
_FLAT_MAJOR_TONICS = frozenset({5, 10, 3, 8, 1})     # F  Bb Eb Ab Db
_FLAT_MINOR_TONICS = frozenset({2, 7, 0, 5, 10})     # d  g  c  f  bb

# How much a chord that belongs to the estimated key has its score raised, in the
# same 0..1 cosine units. THIS IS A DELIBERATE BIAS AND IT HAS A COST.
#
# Measured on the five songs in songs/ that have a backing track: at 0.00 the
# share of chord TIME spent on chords that belong to the estimated key was 77%,
# 99%, 69%, 75%, 100%; at 0.06 it is 100% on all five, and the labels that moved
# are ones a musician can check. Stand By Me goes from "A, D♯m, F♯m, D, F♯, E"
# to "A, F♯m, D, E" — which is the song. Saving For Today loses a G♭m and an
# A♭m nobody plays, and lands on I-IV-V-vi.
#
# What it costs: a chord genuinely borrowed from outside the key — a minor iv, a
# secondary dominant — now has to beat its diatonic neighbour by this much, and
# some will not. And if the key estimate is wrong, this makes every chord wrong
# in the same direction rather than wrong at random, which is harder to spot.
# The page says "estimated" about both for exactly this reason.
KEY_PRIOR_BONUS = 0.06

# Triads on each scale degree, as {semitones above the tonic: quality}. The
# leading-tone diminished triad is absent because the vocabulary has no "dim";
# minor keys get their harmonic-minor V as well as the natural v, since pop
# songs in a minor key use both and the prior should not have to choose.
DIATONIC_MAJOR = {0: "maj", 2: "min", 4: "min", 5: "maj", 7: "maj", 9: "min"}
DIATONIC_MINOR = {0: "min", 3: "maj", 5: "min", 7: "min", 8: "maj", 10: "maj"}

# Chord templates as semitone sets over the root. Binary, deliberately: weighting
# the third and seventh is a tuning exercise with no ground truth to tune against
# here, and binary templates are the published baseline.
CHORD_VOCABULARIES: dict[str, tuple[tuple[str, tuple[int, ...]], ...]] = {
    "basic": (
        ("maj", (0, 4, 7)),
        ("min", (0, 3, 7)),
    ),
    "sevenths": (
        ("maj", (0, 4, 7)),
        ("min", (0, 3, 7)),
        ("7", (0, 4, 7, 10)),
        ("min7", (0, 3, 7, 10)),
        ("maj7", (0, 4, 7, 11)),
    ),
}

QUALITY_SUFFIX = {
    "maj": "",
    "min": "m",
    "7": "7",
    "min7": "m7",
    "maj7": "maj7",
}


def pitch_class_name(pitch_class: int, *, flats: bool = True, ascii_only: bool = False) -> str:
    """"B♭" or "A#", depending on the key the sheet is being spelled in."""
    name = (_PITCH_FLAT if flats else _PITCH_SHARP)[int(pitch_class) % 12]
    if not ascii_only:
        name = name.replace("#", "♯").replace("b", "♭")
    return name


# --------------------------------------------------------------------------- #
# chords
# --------------------------------------------------------------------------- #

@dataclass(frozen=True)
class ChordSpan:
    """One chord, held from ``startSeconds`` until ``endSeconds``.

    ``root`` is a pitch class 0-11, or -1 for "no chord" — silence, a drum fill,
    an intro nobody has played a pitch in yet.
    """

    startSeconds: float
    endSeconds: float
    root: int
    quality: str = "maj"
    confidence: float = 0.0

    @property
    def is_chord(self) -> bool:
        return self.root >= 0

    def label(self, *, flats: bool = True, ascii_only: bool = False) -> str:
        if not self.is_chord:
            return "N.C."
        return (pitch_class_name(self.root, flats=flats, ascii_only=ascii_only)
                + QUALITY_SUFFIX.get(self.quality, self.quality))

    def to_dict(self) -> dict[str, Any]:
        return {
            "startSeconds": round(self.startSeconds, 4),
            "endSeconds": round(self.endSeconds, 4),
            "root": int(self.root),
            "quality": self.quality,
            "confidence": round(float(self.confidence), 3),
        }

    @classmethod
    def from_dict(cls, d: dict[str, Any]) -> "ChordSpan":
        return cls(
            startSeconds=float(d["startSeconds"]),
            endSeconds=float(d["endSeconds"]),
            root=int(d.get("root", -1)),
            quality=d.get("quality", "maj"),
            confidence=float(d.get("confidence", 0.0)),
        )


# --------------------------------------------------------------------------- #
# musical context
# --------------------------------------------------------------------------- #

@dataclass
class MusicalContext:
    """Everything the sheet needs that the chart does not have.

    The beat list is the spine. Both directions of the seconds<->beats mapping
    interpolate BETWEEN tracked beats and extrapolate past either end with the
    period of the nearest pair, so a note in a lead-in before the first tracked
    beat still lands somewhere sensible instead of being clamped onto beat 0.
    """

    bpm: float = 0.0
    beats: list[float] = field(default_factory=list)
    beatsPerBar: int = DEFAULT_BEATS_PER_BAR
    firstDownbeat: int = 0            # index into `beats` of the first beat 1
    keyTonic: Optional[int] = None
    keyMode: Optional[str] = None     # "major" | "minor"
    keyConfidence: float = 0.0
    chords: list[ChordSpan] = field(default_factory=list)
    source: str = ""                  # the audio file this was measured from
    sourceIsVocalOnly: bool = False   # chords off a bare vocal are nonsense

    # ---------------------------------------------------------------- grid

    def has_grid(self) -> bool:
        """False when beat tracking gave up. The sheet then lays out in seconds."""
        return len(self.beats) >= 4

    def beat_period(self) -> float:
        if len(self.beats) >= 2:
            gaps = sorted(b - a for a, b in zip(self.beats, self.beats[1:]) if b > a)
            if gaps:
                return gaps[len(gaps) // 2]
        return 60.0 / self.bpm if self.bpm > 0 else 0.5

    def beat_at(self, seconds: float) -> float:
        """Fractional beat index at a time. Extrapolates off both ends."""
        beats = self.beats
        if not beats:
            return 0.0
        if len(beats) == 1:
            return (seconds - beats[0]) / self.beat_period()

        i = bisect.bisect_right(beats, seconds) - 1
        if i < 0:
            span = beats[1] - beats[0]
            return (seconds - beats[0]) / (span if span > 0 else self.beat_period())
        if i >= len(beats) - 1:
            span = beats[-1] - beats[-2]
            return (len(beats) - 1) + (seconds - beats[-1]) / (span if span > 0
                                                               else self.beat_period())
        span = beats[i + 1] - beats[i]
        return i + (seconds - beats[i]) / (span if span > 0 else self.beat_period())

    def time_of_beat(self, beat: float) -> float:
        """Inverse of beat_at(). Same extrapolation at both ends."""
        beats = self.beats
        if not beats:
            return float(beat) * self.beat_period()
        if len(beats) == 1:
            return beats[0] + float(beat) * self.beat_period()

        index = int(math.floor(beat))
        frac = float(beat) - index
        if index < 0:
            span = beats[1] - beats[0]
            return beats[0] + float(beat) * (span if span > 0 else self.beat_period())
        if index >= len(beats) - 1:
            span = beats[-1] - beats[-2]
            if span <= 0:
                span = self.beat_period()
            return beats[-1] + (float(beat) - (len(beats) - 1)) * span
        return beats[index] + frac * (beats[index + 1] - beats[index])

    def bar_at(self, seconds: float) -> int:
        """Bar index (0-based, counted from the first downbeat) containing a time."""
        offset = self.beat_at(seconds) - self.firstDownbeat
        return int(math.floor(offset / self.beatsPerBar))

    def bar_start_time(self, bar: int) -> float:
        return self.time_of_beat(self.firstDownbeat + bar * self.beatsPerBar)

    # ----------------------------------------------------------------- key

    def key_name(self, *, ascii_only: bool = False) -> Optional[str]:
        if self.keyTonic is None or self.keyMode is None:
            return None
        tonic = pitch_class_name(self.keyTonic, flats=self.uses_flats(),
                                 ascii_only=ascii_only)
        return f"{tonic} {self.keyMode}"

    def uses_flats(self) -> bool:
        """Whether to spell this key with flats. Sharps when nothing is known."""
        if self.keyTonic is None:
            return False
        if self.keyMode == "minor":
            return self.keyTonic in _FLAT_MINOR_TONICS
        return self.keyTonic in _FLAT_MAJOR_TONICS

    def tonic_midi_class(self) -> Optional[int]:
        return self.keyTonic

    # ------------------------------------------------------------- chords

    def chord_at(self, seconds: float) -> Optional[ChordSpan]:
        for span in self.chords:
            if span.startSeconds <= seconds < span.endSeconds:
                return span
        return None

    # ------------------------------------------------------- (de)serialise

    def to_dict(self) -> dict[str, Any]:
        return {
            "bpm": round(float(self.bpm), 3),
            "beatsPerBar": int(self.beatsPerBar),
            "firstDownbeat": int(self.firstDownbeat),
            "keyTonic": self.keyTonic,
            "keyMode": self.keyMode,
            "keyConfidence": round(float(self.keyConfidence), 4),
            "source": self.source,
            "sourceIsVocalOnly": bool(self.sourceIsVocalOnly),
            "beats": [round(float(b), 4) for b in self.beats],
            "chords": [c.to_dict() for c in self.chords],
        }

    @classmethod
    def from_dict(cls, d: dict[str, Any]) -> "MusicalContext":
        return cls(
            bpm=float(d.get("bpm", 0.0)),
            beats=[float(b) for b in (d.get("beats") or [])],
            beatsPerBar=int(d.get("beatsPerBar", DEFAULT_BEATS_PER_BAR)),
            firstDownbeat=int(d.get("firstDownbeat", 0)),
            keyTonic=d.get("keyTonic"),
            keyMode=d.get("keyMode"),
            keyConfidence=float(d.get("keyConfidence", 0.0)),
            chords=[ChordSpan.from_dict(c) for c in (d.get("chords") or [])],
            source=d.get("source", ""),
            sourceIsVocalOnly=bool(d.get("sourceIsVocalOnly", False)),
        )


# --------------------------------------------------------------------------- #
# analysis
# --------------------------------------------------------------------------- #

def analyse_harmony(
    audio_path: str | Path,
    *,
    beats_per_bar: int = DEFAULT_BEATS_PER_BAR,
    vocabulary: str = "basic",
    vocal_only: bool = False,
    progress: Optional[Callable[[str], None]] = None,
) -> MusicalContext:
    """Beat grid, bar phase, key and chords from one audio file.

    ~6-12 s for a four-minute song on a laptop CPU: the HPSS in
    ``librosa.effects.harmonic`` dominates, and it earns its keep — chroma taken
    straight off a mix with drums in it labels the snare as a chord change.
    """
    import librosa
    import numpy as np

    say = progress or (lambda _msg: None)
    path = Path(audio_path)

    say(f"harmony: reading {path.name} at {ANALYSIS_SR} Hz")
    y, sr = librosa.load(str(path), sr=ANALYSIS_SR, mono=True)
    if y.size == 0:
        raise ValueError(f"{path} decoded to zero samples")

    say("harmony: tracking beats")
    onset_env = librosa.onset.onset_strength(y=y, sr=sr, hop_length=HOP_LENGTH)
    tempo, beat_frames = librosa.beat.beat_track(
        onset_envelope=onset_env, sr=sr, hop_length=HOP_LENGTH, trim=False
    )
    bpm = float(np.atleast_1d(tempo)[0]) if np.size(tempo) else 0.0
    beat_frames = np.asarray(beat_frames, dtype=int)
    beat_times = librosa.frames_to_time(beat_frames, sr=sr, hop_length=HOP_LENGTH)

    context = MusicalContext(
        bpm=bpm,
        beats=[float(t) for t in beat_times],
        beatsPerBar=int(beats_per_bar),
        source=path.name,
        sourceIsVocalOnly=bool(vocal_only),
    )

    if len(beat_frames) < 4:
        # Nothing usable. The sheet falls back to a seconds grid rather than
        # inventing bar lines that are not there.
        say("harmony: beat tracking found no usable grid - the sheet will be timed, "
            "not barred")
        return context

    say("harmony: separating the harmonic part (HPSS)")
    y_harmonic = librosa.effects.harmonic(y, margin=3.0)

    say("harmony: chroma")
    chroma = librosa.feature.chroma_cqt(y=y_harmonic, sr=sr, hop_length=HOP_LENGTH,
                                        bins_per_octave=36)
    rms = librosa.feature.rms(y=y, hop_length=HOP_LENGTH)[0]

    tonic, mode, key_confidence = _estimate_key(np.asarray(chroma))
    context.keyTonic = tonic
    context.keyMode = mode
    context.keyConfidence = key_confidence
    say(f"harmony: key {context.key_name(ascii_only=True)} (r={key_confidence:.2f})")

    beat_chroma, beat_energy = _beat_sync(np.asarray(chroma), rms, beat_frames)
    templates, labels_meta = _template_matrix(vocabulary)
    prior = _key_prior(labels_meta, tonic, mode, KEY_PRIOR_BONUS)
    say(f"harmony: chords over {beat_chroma.shape[1]} beats "
        f"({len(labels_meta)} templates, {vocabulary}, key prior "
        f"{KEY_PRIOR_BONUS:+.2f})")
    states, scores = _decode_chords(beat_chroma, beat_energy, templates, prior=prior)

    context.chords = _merge_chord_runs(states, scores, labels_meta,
                                       [float(t) for t in beat_times])
    context.firstDownbeat = _downbeat_phase(onset_env, beat_frames, states,
                                            int(beats_per_bar))
    say(f"harmony: {bpm:.1f} BPM, bar 1 on tracked beat "
        f"{context.firstDownbeat + 1}, {len(context.chords)} chord span(s)")
    return context


# ------------------------------------------------------------------- internals

def _estimate_key(chroma) -> tuple[Optional[int], Optional[str], float]:
    """Krumhansl-Kessler correlation over the mean chroma. (tonic, mode, r)."""
    import numpy as np

    mean = np.asarray(chroma).mean(axis=1)
    if not np.any(mean > 0):
        return None, None, 0.0

    best = (None, None, -2.0)
    for mode, profile in (("major", KRUMHANSL_MAJOR), ("minor", KRUMHANSL_MINOR)):
        base = np.asarray(profile, dtype=float)
        for tonic in range(12):
            r = _pearson(mean, np.roll(base, tonic))
            if r > best[2]:
                best = (tonic, mode, r)
    return best[0], best[1], float(max(0.0, best[2]))


def _pearson(a, b) -> float:
    import numpy as np

    a = np.asarray(a, dtype=float) - float(np.mean(a))
    b = np.asarray(b, dtype=float) - float(np.mean(b))
    denominator = float(np.linalg.norm(a) * np.linalg.norm(b))
    return float(np.dot(a, b) / denominator) if denominator > 0 else 0.0


def _beat_sync(chroma, rms, beat_frames):
    """Median chroma and median RMS over each [beat, next beat) interval.

    Written out rather than using librosa.util.sync because sync's segment
    boundaries are off by one against the beat list — its first column is the
    material BEFORE the first beat — and a one-beat offset in a chord track is
    the kind of bug that looks like "the chord detector is just bad".
    """
    import numpy as np

    frames = np.asarray(beat_frames, dtype=int)
    n_frames = chroma.shape[1]
    out_chroma = np.zeros((12, max(0, len(frames) - 1)), dtype=float)
    out_energy = np.zeros(max(0, len(frames) - 1), dtype=float)

    for i in range(len(frames) - 1):
        lo = int(min(max(frames[i], 0), n_frames - 1))
        hi = int(min(max(frames[i + 1], lo + 1), n_frames))
        out_chroma[:, i] = np.median(chroma[:, lo:hi], axis=1)
        out_energy[i] = float(np.median(rms[lo:min(hi, len(rms))])) if lo < len(rms) else 0.0

    return out_chroma, out_energy


def diatonic_triads(tonic: int, mode: Optional[str]) -> set[tuple[int, str]]:
    """The (root, quality) pairs that belong to a key."""
    table = DIATONIC_MINOR if mode == "minor" else DIATONIC_MAJOR
    triads = {((int(tonic) + degree) % 12, quality) for degree, quality in table.items()}
    if mode == "minor":
        triads.add(((int(tonic) + 7) % 12, "maj"))      # harmonic-minor V
    return triads


def _key_prior(meta, tonic: Optional[int], mode: Optional[str], bonus: float):
    """A per-template score bonus for the chords that belong to the key."""
    import numpy as np

    prior = np.zeros(len(meta), dtype=float)
    if tonic is None or bonus <= 0.0:
        return prior
    belongs = diatonic_triads(tonic, mode)
    for row, (root, quality) in enumerate(meta):
        if (root, quality) in belongs:
            prior[row] = bonus
    return prior


def _template_matrix(vocabulary: str):
    """(k, 12) L2-normalised templates, plus the (root, quality) each row means."""
    import numpy as np

    qualities = CHORD_VOCABULARIES.get(vocabulary) or CHORD_VOCABULARIES["basic"]
    rows: list[list[float]] = []
    meta: list[tuple[int, str]] = []
    for root in range(12):
        for name, intervals in qualities:
            vector = [0.0] * 12
            for interval in intervals:
                vector[(root + interval) % 12] = 1.0
            rows.append(vector)
            meta.append((root, name))

    matrix = np.asarray(rows, dtype=float)
    norms = np.linalg.norm(matrix, axis=1, keepdims=True)
    norms[norms == 0] = 1.0
    return matrix / norms, meta


def _decode_chords(beat_chroma, beat_energy, templates, *, prior=None):
    """Viterbi over the templates plus a no-chord state. (states, scores).

    `prior` is an optional per-template score offset — see KEY_PRIOR_BONUS. It
    is added to the emission, so it can only decide a near-tie; a chord the
    chroma states clearly still wins.
    """
    import numpy as np

    n_beats = beat_chroma.shape[1]
    n_templates = templates.shape[0]
    if n_beats == 0:
        return [], []

    columns = np.asarray(beat_chroma, dtype=float)
    norms = np.linalg.norm(columns, axis=0, keepdims=True)
    norms[norms == 0] = 1.0
    similarity = templates @ (columns / norms)          # (k, n) cosine, 0..1
    if prior is not None:
        similarity = similarity + np.asarray(prior, dtype=float)[:, None]

    emission = np.vstack([similarity, np.full((1, n_beats), NO_CHORD_SCORE)])

    # Silence is not a chord, whatever the normalised chroma says about it.
    energy = np.asarray(beat_energy, dtype=float)
    median_energy = float(np.median(energy[energy > 0])) if np.any(energy > 0) else 0.0
    if median_energy > 0:
        silent = energy < SILENT_BEAT_RATIO * median_energy
        emission[:n_templates, silent] = 0.0
        emission[n_templates, silent] = 1.0

    n_states = emission.shape[0]
    # Every chord is sticky; "no chord" is not. See NO_CHORD_SCORE.
    stickiness = np.full(n_states, CHORD_SELF_TRANSITION)
    stickiness[n_templates] = 0.0

    back = np.zeros((n_beats, n_states), dtype=int)
    score = emission[:, 0].copy()

    for t in range(1, n_beats):
        best_any = int(np.argmax(score))
        best_value = float(score[best_any])
        stay = score + stickiness
        take_stay = stay >= best_value
        back[t] = np.where(take_stay, np.arange(n_states), best_any)
        score = emission[:, t] + np.where(take_stay, stay, best_value)

    path = [0] * n_beats
    path[-1] = int(np.argmax(score))
    for t in range(n_beats - 1, 0, -1):
        path[t - 1] = int(back[t][path[t]])

    chosen = [int(s) for s in path]
    confidences = [float(emission[s, t]) for t, s in enumerate(chosen)]
    return chosen, confidences


def _merge_chord_runs(states, scores, meta, beat_times) -> list[ChordSpan]:
    """Runs of the same state become one span, [beat i, beat j)."""
    if not states:
        return []

    n_templates = len(meta)
    spans: list[ChordSpan] = []
    run_start = 0
    for i in range(1, len(states) + 1):
        if i < len(states) and states[i] == states[run_start]:
            continue

        state = states[run_start]
        root, quality = meta[state] if state < n_templates else (-1, "none")
        start = beat_times[run_start] if run_start < len(beat_times) else beat_times[-1]
        end = beat_times[i] if i < len(beat_times) else beat_times[-1]
        run = scores[run_start:i] or [0.0]
        if end > start:
            spans.append(ChordSpan(startSeconds=float(start), endSeconds=float(end),
                                   root=int(root), quality=quality,
                                   confidence=sum(run) / len(run)))
        run_start = i

    return spans


def _downbeat_phase(onset_env, beat_frames, states, beats_per_bar: int) -> int:
    """Which tracked beat is a bar 1.

    Two weak signals, added: downbeats are usually the loudest beat in the bar,
    and chords usually change on them. Either alone gets fooled — a backbeat
    snare beats the kick on onset strength, and a song that changes chord every
    two bars gives the chord signal almost nothing to work with — and they fail
    on different material, which is the entire argument for using both.
    """
    import numpy as np

    if beats_per_bar <= 1 or len(beat_frames) < beats_per_bar:
        return 0

    env = np.asarray(onset_env, dtype=float)
    frames = np.clip(np.asarray(beat_frames, dtype=int), 0, len(env) - 1)
    strength = env[frames]

    changes = np.zeros(len(states), dtype=float)
    for i in range(1, len(states)):
        if states[i] != states[i - 1]:
            changes[i] = 1.0

    best_phase, best_score = 0, -1.0
    for phase in range(beats_per_bar):
        picked = strength[phase::beats_per_bar]
        loudness = float(np.mean(picked)) if picked.size else 0.0
        hit = changes[phase::beats_per_bar]
        change_rate = float(np.mean(hit)) if hit.size else 0.0
        # Normalise each term by its own scale so neither can dominate purely
        # because of units.
        loud_norm = loudness / (float(np.mean(strength)) or 1.0)
        change_norm = change_rate / (float(np.mean(changes)) or 1.0)
        score = 0.5 * loud_norm + 0.5 * change_norm
        if score > best_score:
            best_phase, best_score = phase, score

    return best_phase


# --------------------------------------------------------------------------- #
# per-song entry point, with the cache
# --------------------------------------------------------------------------- #

def harmony_source_audio(song: SongPaths) -> tuple[Optional[Path], bool]:
    """The best audio in a song folder to read harmony from. (path, vocalOnly)."""
    if song.backing_wav.exists():
        return song.backing_wav, False
    source = song.source()
    if source is not None:
        return source, False
    if song.vocals_wav.exists():
        return song.vocals_wav, True
    return None, False


def harmony_for_song(
    song: SongPaths,
    *,
    force: bool = False,
    beats_per_bar: int = DEFAULT_BEATS_PER_BAR,
    vocabulary: str = "basic",
    progress: Optional[Callable[[str], None]] = None,
) -> Optional[MusicalContext]:
    """Cached analyse_harmony() for a song folder. None when there is no audio.

    Cache invalidation follows the rest of the pipeline: mtime ordering AND a
    size+mtime fingerprint (paths.py explains why ordering alone is not enough),
    plus the analysis parameters, since a chart asked for in 3/4 must not be
    served a 4/4 grid off the disk.
    """
    say = progress or (lambda _msg: None)
    audio, vocal_only = harmony_source_audio(song)
    if audio is None:
        return None

    params = {
        "beatsPerBar": int(beats_per_bar),
        "vocabulary": vocabulary,
        "audio": audio.name,
        "fingerprint": file_fingerprint(audio),
        "sr": ANALYSIS_SR,
        "hop": HOP_LENGTH,
    }
    cache = song.harmony_json

    if not force and is_cache_fresh(cache, audio):
        try:
            stored = json.loads(cache.read_text(encoding="utf-8"))
            if stored.get("params") == params:
                say(f"harmony: cache hit ({cache.name})")
                return MusicalContext.from_dict(stored["context"])
        except (OSError, ValueError, KeyError):
            pass    # a corrupt cache is a rebuild, never a failure

    context = analyse_harmony(audio, beats_per_bar=beats_per_bar,
                              vocabulary=vocabulary, vocal_only=vocal_only,
                              progress=say)
    atomic_write_text(
        cache,
        json.dumps({"params": params, "context": context.to_dict()},
                   indent=2, ensure_ascii=False, allow_nan=False) + "\n",
    )
    return context
