"""Tests for the printable practice chart (leadsheet.py).

Three things here are worth breaking a build over:

  * **Bar lines line up.** Every row of a system — bar numbers, chords, melody,
    lyrics — must put its ``|`` in the same columns. That single property is
    what makes the page readable; lose it and the file is noise that still
    looks plausible in a diff.
  * **Nothing is silently dropped.** A note that does not fit is a note the
    student will not practise, and the failure is invisible on the page.
  * **Middle C is C3**, the same as the app (src/ui/NoteNaming.h). The Python
    CLI's own ``inspect`` says C4, so an octave disagreement is one careless
    import away, and it renames every note on the page.
"""

from __future__ import annotations

import pytest

from practicechart.chart import Chart, Note, Phrase, Song
from practicechart.harmony import ChordSpan, MusicalContext
from practicechart.leadsheet import (
    SheetOptions,
    note_name,
    render_sheet,
    sheet_path_for,
)


# ---------------------------------------------------------------------------
# fixtures
# ---------------------------------------------------------------------------

def make_chart(notes, *, duration=32.0, title="Test Song") -> Chart:
    chart = Chart(song=Song(id="test-song", title=title, durationSeconds=duration))
    chart.phrases = [Phrase(id=0, startSeconds=0.0, endSeconds=duration)]
    for index, spec in enumerate(notes):
        start, length, midi = spec[:3]
        syllable = spec[3] if len(spec) > 3 else None
        role = spec[4] if len(spec) > 4 else "none"
        chart.notes.append(Note(id=index, startSeconds=start, durationSeconds=length,
                                midi=midi, syllable=syllable, syllableRole=role,
                                phraseId=0))
    chart.rebuild_phrase_note_ids()
    return chart


def make_context(*, bpm=120.0, beats=32, first_downbeat=0, chords=(),
                 tonic=0, mode="major") -> MusicalContext:
    """A metronomic grid: 120 BPM, so one beat is 0.5 s and one 4/4 bar is 2 s."""
    period = 60.0 / bpm
    return MusicalContext(
        bpm=bpm,
        beats=[i * period for i in range(beats)],
        beatsPerBar=4,
        firstDownbeat=first_downbeat,
        keyTonic=tonic,
        keyMode=mode,
        keyConfidence=0.9,
        chords=[ChordSpan(startSeconds=s, endSeconds=e, root=r, quality=q)
                for s, e, r, q in chords],
        source="backing.wav",
    )


def system_lines(text: str, width: int = 96) -> list[list[str]]:
    """The body's systems, as groups of consecutive rendered rows.

    Deliberately does not go looking for '|' anywhere in the file: the legend
    draws a sample bar too, and a test that scraped that would pass while the
    music was unreadable.
    """
    lines = text.splitlines()
    rules = [i for i, line in enumerate(lines) if line == "═" * width]
    start = rules[1] + 1 if len(rules) > 1 else 0
    end = next((i for i in range(start, len(lines)) if lines[i] == "─" * width),
               len(lines))

    groups: list[list[str]] = []
    current: list[str] = []
    for line in lines[start:end]:
        if "|" in line:
            current.append(line)
        elif current:
            groups.append(current)
            current = []
    if current:
        groups.append(current)
    return groups


def bar_columns(line: str) -> list[int]:
    return [i for i, character in enumerate(line) if character == "|"]


# ---------------------------------------------------------------------------
# note naming
# ---------------------------------------------------------------------------

def test_middle_c_is_c3_like_the_app_not_c4_like_the_cli():
    assert note_name(60) == "C3"
    assert note_name(72) == "C4"
    assert note_name(21) == "A-1"          # the bottom of a piano, not a crash


def test_accidentals_follow_the_key():
    assert note_name(61, flats=False) == "C♯3"
    assert note_name(61, flats=True) == "D♭3"
    assert note_name(61, flats=True, ascii_only=True) == "Db3"


def test_octaves_can_be_dropped():
    assert note_name(65, octaves=False) == "F"


def test_solfege_and_nashville_are_relative_to_the_tonic():
    assert note_name(67, naming="solfege", tonic=0) == "sol"
    assert note_name(67, naming="nashville", tonic=0) == "5"
    # Same degree, different key: transposition invariance is the whole point.
    assert note_name(72, naming="nashville", tonic=5) == "5"


def test_relative_naming_falls_back_to_letters_without_a_key():
    """A movable-do syllable with nothing to move it to would be a fiction."""
    chart = make_chart([(0.0, 0.5, 60)])
    body = "\n".join("\n".join(g) for g in system_lines(
        render_sheet(chart, None, SheetOptions(naming="solfege"))))
    assert "C3" in body
    assert "do" not in body


def test_sheet_path_sits_next_to_the_chart_it_describes():
    assert sheet_path_for("songs/x/chart.json").name == "chart.sheet.txt"
    assert sheet_path_for("songs/x/chart-bass.json").name == "chart-bass.sheet.txt"


# ---------------------------------------------------------------------------
# layout invariants
# ---------------------------------------------------------------------------

