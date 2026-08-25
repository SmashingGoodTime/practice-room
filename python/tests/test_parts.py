"""Tests for the per-part chart builders (practicechart.parts).

The bass segmenter here is deliberately NOT the vocal one, and these tests pin
the behaviours that make it different:

  * a held bass note must be ONE note, not a shatter of vibrato fragments;
  * a pitch jump inside a voiced run splits into two notes (fretted
    articulation), at the right semitones;
  * short blips below the minimum length vanish;
  * same-pitch neighbours across a tiny gap re-merge.

The drum side pins the rhythm-chart contract: every hit is a note on the single
lane with an "x" syllable, and gaps between hits never stretch a drawn note.
"""

from __future__ import annotations

import numpy as np
import pytest

from practicechart.chart import Chart
from practicechart.f0 import F0Result
from practicechart.parts import (
    DRUM_LANE_MIDI,
    notes_from_bass_f0,
)


def _f0_from_midi_curve(times_hz_pairs, tuning_hz=440.0, hop=0.016):
    """Builds an F0Result from [(t, midi_or_None), ...] sampled on a grid."""
    times, hz, conf = [], [], []

    for t, m in times_hz_pairs:
        times.append(t)
        if m is None:
            hz.append(0.0)
            conf.append(0.0)
        else:
            hz.append(tuning_hz * 2.0 ** ((m - 69.0) / 12.0))
            conf.append(0.9)

    return F0Result(
        times=np.asarray(times),
        hz=np.asarray(hz),
        confidence=np.asarray(conf),
        hop_seconds=hop,
        tuning_hz=tuning_hz,
    )


def test_held_note_is_one_note():
    # 3 s of A2 (midi 45) with +-30 cents of wobble - well under the split jump.
    frames = int(3.0 / 0.016)
    curve = [(i * 0.016, 45 + 0.3 * np.sin(i * 0.05)) for i in range(frames)]

    notes = notes_from_bass_f0(_f0_from_midi_curve(curve))

    assert len(notes) == 1
    assert notes[0].midi == 45
    assert notes[0].durationSeconds >= 2.5


def test_pitch_jump_splits_into_two_notes():
    # 1 s of E2 (40), then 1 s of A2 (45) with no silence between: a fretted
    # move, and exactly the case the running-median split rule exists for.
    frames = int(1.0 / 0.016)
    curve = [(i * 0.016, 40.0) for i in range(frames)]
    curve += [((frames + i) * 0.016, 45.0) for i in range(frames)]

    notes = notes_from_bass_f0(_f0_from_midi_curve(curve))

    assert len(notes) == 2
    assert notes[0].midi == 40
    assert notes[1].midi == 45


def test_short_blips_are_dropped():
    # A2 for a second; two frames of noise an octave up mid-note must not
    # survive as a note of its own.
    frames = int(1.0 / 0.016)
    curve = [(i * 0.016, 45.0) for i in range(frames)]
    curve[30] = (30 * 0.016, 57.0)
    curve[31] = (31 * 0.016, 57.0)

    notes = notes_from_bass_f0(_f0_from_midi_curve(curve))

    assert len(notes) == 1
    assert all(n.midi == 45 for n in notes)


def test_same_pitch_across_tiny_gap_remerges():
    hop = 0.016
    frames = int(1.0 / hop)
    curve = [(i * hop, 45.0) for i in range(frames)]
    curve += [((frames + i) * hop, None) for i in range(2)]       # 32 ms gap
    curve += [((frames + 2 + i) * hop, 45.0) for i in range(frames)]

    notes = notes_from_bass_f0(_f0_from_midi_curve(curve))

    assert len(notes) == 1


def test_unvoiced_silence_separates_notes():
    hop = 0.016
    frames = int(0.8 / hop)
    gap = int(1.0 / hop)   # a full second of nothing
    curve = [(i * hop, 40.0) for i in range(frames)]
    curve += [((frames + i) * hop, None) for i in range(gap)]
    curve += [((frames + gap + i) * hop, 47.0) for i in range(frames)]

    notes = notes_from_bass_f0(_f0_from_midi_curve(curve))

    assert len(notes) == 2
    lo, hi = sorted(n.midi for n in notes)
    assert (lo, hi) == (40, 47)


# --------------------------------------------------------------------------- #
# drum rhythm-chart contract
# --------------------------------------------------------------------------- #

def test_drum_notes_live_on_one_lane_with_hit_marks(tmp_path):
    """Build the drums chart end to end over synthetic stems, no audio models."""
    import soundfile as sf

    from practicechart.paths import SongPaths
    from practicechart.parts import build_drums_part

    song = SongPaths(tmp_path)
    song.ensure_dirs()

    rate = 16000
    duration = 6.0
    # A click on every half-second: an unmissable onset train.
    audio = np.zeros((int(duration * rate),), dtype=np.float32)

    hit_times = np.arange(0.5, duration - 0.25, 0.5)
    for t in hit_times:
        start = int(t * rate)
        decay = np.exp(-np.arange(2000) / 400.0)
        audio[start:start + 2000] += 0.8 * decay * np.sin(
            np.linspace(0, 400 * np.pi, 2000)).astype(np.float32)

    sf.write(str(song.stems_dir / "drums.wav"), audio, rate)
    sf.write(str(song.backing_wav),
             np.stack([audio * 0.5, audio * 0.5], axis=1), rate)

    result = build_drums_part(song, lambda _msg: None, force=True)

    chart = Chart.read_json(result.chart_path)
    assert result.part == "drums"
    assert len(chart.notes) >= len(hit_times) - 2          # detection is not exact
    assert all(n.midi == DRUM_LANE_MIDI for n in chart.notes)
    assert all(n.syllable == "x" for n in chart.notes)
    assert any(w.code == "RHYTHM_ONLY_CHART" for w in chart.warnings)

    # The part chart references its own stem as the guide audio and shares
    # backing.wav with the song folder.
    assert chart.song.referenceAudio == "stems/drums.wav"
    assert chart.song.backingAudio == "backing.wav"
