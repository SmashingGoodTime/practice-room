"""The printable practice chart — the page you tape to the music stand.

WHY THIS EXISTS
---------------
Everything the pipeline wrote before this file is for a machine. ``chart.json``
is the runtime's format and reads like the JSON it is; ``chart.ultrastar.txt``
is a karaoke editor's file, whose text field is a beat number and whose pitch
field is "semitones from C4". Neither is something you can take away from the
screen, and away from the screen is where most practice happens.

So: one monospace page per song, laid out the way a musician charts a song to
learn it — bars across, chords over the melody, melody over the words.

     0:21  |  9  ·  ·  ·      | 10  ·  ·  ·      | 11  ·  ·  ·      |
           |  F               | Dm               | B♭               |
           |  F3───  A3 C4 B♭3| A3────    F3     | F3  G3   A3───   |
           |  Sa-    ving for | to-       day    | and I    don't   |

Reading order top to bottom: bar number and a dot per beat, the chord where it
changes, the melody note, the syllable sung on it. A row that would be empty for
a whole system is not printed, so an instrumental section collapses to chords
and a song with no lyrics never shows an empty lyric row.

HOW POSITION WORKS — AND WHY IT IS NOT NOTATION
-----------------------------------------------
Horizontal position inside a bar is proportional to TIME. A note halfway across
a bar happens halfway through the bar, which puts it on beat 3 of 4. Duration is
the dashes after the note name, drawn only where there is room for them.

That is a deliberate refusal to engrave. Turning a pitch track into note heads
and stems means committing to a quantisation — deciding that a 0.31 s note "is"
a dotted quaver — and being wrong about that is worse than useless on a page
somebody is trying to learn from: it looks authoritative and it is not. Time
position is what the pipeline actually measured, so time position is what gets
drawn. If you want engraved notation, the honest route is a MusicXML export and
a real engraver, not a text file pretending to be one.

BARS COME OUT DIFFERENT WIDTHS, ON PURPOSE
------------------------------------------
A bar is at least ``colsPerBeat`` columns per beat and grows if its own contents
need the room, which is what engraved music does with a busy bar. Bar lines line
up vertically WITHIN a system, which is the alignment that matters for reading;
they do not line up between systems, which is an alignment nobody uses.

WHEN THERE IS NO BEAT GRID
--------------------------
No audio to analyse, or beat tracking gave up (see harmony.py): the page falls
back to fixed cells of ``secondsPerCell`` seconds, labelled with timestamps
instead of bar numbers. Everything else is identical. Inventing bar lines that
were never detected would be the one failure mode worth avoiding entirely — a
chart is only useful if bar 9 really is bar 9.

NOTE NAMES MATCH THE APP, NOT THE PYTHON CLI
--------------------------------------------
Middle C is **C3** here, because ``src/ui/NoteNaming.h`` says so and this page
gets read next to the running app. (``practicechart inspect`` prints C4 — that
one is a developer's readout, this one is the student's.) The three vocabularies
are the app's three: letters, movable-do solfege, and Nashville numbers.
"""

from __future__ import annotations

import math
import textwrap
from dataclasses import dataclass, field, replace
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Optional, Sequence

from .chart import Chart, Note
from .harmony import MusicalContext, pitch_class_name
from .paths import atomic_write_text

__all__ = [
    "MIDDLE_C_OCTAVE",
    "NAMING_MODES",
    "SheetOptions",
    "render_sheet",
    "write_sheet",
    "sheet_path_for",
    "note_name",
]

# src/ui/NoteNaming.h: Ableton Live shows MIDI 60 as C3, so the app does, so the
# printed page does. Disagreeing with the screen by an octave is not a cosmetic
# problem for a tool whose job is telling you which note you just sang.
MIDDLE_C_OCTAVE = 3

NAMING_MODES = ("letters", "solfege", "nashville")

# Movable-do chromatic solfege and the Nashville numbers, both copied from the
# app so a student never meets two names for one semitone
# (src/exercise/ExerciseLibrary.cpp, src/ui/NoteNaming.h).
SOLFEGE = ("do", "di", "re", "me", "mi", "fa", "fi", "sol", "le", "la", "te", "ti")
NASHVILLE = ("1", "#1", "2", "#2", "3", "4", "#4", "5", "#5", "6", "#6", "7")

GUTTER = 7                  # left margin holding the position in the recording
CARRY_RESERVE = 4           # columns kept free for a chord carried into a system
MIN_COLLAPSE_CELLS = 4      # empty bars before a run becomes one "[ n bars ]" line
MAX_CELL_GROWTH = 6.0       # a bar may grow to this multiple of its base width

