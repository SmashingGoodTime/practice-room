"""Tests for the beat / key / chord estimates behind the printable chart.

The three that have already caught a real bug, or would have:

  * **The beat-synchronous chroma must not be off by one.** librosa.util.sync's
    first column is the material BEFORE the first beat, so the obvious
    implementation labels every beat with the chord of the one before it — a
    failure that looks exactly like "the chord detector is just bad".
  * **"No chord" must not be an absorbing state.** It has a constant emission
    score, so with a self-transition bonus it can never be beaten once entered,
    and a whole verse comes out blank. That shipped in the first draft and cost
    26 seconds of a test song.
  * **Bar phase.** Getting it wrong shifts every bar line on the page.
"""

from __future__ import annotations

import json
import math

import numpy as np
import pytest

from practicechart.harmony import (
    ANALYSIS_SR,
    KEY_PRIOR_BONUS,
    ChordSpan,
    MusicalContext,
    _beat_sync,
    _decode_chords,
    _downbeat_phase,
    _estimate_key,
    _key_prior,
    _merge_chord_runs,
    _template_matrix,
    analyse_harmony,
    diatonic_triads,
    harmony_for_song,
)
from practicechart.paths import SongPaths


# ---------------------------------------------------------------------------
# the seconds <-> beats mapping
# ---------------------------------------------------------------------------

def metronome(bpm: float = 120.0, beats: int = 16, **kwargs) -> MusicalContext:
    period = 60.0 / bpm
    return MusicalContext(bpm=bpm, beats=[i * period for i in range(beats)], **kwargs)


def test_beat_and_time_are_inverses_on_the_tracked_range():
    context = metronome()
    for beat in (0.0, 1.0, 3.5, 7.25, 15.0):
        assert context.beat_at(context.time_of_beat(beat)) == pytest.approx(beat)


def test_a_note_before_the_first_tracked_beat_extrapolates_backwards():
    """A lead-in must land somewhere sensible, not clamp onto beat 0 with
    everything else that happened before the grid started."""
    context = metronome()
    assert context.beat_at(-0.5) == pytest.approx(-1.0)
    assert context.time_of_beat(-2.0) == pytest.approx(-1.0)


def test_past_the_last_tracked_beat_extrapolates_forwards():
    context = metronome(beats=8)          # last beat at 3.5 s
    assert context.beat_at(4.0) == pytest.approx(8.0)


def test_the_grid_follows_a_tempo_that_drifts():
    """Interpolation is between tracked beats, so a slowing song stays in time."""
    context = MusicalContext(bpm=100.0, beats=[0.0, 0.5, 1.1, 1.8, 2.6])
    assert context.beat_at(0.8) == pytest.approx(1.5)
    assert context.time_of_beat(2.5) == pytest.approx(1.45)


def test_bars_are_counted_from_the_downbeat_not_from_the_first_beat():
    context = metronome(beats=32, beatsPerBar=4, firstDownbeat=2)
    assert context.bar_start_time(0) == pytest.approx(1.0)      # beat index 2
    assert context.bar_at(1.0) == 0
    assert context.bar_at(2.9) == 0
    assert context.bar_at(3.1) == 1


def test_no_grid_when_beat_tracking_gave_up():
    assert not MusicalContext(beats=[0.0, 0.5]).has_grid()
    assert metronome().has_grid()


# ---------------------------------------------------------------------------
# spelling
# ---------------------------------------------------------------------------

@pytest.mark.parametrize("tonic,mode,expected", [
    (0, "major", "C major"),
    (5, "major", "F major"),          # flat key
    (6, "major", "F♯ major"),         # sharp key
    (2, "minor", "D minor"),          # flat key, relative of F
    (9, "minor", "A minor"),
])
def test_key_names_are_spelled_the_way_the_key_is_written(tonic, mode, expected):
    assert MusicalContext(keyTonic=tonic, keyMode=mode).key_name() == expected


