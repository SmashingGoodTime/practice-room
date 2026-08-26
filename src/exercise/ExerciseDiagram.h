/*
    ==========================================================================

    ExerciseDiagram.h — the exercise as a PICTURE, derived from its own chart.

    WHY THIS EXISTS
    ---------------
    Read the guitar spider walk's instruction out loud and listen to it:

        "Fingers 1-2-3-4 on four adjacent frets, one finger per fret, playing in
         order. Keep each finger DOWN until the hand shifts."

    Every word of that is true and it is still the wrong medium. It describes a
    SHAPE, and a shape is a thing you look at once, not a sentence you parse.
    Four dots on four frets with 1 2 3 4 written on them is the same information
    delivered in the way the eye already handles it — and it is the way every
    guitar method book in existence has printed it for a century, so the reader
    has almost certainly already learned to read one.

    NOTHING HERE IS HAND-AUTHORED
    -----------------------------
    The diagram is DERIVED FROM THE GENERATED CHART. That is the whole design
    decision, and it is the same one ExerciseLibrary made when it chose to emit
    exercises as charts: a hand-drawn picture per exercise would be twenty-nine
    pictures to maintain, and the first time somebody changed a pattern the
    picture would quietly start lying about it. Deriving means the diagram is
    either right or visibly broken, never confidently wrong.

    It also means the diagram transposes for free. An exercise generated on C3
    and the same exercise on F3 are different fret positions and different keys,
    and both are correct without anything here knowing that transposition
    happened.

    WHAT IS DELIBERATELY NOT DERIVED
    --------------------------------
    Piano fingering. Choosing fingering is a genuinely hard problem with no
    local answer — it depends on what comes next, on hand size, and on which
    edition you learned from — and a confidently-wrong finger number teaches a
    habit that has to be untrained later. The keyboard diagram shows WHICH KEYS
    and in what order; the how-to text says which fingers, in words, where a
    human wrote it.

    THREADING: pure functions over plain data. No JUCE GUI dependency, so this
    is covered by the console test runner.

    ==========================================================================
*/

#pragma once

#include <juce_core/juce_core.h>

#include <vector>

#include "../app/Instrument.h"
#include "../chart/Chart.h"
#include "ExerciseLibrary.h"

namespace pr
{

//==============================================================================
/** Which picture an instrument's exercise is best explained by. */
enum class DiagramKind
{
    none,        ///< nothing but the sequence strip is worth drawing
    fretboard,   ///< guitar, bass
    keyboard,    ///< piano
    contour      ///< voice: the melodic shape, since there are no positions
};

//==============================================================================
/** One event in the played order — the strip along the bottom of every diagram.

    Shared by all four kinds, because "what do I play, in what order, for how
    long" is the same question on every instrument and deserves the same
    picture. */
struct DiagramStep
{
    juce::String label;     ///< solfege, note name, or the drum sticking (R/L/K/S/H)
    int    midi = -1;       ///< -1 for an unpitched hit
    double beats = 1.0;
    bool   rest = false;

    /** First step of a group of four, for the rudiments — the accent that
        keeps a paradiddle's shape audible. */
    bool   accent = false;
};

//==============================================================================
/** One fretted (or open) note. `fret == 0` is an open string. */
struct FretPosition
{
    int stringIndex = 0;    ///< 0 == LOWEST-pitched string, drawn at the bottom
    int fret = 0;
    int finger = 0;         ///< 1-4; 0 for an open string
    int midi = 0;
    int stepIndex = 0;      ///< which DiagramStep put it here
};

//==============================================================================
struct ExerciseDiagram
{
    DiagramKind kind = DiagramKind::none;

    /** The exercise's own name and instrument, so the drawing code needs
        nothing but this struct. */
    juce::String title;
    InstrumentId instrument = InstrumentId::voice;

    std::vector<DiagramStep> steps;

    //== fretboard ============================================================
    /** MIDI of each open string, LOWEST FIRST. Empty unless kind == fretboard. */
    std::vector<int> openStrings;
    std::vector<FretPosition> frets;

    /** Leftmost fret drawn. 0 means the nut is in view. */
    int firstFret = 0;
    int fretSpan  = 5;

    //== keyboard =============================================================
    /** Inclusive MIDI range to draw, and the pitches to light up. */
    int lowestKeyMidi = 60, highestKeyMidi = 72;
    std::vector<int> litKeys;

    //== contour ==============================================================
    int lowestMidi = 60, highestMidi = 72;

    /** True when there was nothing worth drawing — an empty chart, or an
        instrument with no picture and no steps. The caller shows the text
        alone rather than an empty box with a caption. */
    bool isEmpty() const noexcept { return steps.empty(); }

    /** How many notes of the pattern the diagram carries. */
    int noteCount() const noexcept
    {
        int n = 0;
        for (const auto& s : steps)
            if (! s.rest)
                ++n;
        return n;
    }
};

//==============================================================================
namespace Diagrams
{
    /** The most steps a diagram will show.

        A cap, not a preference. The interval drill is twelve intervals and the
        better part of a minute; drawn in full it is a strip of tiny cells that
        answers no question. One repetition of a pattern is what a diagram is
        FOR — the shape you repeat — so a longer one is truncated and says so. */
    constexpr int kMaxSteps = 18;

    /** Standard tuning, LOWEST STRING FIRST. Facts, not choices. */
    inline const std::vector<int>& guitarTuning()      ///< E2 A2 D3 G3 B3 E4
    {
        static const std::vector<int> t { 40, 45, 50, 55, 59, 64 };
        return t;
    }

    inline const std::vector<int>& bassTuning()        ///< E1 A1 D2 G2
    {
        static const std::vector<int> t { 28, 33, 38, 43 };
        return t;
    }

    /** Which picture this instrument gets. */
    DiagramKind kindFor (InstrumentId) noexcept;

    /** Build the diagram for a generated exercise.

        `chart` must be the chart `spec` produced — the notes are read straight
        out of it, so a mismatch would draw one exercise's shape under another
        one's name.

        Returns an empty diagram (isEmpty()) when there is nothing to draw. */
    ExerciseDiagram build (const Chart& chart, const ExerciseSpec& spec);

    /** Fret positions for a set of pitches on `tuning`, all inside one hand
        position where that is possible.

        THE POSITION IS CHOSEN, NOT ASSUMED. A pitch is playable at up to six
        places on a guitar and only one of them is the one the exercise means:
        the pentatonic box run and the spider walk are both "in position", and a
        diagram that scattered their notes across the neck would be describing
        a different exercise. The lowest window that holds every note within
        `span` frets wins; ties go to the window that uses the most strings,
        because that is what "in position" looks like.

        Falls back to the lowest playable place per note when no single window
        can hold them all — an honest picture of a shift, rather than no
        picture. `firstFret` receives the chosen window's start.

        Pure and separately exposed so the choice can be tested directly. */
    std::vector<FretPosition> fretPositionsFor (const std::vector<int>& midiNotes,
                                                const std::vector<int>& tuning,
                                                int span,
                                                int& firstFret);
}

} // namespace pr