_ROW_CHORD = "chord"
_ROW_MELODY = "melody"
_ROW_LYRIC = "lyric"


# --------------------------------------------------------------------------- #
# options
# --------------------------------------------------------------------------- #

@dataclass
class SheetOptions:
    """Everything the CLI can turn. Defaults print inside 96 columns."""

    width: int = 96
    colsPerBeat: int = 4
    maxBarsPerLine: int = 8
    naming: str = "letters"           # letters | solfege | nashville
    octaves: bool = True
    chords: bool = True
    ascii: bool = False
    percussion: bool = False          # a drum part: hits, not pitches
    sectionGapSeconds: float = 8.0
    secondsPerCell: float = 2.0

    def glyphs(self) -> dict[str, str]:
        if self.ascii:
            return {"dash": "-", "dot": ".", "rule": "=", "thin": "-",
                    "sharp": "#", "flat": "b", "melisma": "~", "hit": "x",
                    "bullet": "-", "range": "-", "about": "~"}
        return {"dash": "─", "dot": "·", "rule": "═", "thin": "─",
                "sharp": "♯", "flat": "♭", "melisma": "~", "hit": "x",
                "bullet": "·", "range": "–", "about": "≈"}


# --------------------------------------------------------------------------- #
# naming
# --------------------------------------------------------------------------- #

def note_name(midi: int, *, naming: str = "letters", flats: bool = False,
              tonic: Optional[int] = None, octaves: bool = True,
              ascii_only: bool = False) -> str:
    """One note, in whichever of the app's three vocabularies is asked for.

    Solfege and Nashville are relative to `tonic` and both fall back to letters
    when no key was estimated — a movable-do syllable with nothing to move it to
    would be a fiction, and a confidently wrong "do" is worse than a plain "F".
    """
    midi = int(midi)
    if naming in ("solfege", "nashville") and tonic is not None:
        degree = (midi - int(tonic)) % 12
        name = SOLFEGE[degree] if naming == "solfege" else NASHVILLE[degree]
        if not ascii_only:
            name = name.replace("#", "♯")
        return name

    name = pitch_class_name(midi % 12, flats=flats, ascii_only=ascii_only)
    if not octaves:
        return name
    # floor(), not integer division: the app does the same, for the same reason.
    octave = int(math.floor(midi / 12.0)) - 5 + MIDDLE_C_OCTAVE
    return f"{name}{octave}"


def _plural(count: int, word: str) -> str:
    return f"{count} {word}" if count == 1 else f"{count} {word}s"


def _mmss(seconds: float) -> str:
    seconds = max(0.0, float(seconds))
    return f"{int(seconds) // 60}:{int(round(seconds)) % 60:02d}"


def sheet_path_for(chart_path: str | Path) -> Path:
    """chart.json -> chart.sheet.txt, chart-bass.json -> chart-bass.sheet.txt."""
    path = Path(chart_path)
    stem = path.name[:-5] if path.name.endswith(".json") else path.stem
    return path.with_name(f"{stem}.sheet.txt")


# --------------------------------------------------------------------------- #
# layout primitives
# --------------------------------------------------------------------------- #

@dataclass
class _Event:
    """One thing to draw inside one cell, at a fraction of the way across it."""

    pos: float                 # 0..1
    text: str                  # "" means "sustain only" — a note held in from
    hold: float = 0.0          #      the previous bar, drawn as dashes to `hold`


@dataclass
class _Cell:
    """One bar (or one fixed span of seconds when there is no beat grid)."""

    label: str
    start: float
    end: float
    ticks: list[float]
    rows: dict[str, list[_Event]] = field(default_factory=dict)
    sectionStart: bool = False
    width: int = 0

    @property
    def span(self) -> float:
        return max(1e-9, self.end - self.start)

    def position_of(self, seconds: float) -> float:
        return min(0.9999, max(0.0, (seconds - self.start) / self.span))

    def add(self, row: str, event: _Event) -> None:
        self.rows.setdefault(row, []).append(event)

    def is_empty(self) -> bool:
        return not any(self.rows.get(r) for r in (_ROW_CHORD, _ROW_MELODY, _ROW_LYRIC))