def test_chord_labels_cover_the_vocabulary_and_the_silence():
    flat = dict(flats=True)
    assert ChordSpan(0, 1, 10, "maj").label(**flat) == "B♭"
    assert ChordSpan(0, 1, 10, "min").label(**flat) == "B♭m"
    assert ChordSpan(0, 1, 10, "7").label(**flat) == "B♭7"
    assert ChordSpan(0, 1, 10, "min7").label(**flat) == "B♭m7"
    assert ChordSpan(0, 1, 10, "maj").label(flats=False) == "A♯"
    assert ChordSpan(0, 1, 10, "maj").label(flats=True, ascii_only=True) == "Bb"
    assert ChordSpan(0, 1, -1, "none").label() == "N.C."


def test_the_cache_round_trips_through_json():
    context = metronome(beats=8, firstDownbeat=1, keyTonic=7, keyMode="major",
                        chords=[ChordSpan(0.0, 2.0, 7, "maj", 0.8)], source="backing.wav")
    restored = MusicalContext.from_dict(json.loads(json.dumps(context.to_dict())))
    assert restored.beats == pytest.approx(context.beats)
    assert restored.firstDownbeat == 1
    assert restored.key_name() == "G major"
    assert restored.chords[0].label() == "G"


# ---------------------------------------------------------------------------
# key estimation
# ---------------------------------------------------------------------------

def test_a_c_major_chroma_reads_as_c_major():
    chroma = np.zeros((12, 40))
    for pitch_class, weight in ((0, 1.0), (4, 0.7), (7, 0.9), (2, 0.4), (5, 0.5),
                                (9, 0.4), (11, 0.3)):
        chroma[pitch_class, :] = weight
    tonic, mode, r = _estimate_key(chroma)
    assert (tonic, mode) == (0, "major")
    assert r > 0.7


def test_silence_has_no_key_rather_than_a_confident_one():
    assert _estimate_key(np.zeros((12, 10))) == (None, None, 0.0)


# ---------------------------------------------------------------------------
# beat-synchronous chroma
# ---------------------------------------------------------------------------

def test_a_beat_is_labelled_with_its_own_material_not_the_previous_beat():
    chroma = np.zeros((12, 20))
    chroma[0, 0:10] = 1.0            # beat 0: a C
    chroma[7, 10:20] = 1.0           # beat 1: a G
    rms = np.ones(20)

    beat_chroma, beat_energy = _beat_sync(chroma, rms, np.array([0, 10, 20]))

    assert beat_chroma.shape == (12, 2)
    assert beat_chroma[0, 0] == 1.0 and beat_chroma[7, 0] == 0.0
    assert beat_chroma[7, 1] == 1.0 and beat_chroma[0, 1] == 0.0
    assert beat_energy == pytest.approx([1.0, 1.0])


# ---------------------------------------------------------------------------
# chord decoding
# ---------------------------------------------------------------------------

def triad(*pitch_classes) -> np.ndarray:
    column = np.zeros(12)
    for pitch_class in pitch_classes:
        column[pitch_class] = 1.0
    return column


def labels_of(states, meta):
    return [meta[s] if s < len(meta) else (-1, "none") for s in states]


def test_a_clean_two_chord_progression_decodes_to_those_two_chords():
    templates, meta = _template_matrix("basic")
    chroma = np.column_stack([triad(0, 4, 7)] * 8 + [triad(7, 11, 2)] * 8)
    states, _scores = _decode_chords(chroma, np.ones(16), templates)

    labelled = labels_of(states, meta)
    assert labelled[:8] == [(0, "maj")] * 8
    assert labelled[8:] == [(7, "maj")] * 8


def test_minor_is_not_read_as_its_relative_major():
    templates, meta = _template_matrix("basic")
    chroma = np.column_stack([triad(9, 0, 4)] * 8)          # A minor
    states, _ = _decode_chords(chroma, np.ones(8), templates)
    assert labels_of(states, meta) == [(9, "min")] * 8


def test_sevenths_are_only_available_when_asked_for():
    basic, basic_meta = _template_matrix("basic")
    rich, rich_meta = _template_matrix("sevenths")
    assert len(basic_meta) == 24 and len(rich_meta) == 60
    assert basic.shape == (24, 12) and rich.shape == (60, 12)

    chroma = np.column_stack([triad(0, 4, 7, 10)] * 6)      # C7
    states, _ = _decode_chords(chroma, np.ones(6), rich)
    assert labels_of(states, rich_meta)[0] == (0, "7")

    states, _ = _decode_chords(chroma, np.ones(6), basic)
    assert labels_of(states, basic_meta)[0][1] == "maj"     # the nearest it has