def test_every_row_of_a_system_puts_its_bar_lines_in_the_same_columns():
    chart = make_chart([
        (0.0, 0.5, 60, "one"), (0.5, 0.5, 62, "two"), (1.0, 0.5, 64, "three"),
        (1.5, 0.5, 65, "four"), (2.0, 1.5, 67, "five"), (4.0, 0.5, 69, "six"),
        (6.5, 1.0, 71, "sev"), (8.0, 2.0, 72, "eight"),
    ])
    context = make_context(chords=((0.0, 4.0, 0, "maj"), (4.0, 8.0, 7, "maj")))
    text = render_sheet(chart, context, SheetOptions())

    groups = system_lines(text)
    assert groups, "no systems were rendered"
    for group in groups:
        columns = [bar_columns(line) for line in group]
        assert len(set(map(tuple, columns))) == 1, (
            "bar lines drifted between the rows of one system:\n" + "\n".join(group)
        )


def test_every_note_reaches_the_page():
    chart = make_chart([(i * 0.5, 0.45, 60 + (i % 12)) for i in range(32)])
    context = make_context()
    text = render_sheet(chart, context, SheetOptions())

    body = "\n".join("\n".join(group) for group in system_lines(text))
    for note in chart.notes:
        expected = note_name(note.midi)
        assert expected in body, f"{expected} was dropped from the page"


def test_a_crowded_end_of_bar_does_not_blow_the_bar_width_up():
    """Three notes in the last tenth of a bar used to force a 96-column bar.

    They cannot all sit at their proportional column, so they compress — which
    is the trade every engraver makes — instead of the page degrading to one
    bar per line.
    """
    chart = make_chart([(1.80, 0.05, 60), (1.87, 0.05, 64), (1.94, 0.05, 67)])
    text = render_sheet(chart, make_context(), SheetOptions())
    group = system_lines(text)[0]
    assert max(len(line) for line in group) <= 96


def test_a_note_held_over_a_bar_line_continues_without_being_restruck():
    """A repeated name would read as a second attack, which is a wrong rhythm."""
    chart = make_chart([(1.0, 3.0, 60)])          # starts in bar 1, ends in bar 3
    text = render_sheet(chart, make_context(), SheetOptions())
    melody = [line for group in system_lines(text) for line in group
              if "C3" in line]
    assert len(melody) == 1
    assert melody[0].count("C3") == 1
    assert "─" in melody[0].split("C3", 1)[1]


# ---------------------------------------------------------------------------
# words
# ---------------------------------------------------------------------------

def test_a_word_split_across_notes_gets_the_hyphen_a_chart_would_have():
    chart = make_chart([
        (0.0, 0.5, 60, "sav", "wordStart"),
        (0.5, 0.5, 62, "ing", "continuation"),
        (1.0, 0.5, 64, "for", "wordStart"),
    ])
    text = render_sheet(chart, make_context(), SheetOptions())
    assert "sav-" in text
    assert "ing" in text


def test_a_syllable_held_across_a_pitch_move_shows_as_a_melisma():
    chart = make_chart([
        (0.0, 0.5, 60, "oh", "wordStart"),
        (0.5, 0.5, 64, None, "melisma"),
    ])
    body = "\n".join("\n".join(g) for g in system_lines(
        render_sheet(chart, make_context(), SheetOptions())))
    assert "oh" in body and "~" in body


def test_no_lyric_row_when_the_chart_has_no_words():
    chart = make_chart([(0.0, 0.5, 60), (1.0, 0.5, 62)])
    text = render_sheet(chart, make_context(), SheetOptions())
    # bar numbers + melody only: two rows per system, not three or four.
    assert all(len(group) == 2 for group in system_lines(text))


# ---------------------------------------------------------------------------
# chords, sections, and the parts that are not sung
# ---------------------------------------------------------------------------

def test_a_chord_still_sounding_is_repeated_at_the_start_of_a_line():
    """Otherwise the reader has to look back a line to know what they are over."""
    chart = make_chart([(i * 0.5, 0.4, 60 + i) for i in range(24)], duration=24.0)
    context = make_context(beats=48, chords=((0.0, 24.0, 5, "maj"),))
    groups = system_lines(render_sheet(chart, context, SheetOptions()))
    assert len(groups) >= 2
    for group in groups[1:]:
        assert any(line.lstrip().startswith("|") and "F" in line for line in group)


def test_chords_can_be_turned_off():
    chart = make_chart([(0.0, 0.5, 60)])
    context = make_context(chords=((0.0, 4.0, 0, "maj"),))
    text = render_sheet(chart, context, SheetOptions(chords=False))
    assert all(len(group) == 2 for group in system_lines(text))


def test_a_long_gap_collapses_instead_of_printing_empty_bars():
    chart = make_chart([(0.0, 0.5, 60), (40.0, 0.5, 62)], duration=44.0)
    context = make_context(beats=96)
    text = render_sheet(chart, context, SheetOptions())
    assert "nothing to sing, no chord change" in text