def _place(events: Sequence[_Event], width: int, *, truncate: bool = False,
           dropped: Optional[list] = None) -> Optional[tuple[list[str], list[int]]]:
    """Write events into a row of `width` columns, or None if they do not fit.

    Two passes, which is what stops a crowded bar from exploding. The first
    walks left to right and pushes each event far enough past the one before it
    to leave a space; the second walks back from the right edge and pulls
    anything hanging off it inwards. Without the second pass, three notes in the
    last tenth of a bar can only be satisfied by making the bar ten times wider —
    the page ends up one bar per line and unreadable — when all they needed was
    to sit a little left of where they really happened.

    So position is proportional to time UNTIL that becomes unreadable, and then
    it degrades to "in the right order, in the right half of the bar". The
    engraved equivalent is the same compromise.

    `truncate` is for the final draw, after _layout_cell has bought all the
    width it is allowed to: an event that still does not fit is dropped rather
    than blowing the row up, and appended to `dropped` so the page can own up
    to it in the footer. Measured across the seven songs in songs/ — including
    a live rap take with 4,446 events — that branch never fires at the default
    width. It exists for the song that proves the measurement wrong.
    """
    count = len(events)
    columns = [0] * count
    sizes = [len(event.text) for event in events]

    # Pass 1 — proportional, then pushed right out of the previous event's way.
    cursor = 0
    for index, event in enumerate(events):
        column = int(round(event.pos * width))
        if not event.text:
            columns[index] = max(0, min(column, width))
            continue
        columns[index] = max(column, cursor, 0)
        cursor = columns[index] + sizes[index] + 1

    # Pass 2 — pulled back in from the right edge. Kept only if the whole row
    # still starts at or after column 0: a row with more in it than the width
    # can hold would otherwise be dragged off the left of the page and lose
    # everything, where the forward pass at least keeps the first events and
    # drops the tail (which the footer then owns up to).
    pulled = list(columns)
    limit = width
    for index in range(count - 1, -1, -1):
        if not events[index].text:
            pulled[index] = min(pulled[index], limit)
            continue
        pulled[index] = min(pulled[index], limit - sizes[index])
        limit = pulled[index] - 1

    if all(column >= 0 for column in pulled):
        columns = pulled

    buffer = [" "] * width
    previous_end = 0
    fitted = True
    for index, event in enumerate(events):
        if not event.text:
            continue
        column = columns[index]
        if column < previous_end or column < 0 or column + sizes[index] > width:
            fitted = False
            if not truncate:
                return None
            if dropped is not None:
                dropped.append(event)
            continue
        for offset, character in enumerate(event.text):
            buffer[column + offset] = character
        previous_end = column + sizes[index] + 1

    if not fitted and not truncate:
        return None
    return buffer, columns


def _fill_holds(buffer: list[str], columns: Sequence[int], events: Sequence[_Event],
                width: int, dash: str) -> None:
    """Dashes from the end of a note's name to where the note stops."""
    for index, event in enumerate(events):
        if event.hold <= 0.0:
            continue
        start = max(0, columns[index] + len(event.text))
        end = int(round(event.hold * width))
        limit = columns[index + 1] if index + 1 < len(columns) else width
        stop = min(end, limit, width)
        for column in range(start, max(start, stop)):
            if buffer[column] == " ":
                buffer[column] = dash


def _layout_cell(cell: _Cell, base_width: int, dot: str, max_width: int) -> None:
    """Choose the narrowest width this bar's own contents will fit in.

    Only ever called with a `base_width` the cell is already at or below, so a
    cell that has grown once (a chord carried into the start of a line) never
    shrinks back and pulls the bar lines out from under the row above it.

    `max_width` is the hard stop, and it is the page width: --width has to mean
    what it says or the page cannot be printed. A bar dense enough to hit it
    drops names and the footer says how many.
    """
    maximum = min(max(base_width, int(base_width * MAX_CELL_GROWTH)),
                  max(base_width, max_width))
    rows = [_head_events(cell, dot)]
    rows.extend(cell.rows.get(row, []) for row in (_ROW_CHORD, _ROW_MELODY, _ROW_LYRIC))

    width = base_width
    while width <= maximum:
        if all(_place(row, width) is not None for row in rows):
            cell.width = width
            return
        width += 1

    cell.width = maximum


def _head_events(cell: _Cell, dot: str) -> list[_Event]:
    """The bar number, then a dot for every beat after the first.

    Beat 1 is not dotted: the bar number sits on it, which is what makes the
    number readable as "this is where the bar starts" rather than a caption.
    """
    events = [_Event(0.0, cell.label)]
    events.extend(_Event(tick, dot) for tick in cell.ticks)
    return events


# --------------------------------------------------------------------------- #
# grid
# --------------------------------------------------------------------------- #

@dataclass
class _Grid:
    kind: str                  # "bars" | "seconds"
    starts: list[float]        # one per cell, plus a final end time
    labels: list[str]
    ticks: list[float]
    noun: str
    beatsPerCell: int

    def cells(self) -> list[_Cell]:
        return [
            _Cell(label=self.labels[i], start=self.starts[i], end=self.starts[i + 1],
                  ticks=list(self.ticks))
            for i in range(len(self.labels))
        ]