def test_a_silent_beat_gets_no_chord_however_the_chroma_reads():
    templates, meta = _template_matrix("basic")
    chroma = np.column_stack([triad(0, 4, 7)] * 8)
    energy = np.array([1.0] * 4 + [0.0] * 4)
    states, _ = _decode_chords(chroma, energy, templates)

    labelled = labels_of(states, meta)
    assert labelled[:4] == [(0, "maj")] * 4
    assert labelled[4:] == [(-1, "none")] * 4


def test_no_chord_is_not_an_absorbing_state():
    """The regression that cost a whole verse: silence, then a clear chord.

    With a constant emission AND a self-transition bonus, nothing a real chord
    can score is enough to escape, and every beat after the first quiet one
    comes out blank.
    """
    templates, meta = _template_matrix("basic")
    chroma = np.column_stack([np.zeros(12)] * 4 + [triad(5, 9, 0)] * 12)
    energy = np.array([0.0] * 4 + [1.0] * 12)
    states, _ = _decode_chords(chroma, energy, templates)

    assert labels_of(states, meta)[6:] == [(5, "maj")] * 10


def test_runs_of_one_chord_merge_into_one_span():
    templates, meta = _template_matrix("basic")
    beats = [0.0, 0.5, 1.0, 1.5, 2.0]
    states = [0, 0, 3, 3]
    spans = _merge_chord_runs(states, [0.8] * 4, meta, beats)

    assert len(spans) == 2
    assert spans[0].startSeconds == 0.0 and spans[0].endSeconds == 1.0
    assert spans[1].startSeconds == 1.0 and spans[1].endSeconds == 2.0


# ---------------------------------------------------------------------------
# the key prior
# ---------------------------------------------------------------------------

def test_the_triads_of_a_key_are_the_ones_the_key_has():
    assert diatonic_triads(0, "major") == {
        (0, "maj"), (2, "min"), (4, "min"), (5, "maj"), (7, "maj"), (9, "min"),
    }


def test_a_minor_key_keeps_both_its_fifth_degrees():
    """Pop songs in a minor key use the natural v and the harmonic-minor V, and
    a prior that had to pick one would fight half of them."""
    triads = diatonic_triads(9, "minor")             # A minor
    assert (4, "min") in triads and (4, "maj") in triads
    assert (0, "maj") in triads                      # III = C


def test_the_prior_tips_a_near_tie_towards_the_key():
    templates, meta = _template_matrix("basic")
    prior = _key_prior(meta, 0, "major", KEY_PRIOR_BONUS)

    # D flat major stated slightly louder than C major, in a song whose key came
    # out as C: close enough that the key should decide it.
    column = np.zeros(12)
    for pitch_class in (0, 4, 7):
        column[pitch_class] = 0.95
    for pitch_class in (1, 5, 8):
        column[pitch_class] = 1.0
    chroma = np.column_stack([column] * 8)

    plain, _ = _decode_chords(chroma, np.ones(8), templates)
    keyed, _ = _decode_chords(chroma, np.ones(8), templates, prior=prior)
    assert meta[plain[0]] == (1, "maj")
    assert meta[keyed[0]] == (0, "maj")


def test_the_prior_cannot_overrule_a_chord_that_is_actually_being_played():
    """It is a tie-break, not a filter: a borrowed chord that is clearly stated
    has to survive, or the page would only ever show the six diatonic triads."""
    templates, meta = _template_matrix("basic")
    prior = _key_prior(meta, 0, "major", KEY_PRIOR_BONUS)
    chroma = np.column_stack([triad(1, 5, 8)] * 8)   # a plain D flat, in C major
    states, _ = _decode_chords(chroma, np.ones(8), templates, prior=prior)
    assert meta[states[0]] == (1, "maj")