def test_a_gap_starts_a_numbered_section_not_a_guessed_one():
    """Nothing here can tell a verse from a chorus, so nothing here says so."""
    chart = make_chart([(0.0, 0.5, 60), (20.0, 0.5, 62)], duration=24.0)
    text = render_sheet(chart, make_context(beats=64), SheetOptions())
    assert "SECTION 1" in text and "SECTION 2" in text
    assert "VERSE" not in text and "CHORUS" not in text


def test_a_drum_part_draws_hits_and_no_pitches():
    chart = make_chart([(0.0, 0.1, 60), (0.5, 0.1, 60), (1.0, 0.1, 60)])
    text = render_sheet(chart, make_context(), SheetOptions(percussion=True),
                        part="drums")
    body = "\n".join("\n".join(g) for g in system_lines(text))
    assert "x" in body
    assert "C3" not in body


# ---------------------------------------------------------------------------
# the no-audio fallback
# ---------------------------------------------------------------------------

def test_without_a_beat_grid_the_page_is_timed_rather_than_barred():
    """Inventing bar lines nobody detected is the one failure worth avoiding:
    a chart is only useful if bar 9 really is bar 9."""
    chart = make_chart([(0.0, 0.5, 60), (2.5, 0.5, 62)])
    text = render_sheet(chart, None, SheetOptions())
    assert "no beat grid" in text
    assert "0:02" in text          # cells are labelled with timestamps
    groups = system_lines(text)
    assert groups and all(bar_columns(line) for line in groups[0])


def test_an_empty_chart_says_so_rather_than_drawing_an_empty_page():
    chart = make_chart([])
    text = render_sheet(chart, None, SheetOptions())
    assert "Nothing to chart" in text


def test_ascii_mode_emits_no_box_drawing():
    chart = make_chart([(0.0, 0.5, 61, "oh", "wordStart")])
    text = render_sheet(chart, make_context(tonic=5), SheetOptions(ascii=True))
    assert text.isascii()


def test_the_page_says_what_it_is_and_what_it_is_not():
    chart = make_chart([(0.0, 0.5, 60)])
    text = render_sheet(chart, make_context(), SheetOptions())
    assert "MACHINE TRANSCRIPTION" in text
    assert "the record is right" in text


def test_a_name_that_will_not_fit_is_reported_rather_than_quietly_lost():
    """Never silent: a missing name is a note the student will not practise.

    Forced here with a deliberately starved page. At the defaults this branch
    does not fire on any song in songs/, including a live rap take.
    """
    chart = make_chart([(i * 0.04, 0.03, 60 + (i % 12)) for i in range(40)],
                       duration=8.0)
    text = render_sheet(chart, make_context(), SheetOptions(colsPerBeat=1, width=48))
    # The message is wrapped to the page, so match it a phrase at a time.
    assert "would not fit" in text and "NOT drawn" in text


@pytest.mark.parametrize("width", [48, 60, 72, 96, 120, 160])
def test_no_line_is_ever_wider_than_the_page_it_was_asked_for(width):
    """--width has to mean what it says: this page gets printed.

    Everything that can grow — a busy bar, a long title, a wrapped warning, a
    chord carried into the start of a line — has been able to overshoot it at
    some point during development, so the guard covers the whole file rather
    than the systems alone.
    """
    chart = make_chart(
        [(i * 0.13, 0.12, 48 + (i * 5) % 40, "syl", "wordStart") for i in range(120)],
        duration=32.0, title="A Very Long Song Title That Nobody Would Sensibly Use "
                             "But Which Exists Anyway",
    )
    chart.warnings.append(
        __import__("practicechart.chart", fromlist=["Warning"]).Warning(
            code="LOW_CONFIDENCE_REGION", startSeconds=1.0, endSeconds=2.0,
            message="a long explanation of exactly why this region is not to be "
                    "trusted, of the kind the pipeline really does emit",
        )
    )
    context = make_context(beats=80, chords=((0.0, 30.0, 5, "maj"),))
    text = render_sheet(chart, context, SheetOptions(width=width))
    over = [line for line in text.splitlines() if len(line) > width]
    assert not over, f"{len(over)} line(s) ran past {width} columns: {over[:2]}"


def test_a_chord_interrupted_by_a_short_gap_is_not_printed_twice():
    """The detector drops to "no chord" over a fill and comes back to the same
    chord; `A` ... `A` a second apart reads as a change when nothing changed."""
    chart = make_chart([(i * 0.5, 0.4, 60 + i) for i in range(16)], duration=8.0)
    context = make_context(chords=((0.0, 2.0, 9, "maj"), (2.5, 6.0, 9, "maj")))
    chord_rows = [group[1] for group in system_lines(
        render_sheet(chart, context, SheetOptions()))]
    assert sum(row.count("A") for row in chord_rows[:1]) == 1


def test_the_same_chord_after_a_real_break_is_restated():
    chart = make_chart([(i * 0.5, 0.4, 60 + i) for i in range(24)], duration=12.0)
    context = make_context(beats=32, chords=((0.0, 2.0, 9, "maj"), (10.0, 12.0, 9, "maj")))
    text = render_sheet(chart, context, SheetOptions())
    body = "\n".join("\n".join(group) for group in system_lines(text))
    assert body.count("A ") + body.count("A|") >= 2