def _bar_grid(context: MusicalContext, start: float, end: float) -> _Grid:
    first = context.bar_at(start)
    last = context.bar_at(max(end, start))
    count = max(1, last - first + 1)
    starts = [context.bar_start_time(first + i) for i in range(count + 1)]
    ticks = [b / context.beatsPerBar for b in range(1, context.beatsPerBar)]
    return _Grid(kind="bars", starts=starts,
                 labels=[str(i + 1) for i in range(count)],
                 ticks=ticks, noun="bars", beatsPerCell=context.beatsPerBar)


def _seconds_grid(start: float, end: float, seconds_per_cell: float) -> _Grid:
    step = max(0.5, float(seconds_per_cell))
    first = math.floor(start / step)
    count = max(1, int(math.ceil((max(end, start + step) - first * step) / step)))
    starts = [(first + i) * step for i in range(count + 1)]
    ticks = [i / step for i in range(1, int(step))] if step >= 2 else []
    return _Grid(kind="seconds", starts=starts,
                 labels=[_mmss((first + i) * step) for i in range(count)],
                 ticks=ticks, noun="s", beatsPerCell=max(1, int(step)))


# --------------------------------------------------------------------------- #
# the page
# --------------------------------------------------------------------------- #

def render_sheet(
    chart: Chart,
    context: Optional[MusicalContext] = None,
    options: Optional[SheetOptions] = None,
    *,
    part: str = "voice",
    generated_at: Optional[datetime] = None,
) -> str:
    """The whole page, as one string ending in a newline."""
    opts = options or SheetOptions()
    glyph = opts.glyphs()
    flats = context.uses_flats() if context is not None else False
    tonic = context.keyTonic if context is not None else None

    naming = opts.naming if opts.naming in NAMING_MODES else "letters"
    if naming != "letters" and tonic is None:
        naming = "letters"

    notes = sorted((n for n in chart.notes if n.type != "breath"),
                   key=lambda n: (n.startSeconds, n.id))
    chords = _usable_chords(chart, context, opts)

    lines: list[str] = []
    lines.extend(_header(chart, context, opts, glyph, naming, part, generated_at,
                         has_chords=bool(chords)))

    if not notes and not chords:
        lines.append("")
        lines.append("  Nothing to chart: this chart has no notes, and no chords were "
                     "detected.")
        lines.append("")
        return "\n".join(lines) + "\n"

    dropped: list[_Event] = []
    lines.extend(_body(chart, context, opts, glyph, naming, flats, tonic, notes,
                       chords, dropped))
    lines.extend(_footer(chart, context, opts, glyph, has_chords=bool(chords),
                         dropped=len(dropped)))
    return "\n".join(lines) + "\n"


def write_sheet(
    chart: Chart,
    path: str | Path,
    context: Optional[MusicalContext] = None,
    options: Optional[SheetOptions] = None,
    **kwargs: Any,
) -> Path:
    """Render and write. UTF-8, LF, atomic — same contract as chart.json."""
    return atomic_write_text(path, render_sheet(chart, context, options, **kwargs))


# ---------------------------------------------------------------------- pieces

def _usable_chords(chart: Chart, context: Optional[MusicalContext],
                   opts: SheetOptions) -> list:
    """The chord spans worth printing, with the same chord re-joined over a gap.

    The detector drops to "no chord" for a fill, a stop, or a couple of beats it
    cannot read, and comes back to the chord it was already on. Printed as-is
    that is `A` ... `A` a second apart, which reads as a change when nothing
    changed. Anything up to a bar of that is stitched back together; a longer
    silence is a real break, and the chord is worth restating after it.
    """
    if context is None or not opts.chords:
        return []

    duration = chart.song.durationSeconds or 0.0
    spans = [c for c in context.chords if c.is_chord]
    if duration > 0:
        spans = [c for c in spans if c.startSeconds < duration + 1.0]

    bar = (context.beat_period() * context.beatsPerBar if context.has_grid()
           else opts.secondsPerCell)
    merged: list = []
    for span in spans:
        previous = merged[-1] if merged else None
        if (previous is not None and previous.root == span.root
                and previous.quality == span.quality
                and span.startSeconds - previous.endSeconds <= bar):
            merged[-1] = replace(previous, endSeconds=span.endSeconds)
        else:
            merged.append(span)
    return merged