def test_no_key_means_no_prior():
    templates, meta = _template_matrix("basic")
    assert not _key_prior(meta, None, None, KEY_PRIOR_BONUS).any()


# ---------------------------------------------------------------------------
# bar phase
# ---------------------------------------------------------------------------

def test_the_loudest_beat_of_each_bar_is_taken_for_the_downbeat():
    onset = np.zeros(100)
    beat_frames = np.arange(0, 100, 10)          # ten beats
    for index in range(2, len(beat_frames), 4):  # phase 2 is the loud one
        onset[beat_frames[index]] = 5.0
    onset[onset == 0] = 1.0

    assert _downbeat_phase(onset, beat_frames, [0] * 9, 4) == 2


def test_chord_changes_break_a_tie_on_loudness():
    onset = np.ones(100)
    beat_frames = np.arange(0, 100, 10)
    states = [0, 0, 0, 1, 1, 1, 1, 2, 2]         # changes at beats 3 and 7
    assert _downbeat_phase(onset, beat_frames, states, 4) == 3


# ---------------------------------------------------------------------------
# end to end, on audio this test makes itself
# ---------------------------------------------------------------------------

def write_wav(path, seconds=8.0, bpm=120.0, sr=ANALYSIS_SR):
    """A metronomic I-IV vamp: a click on every beat, a triad under each bar."""
    import soundfile

    total = int(seconds * sr)
    audio = np.zeros(total, dtype=np.float32)
    beat = 60.0 / bpm

    for index in range(int(seconds / beat)):
        start = int(index * beat * sr)
        click = np.exp(-np.linspace(0, 40, int(0.03 * sr)))
        audio[start:start + len(click)] += 0.6 * click * np.sin(
            2 * np.pi * 2000 * np.arange(len(click)) / sr)

    def tone(midi, start, length):
        frequency = 440.0 * 2 ** ((midi - 69) / 12)
        span = np.arange(int(length * sr)) / sr
        wave = 0.25 * np.sin(2 * np.pi * frequency * span)
        offset = int(start * sr)
        audio[offset:offset + len(wave)] += wave.astype(np.float32)

    bar = beat * 4
    for index in range(int(seconds / bar)):
        root = 60 if index % 2 == 0 else 65          # C major, then F major
        for interval in (0, 4, 7):
            tone(root + interval, index * bar, bar)

    soundfile.write(path, audio, sr)
    return path


def test_analyse_harmony_hears_a_synthetic_vamp(tmp_path):
    context = analyse_harmony(write_wav(tmp_path / "backing.wav"), progress=None)

    # Beat times are quantised to the 23.2 ms analysis hop, so a true 120 comes
    # back as 117.5 (22 frames a beat rather than 21.5). Anything inside a few
    # BPM of the truth is the grid working; this is not a tuning knob.
    assert context.bpm == pytest.approx(120.0, abs=4.0)
    assert context.has_grid()
    assert 60.0 / np.median(np.diff(context.beats)) == pytest.approx(120.0, abs=4.0)

    labels = {span.label(flats=False) for span in context.chords if span.is_chord}
    assert {"C", "F"} <= labels


def test_harmony_for_song_caches_and_re_uses(tmp_path):
    song = SongPaths(tmp_path).ensure_dirs()
    write_wav(song.backing_wav)

    first = harmony_for_song(song)
    assert song.harmony_json.exists()

    stored = json.loads(song.harmony_json.read_text(encoding="utf-8"))
    assert stored["params"]["audio"] == "backing.wav"

    # A second call must come off the disk rather than re-analysing: the file
    # is not rewritten, and the beats come back at the cache's own precision.
    stamp = song.harmony_json.stat().st_mtime_ns
    again = harmony_for_song(song)
    assert song.harmony_json.stat().st_mtime_ns == stamp
    assert again.beats == pytest.approx(first.beats, abs=1e-3)

    # Asking for a different metre must NOT be served the cached 4/4 grid.
    waltz = harmony_for_song(song, beats_per_bar=3)
    assert waltz.beatsPerBar == 3


def test_no_audio_in_the_folder_is_not_an_error(tmp_path):
    song = SongPaths(tmp_path).ensure_dirs()
    assert harmony_for_song(song) is None