def _header(chart: Chart, context: Optional[MusicalContext], opts: SheetOptions,
            glyph: dict[str, str], naming: str, part: str,
            generated_at: Optional[datetime], *, has_chords: bool) -> list[str]:
    width = opts.width
    rule = glyph["rule"] * width
    thin = glyph["thin"] * width
    song = chart.song

    title = (song.title or song.id or "Untitled").strip()
    heading = title.upper()
    part_label = {"voice": "vocal", "bass": "bass", "guitar": "guitar",
                  "piano": "piano", "drums": "drums"}.get(part, part)

    lines = [rule]
    lines.extend(textwrap.wrap(heading, width) or [heading[:width]])
    if song.artist:
        lines.extend(textwrap.wrap(song.artist, width))
    lines.append(f"{part_label} practice chart {glyph['bullet']} Practice Room")
    lines.append(thin)

    def row(label: str, value: str) -> list[str]:
        """One labelled line, wrapped under a hanging indent."""
        indent = 2 + 11
        wrapped = textwrap.wrap(value, max(24, width - indent)) or [""]
        return [f"  {label:<11}{wrapped[0]}"] + [f"{'':<{indent}}{line}"
                                                 for line in wrapped[1:]]

    if context is not None and context.key_name(ascii_only=opts.ascii):
        key = context.key_name(ascii_only=opts.ascii)
        lines.extend(row("Key", f"{key} (estimated, r={context.keyConfidence:.2f})"))
    else:
        lines.extend(row("Key", "not estimated"))

    if context is not None and context.has_grid():
        bar_seconds = context.beat_period() * context.beatsPerBar
        lines.extend(row("Tempo", f"{context.bpm:.0f} BPM (estimated) "
                                  f"{glyph['bullet']} {context.beatsPerBar}/4 assumed "
                                  f"{glyph['bullet']} one bar {glyph['about']} "
                                  f"{bar_seconds:.1f} s"))
    else:
        lines.extend(row("Tempo", f"no beat grid {glyph['bullet']} laid out in "
                                  f"{opts.secondsPerCell:g}-second cells"))

    pitched = [n for n in chart.notes if n.type != "breath"]
    lines.extend(row("Length", f"{_mmss(song.durationSeconds)} {glyph['bullet']} "
                               f"{_plural(len(pitched), 'note')} {glyph['bullet']} "
                               f"{_plural(len(chart.phrases), 'phrase')}"))

    if pitched and not opts.percussion:
        flats = context.uses_flats() if context is not None else False
        low = min(n.midi for n in pitched)
        high = max(n.midi for n in pitched)
        low_name = note_name(low, flats=flats, ascii_only=opts.ascii)
        high_name = note_name(high, flats=flats, ascii_only=opts.ascii)
        lines.extend(row("Range", f"{low_name} {glyph['range']} {high_name} "
                                  f"{glyph['bullet']} MIDI {low}{glyph['range']}{high} "
                                  f"{glyph['bullet']} {high - low} semitones"))

    if abs(song.tuningHz - 440.0) > 0.05:
        cents = 1200.0 * math.log2(song.tuningHz / 440.0)
        lines.extend(row("Tuning", f"A4 = {song.tuningHz:.2f} Hz ({cents:+.0f} cents "
                                   f"from 440) {glyph['bullet']} this record is not "
                                   f"at concert pitch"))

    stamp = (generated_at or datetime.now(timezone.utc).astimezone()).strftime("%Y-%m-%d")
    provenance = f"{stamp} {glyph['bullet']} {chart.generator.tool} {chart.generator.version}"
    if chart.generator.lyricSource == "asr":
        provenance += f" {glyph['bullet']} lyrics auto-transcribed, expect wrong words"
    elif chart.generator.lyricSource == "forced-alignment":
        provenance += f" {glyph['bullet']} lyrics aligned from lyrics.txt"
    lines.extend(row("Built", provenance))

    if context is not None and context.sourceIsVocalOnly and has_chords:
        lines.extend(row("", "chords were read off a VOCAL stem — there was no backing "
                             "track to read. Do not trust them."))

    lines.append(thin)
    lines.extend(_how_to_read(opts, glyph, naming, has_chords=has_chords))
    lines.append(rule)
    return lines


def _how_to_read(opts: SheetOptions, glyph: dict[str, str], naming: str, *,
                 has_chords: bool) -> list[str]:
    """The key to the page, in the page's own symbols.

    Printed every time rather than kept in the README, because the whole point
    of this file is that it survives away from the computer it was made on.
    """
    dash, dot = glyph["dash"], glyph["dot"]
    rows: list[tuple[str, str]] = [
        (f"|  9  {dot}  {dot}  {dot}",
         "a bar. The number sits on beat 1, then one dot per beat. Position "
         "across a bar is proportional to TIME, so a note halfway along a 4/4 "
         "bar lands on beat 3."),
    ]

    if has_chords:
        rows.append(("F", "the chord, printed where it changes and again at the start of "
                          "a line while it is still sounding."))

    if opts.percussion:
        rows.append((f"x  x{dash}{dash}", "one hit each. The dashes are a hit that rings on."))
    elif naming == "letters":
        rows.append((f"C4{dash}{dash}{dash}",
                     "the note, held for as long as the dashes run. Middle C is C3 here, "
                     "the same as the app and your DAW."))
    else:
        vocabulary = ("movable-do solfege" if naming == "solfege"
                      else "Nashville numbers, relative to the key above")
        sample = "sol" if naming == "solfege" else "5"
        rows.append((f"{sample}{dash}{dash}{dash}",
                     f"the note as {vocabulary}, held for as long as the dashes run."))

    if not opts.percussion:
        rows.append(("Sa-ving",
                     f"the syllable sung on the note above it. A trailing '-' means the "
                     f"word carries on into the next note; '{glyph['melisma']}' means the "
                     f"same syllable moved to a new note."))

    rows.append((f"[ 8 {'bars' if not opts.percussion else 'bars'} ]",
                 "nothing to play and no chord change, for that many bars."))
    rows.append(("0:21", "where the line starts in the recording."))

    label_width = max(len(sample) for sample, _text in rows) + 4
    body_width = max(24, opts.width - 4 - label_width)

    lines = ["  HOW TO READ THIS"]
    for sample, text in rows:
        wrapped = textwrap.wrap(text, body_width) or [""]
        lines.append(f"    {sample:<{label_width}}{wrapped[0]}")
        for continuation in wrapped[1:]:
            lines.append(f"    {'':<{label_width}}{continuation}")
    return lines


def _footer(chart: Chart, context: Optional[MusicalContext], opts: SheetOptions,
            glyph: dict[str, str], *, has_chords: bool, dropped: int = 0) -> list[str]:
    width = opts.width
    lines = ["", glyph["thin"] * width]

    def paragraph(text: str, indent: str = "  ") -> None:
        for line in textwrap.wrap(text, max(24, width - len(indent))):
            lines.append(indent + line)

    if dropped:
        # Never let this be silent. A name missing from the page is a note the
        # student will not practise, and nothing else on the page shows it went.
        paragraph(f"{_plural(dropped, 'name')} would not fit and {'is' if dropped == 1 else 'are'} "
                  f"NOT drawn above. Re-run "
                  f"with a wider page (--width {width + 24}) or more room per beat "
                  f"(--cols-per-beat {opts.colsPerBeat + 2}) to see them.")
        lines.append("")

    paragraph("This page is a MACHINE TRANSCRIPTION. The melody is what a pitch "
              "tracker heard on the vocal; where it was unsure, it guessed.")
    if has_chords:
        paragraph("The chords are template matches on the backing track: no "
                  "inversions, no slash chords, and a bass line that walks away from "
                  "the root will drag a label with it.")
    if context is not None and context.has_grid():
        paragraph("Bar lines and tempo are estimated too, and a song that breathes "
                  "will drift against them.")
    paragraph("Where the page and the record disagree, the record is right.")
    lines.append(glyph["rule"] * width)
    return lines


# ------------------------------------------------------------------------ body

def _body(chart: Chart, context: Optional[MusicalContext], opts: SheetOptions,
          glyph: dict[str, str], naming: str, flats: bool, tonic: Optional[int],
          notes: list[Note], chords: list, dropped: list) -> list[str]:
    span_start, span_end = _span(chart, notes, chords)

    if context is not None and context.has_grid():
        grid = _bar_grid(context, span_start, span_end)
    else:
        grid = _seconds_grid(span_start, span_end, opts.secondsPerCell)

    cells = grid.cells()
    _assign_chords(cells, chords, flats, opts)
    _assign_notes(cells, notes, opts, glyph, naming, flats, tonic)
    _mark_sections(cells, notes, opts.sectionGapSeconds)

    base_width = max(4, opts.colsPerBeat * grid.beatsPerCell)
    cell_ceiling = max(base_width, opts.width - GUTTER - 4)
    for cell in cells:
        _layout_cell(cell, base_width, glyph["dot"], cell_ceiling)

    systems = _pack(cells, opts, base_width)
    return _render_systems(systems, cells, chords, grid, opts, glyph, flats, dropped)


def _span(chart: Chart, notes: list[Note], chords: list) -> tuple[float, float]:
    starts = [n.startSeconds for n in notes] + [c.startSeconds for c in chords]
    ends = [n.endSeconds for n in notes] + [c.endSeconds for c in chords]
    start = min(starts) if starts else 0.0
    end = max(ends) if ends else max(1.0, chart.song.durationSeconds)
    if chart.song.durationSeconds > 0:
        end = min(end, chart.song.durationSeconds)
    return start, max(end, start + 0.5)


def _cell_index(cells: list[_Cell], seconds: float) -> Optional[int]:
    if not cells or seconds < cells[0].start or seconds >= cells[-1].end:
        return None
    low, high = 0, len(cells) - 1
    while low <= high:
        mid = (low + high) // 2
        if seconds < cells[mid].start:
            high = mid - 1
        elif seconds >= cells[mid].end:
            low = mid + 1
        else:
            return mid
    return None


def _assign_chords(cells: list[_Cell], chords: list, flats: bool,
                   opts: SheetOptions) -> None:
    for span in chords:
        index = _cell_index(cells, span.startSeconds)
        if index is None:
            continue
        cell = cells[index]
        cell.add(_ROW_CHORD, _Event(cell.position_of(span.startSeconds),
                                    span.label(flats=flats, ascii_only=opts.ascii)))


def _assign_notes(cells: list[_Cell], notes: list[Note], opts: SheetOptions,
                  glyph: dict[str, str], naming: str, flats: bool,
                  tonic: Optional[int]) -> None:
    for position, note in enumerate(notes):
        index = _cell_index(cells, note.startSeconds)
        if index is None:
            continue

        text = glyph["hit"] if opts.percussion else note_name(
            note.midi, naming=naming, flats=flats, tonic=tonic,
            octaves=opts.octaves, ascii_only=opts.ascii)

        cell = cells[index]
        start_pos = cell.position_of(note.startSeconds)
        end_pos = (note.endSeconds - cell.start) / cell.span
        cell.add(_ROW_MELODY, _Event(start_pos, text, hold=min(end_pos, 1.0)))

        # A note held over a bar line keeps going as dashes in the next bar(s),
        # with no name: repeating the name would read as a second attack.
        carry = index + 1
        while carry < len(cells) and note.endSeconds > cells[carry].start:
            spill = cells[carry]
            spill.add(_ROW_MELODY,
                      _Event(0.0, "", hold=min((note.endSeconds - spill.start)
                                               / spill.span, 1.0)))
            carry += 1

        if opts.percussion:
            continue

        syllable = _syllable_text(notes, position, glyph)
        if syllable:
            cell.add(_ROW_LYRIC, _Event(start_pos, syllable))


def _syllable_text(notes: list[Note], index: int, glyph: dict[str, str]) -> str:
    """The syllable, with the hyphen a chart puts on a word that carries on."""
    note = notes[index]
    if note.syllable:
        text = note.syllable.strip()
        if not text:
            return ""
        following = notes[index + 1] if index + 1 < len(notes) else None
        if following is not None and following.syllableRole == "continuation" \
                and following.syllable:
            text += "-"
        return text
    if note.syllableRole == "melisma":
        return glyph["melisma"]
    return ""


def _mark_sections(cells: list[_Cell], notes: list[Note],
                   gap_seconds: float) -> list[int]:
    """Cells that begin a section — a sung run after a gap. Never a heading the
    pipeline cannot justify: these are numbered, not called VERSE or CHORUS,
    because nothing here can tell those apart."""
    starts: list[int] = []
    previous_end: Optional[float] = None

    for note in notes:
        if previous_end is None or note.startSeconds - previous_end >= gap_seconds:
            index = _cell_index(cells, note.startSeconds)
            if index is not None and index not in starts:
                starts.append(index)
                cells[index].sectionStart = True
        previous_end = max(previous_end or 0.0, note.endSeconds)

    return starts


def _pack(cells: list[_Cell], opts: SheetOptions, base_width: int) -> list[list[int]]:
    """Greedy line breaking: as many bars as fit, never across a section start."""
    budget = max(base_width + 3, opts.width - GUTTER - 1 - CARRY_RESERVE)
    systems: list[list[int]] = []
    current: list[int] = []
    used = 0

    for index, cell in enumerate(cells):
        cost = cell.width + 3          # "| " + content + " "
        breaks = (current and (used + cost > budget
                               or len(current) >= opts.maxBarsPerLine
                               or cell.sectionStart))
        if breaks:
            systems.append(current)
            current, used = [], 0
        current.append(index)
        used += cost

    if current:
        systems.append(current)
    return systems


def _render_systems(systems: list[list[int]], cells: list[_Cell], chords: list,
                    grid: _Grid, opts: SheetOptions, glyph: dict[str, str],
                    flats: bool, dropped: list) -> list[str]:
    lines: list[str] = []
    section_number = 0
    held: list[list[int]] = []         # consecutive systems with nothing in them

    def release() -> None:
        """Print the run of empty systems: collapsed if long, in full if short.

        A couple of empty bars are worth drawing — you count them. Sixteen of
        them are a page of nothing, and the one thing a reader needs from those
        is how long they last.
        """
        nonlocal held
        if not held:
            return
        if sum(len(system) for system in held) >= MIN_COLLAPSE_CELLS:
            first = cells[held[0][0]]
            last = cells[held[-1][-1]]
            count = sum(len(system) for system in held)
            amount = count if grid.kind == "bars" else count * opts.secondsPerCell
            gutter = f"{_mmss(first.start):>5}  "
            block = f"[ {amount:g} {grid.noun} ]"
            candidates = (
                f"{block}  nothing to sing, no chord change {glyph['bullet']} to "
                f"{_mmss(last.end)}",
                f"{block}  nothing to sing {glyph['bullet']} to {_mmss(last.end)}",
                f"{block}  to {_mmss(last.end)}",
                block,
            )
            room = opts.width - len(gutter)
            body = next((c for c in candidates if len(c) <= room), block[:room])
            lines.append(gutter + body)
            lines.append("")
        else:
            for system in held:
                lines.extend(_render_system(system, cells, chords, grid, opts, glyph,
                                            flats, dropped))
                lines.append("")
        held = []

    for system in systems:
        if all(cells[i].is_empty() for i in system) and not cells[system[0]].sectionStart:
            held.append(system)
            continue

        release()
        if cells[system[0]].sectionStart:
            section_number += 1
            lines.append(_section_rule(section_number, system, cells, grid, opts, glyph))

        lines.extend(_render_system(system, cells, chords, grid, opts, glyph, flats,
                                    dropped))
        lines.append("")

    release()
    while lines and lines[-1] == "":
        lines.pop()
    return [""] + lines


def _section_rule(number: int, system: list[int], cells: list[_Cell], grid: _Grid,
                  opts: SheetOptions, glyph: dict[str, str]) -> str:
    first = cells[system[0]]
    where = (f"bar {first.label}" if grid.kind == "bars" else f"at {first.label}")
    text = (f"{glyph['thin'] * 3} SECTION {number} {glyph['bullet']} {where} "
            f"{glyph['bullet']} {_mmss(first.start)} ")
    return text + glyph["thin"] * max(0, opts.width - len(text))


def _render_system(system: list[int], cells: list[_Cell], chords: list, grid: _Grid,
                   opts: SheetOptions, glyph: dict[str, str], flats: bool,
                   dropped: list) -> list[str]:
    """Four rows for one line of music, minus any that would be empty."""
    first = cells[system[0]]
    carried = _carry_in_chord(chords, first.start, opts, flats)
    if carried and not _has_chord_at_start(first):
        # It may only spend the slack this line actually has left, not the whole
        # page: the other bars are already packed and the line has to fit.
        packed = GUTTER + sum(cells[i].width + 3 for i in system) + 1
        first.add(_ROW_CHORD, _Event(0.0, carried))
        first.rows[_ROW_CHORD].sort(key=lambda event: event.pos)
        _layout_cell(first, first.width, glyph["dot"],
                     first.width + max(0, opts.width - packed))

    rows: list[tuple[str, list[list[str]]]] = []

    head = [_place(_head_events(cells[i], glyph["dot"]), cells[i].width, truncate=True)
            for i in system]
    rows.append(("head", [buffer for buffer, _columns in head]))

    for row in (_ROW_CHORD, _ROW_MELODY, _ROW_LYRIC):
        if not any(cells[i].rows.get(row) for i in system):
            continue
        buffers: list[list[str]] = []
        for i in system:
            cell = cells[i]
            buffer, columns = _place(cell.rows.get(row, []), cell.width,
                                     truncate=True, dropped=dropped)
            if row == _ROW_MELODY:
                _fill_holds(buffer, columns, cell.rows.get(row, []), cell.width,
                            glyph["dash"])
            buffers.append(buffer)
        rows.append((row, buffers))

    lines: list[str] = []
    for index, (_name, buffers) in enumerate(rows):
        gutter = f"{_mmss(first.start):>5}  " if index == 0 else " " * GUTTER
        body = "".join("| " + "".join(buffer) + " " for buffer in buffers) + "|"
        lines.append((gutter + body).rstrip())
    return lines


def _has_chord_at_start(cell: _Cell) -> bool:
    events = cell.rows.get(_ROW_CHORD) or []
    return bool(events) and events[0].pos < 0.05


def _carry_in_chord(chords: list, seconds: float, opts: SheetOptions,
                    flats: bool) -> Optional[str]:
    """The chord already sounding when a line starts, so a reader never has to
    look back a line to know what they are playing over."""
    for span in chords:
        if span.startSeconds < seconds - 1e-6 <= span.endSeconds:
            return span.label(flats=flats, ascii_only=opts.ascii)
    return None
