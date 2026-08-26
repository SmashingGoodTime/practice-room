#include "ExerciseDiagram.h"

#include <algorithm>
#include <cmath>

namespace pr
{

namespace
{
    constexpr int kHighestFret = 22;

    /** Beats, rounded to the sixteenth the exercise generator writes in. Raw
        seconds/beatSeconds lands on 0.9999 and prints as a ragged strip. */
    double beatsOf (const ChartNote& n, double beatSeconds) noexcept
    {
        if (beatSeconds <= 0.0)
            return 1.0;

        return std::max (0.25, std::round (n.durationSeconds / beatSeconds * 4.0) / 4.0);
    }
}

//==============================================================================
DiagramKind Diagrams::kindFor (InstrumentId id) noexcept
{
    switch (id)
    {
        case InstrumentId::guitar:
        case InstrumentId::bass:   return DiagramKind::fretboard;
        case InstrumentId::piano:  return DiagramKind::keyboard;
        case InstrumentId::voice:  return DiagramKind::contour;

        // Drums get the sequence strip and nothing else, and that is the RIGHT
        // picture: a rudiment is a sticking, and a sticking is a row of letters
        // in time. Drawing a kit here would be decoration — the pattern is not
        // about where the drums are, it is about which hand and when.
        case InstrumentId::drums:  return DiagramKind::none;
    }

    return DiagramKind::none;
}

//==============================================================================
std::vector<FretPosition> Diagrams::fretPositionsFor (const std::vector<int>& midiNotes,
                                                      const std::vector<int>& tuning,
                                                      int span,
                                                      int& firstFret)
{
    firstFret = 0;

    if (midiNotes.empty() || tuning.empty())
        return {};

    span = juce::jmax (1, span);

    // Every place each pitch can be played, as (string, fret).
    struct Place { int stringIndex, fret; };

    std::vector<std::vector<Place>> options (midiNotes.size());

    for (size_t i = 0; i < midiNotes.size(); ++i)
    {
        for (int s = 0; s < (int) tuning.size(); ++s)
        {
            const auto fret = midiNotes[i] - tuning[(size_t) s];

            if (fret >= 0 && fret <= kHighestFret)
                options[i].push_back ({ s, fret });
        }
    }

    // A note nothing can play (below the lowest string, or above the last fret)
    // makes the whole picture a lie, so there is no picture.
    for (const auto& o : options)
        if (o.empty())
            return {};

    //--------------------------------------------------------------------------
    // Choose the window: the LOWEST one that can hold every note.
    //
    // `window` is the lowest FRETTED fret in view. Open strings belong to every
    // window — fret 0 is available whatever the hand is doing — which is what
    // lets an open-string exercise sit at the nut rather than at fret 1.
    //
    // Lowest-that-fits, with NO further preference. An earlier version broke the
    // tie towards the window using the most STRINGS, reasoning that a pentatonic
    // box should look like a box rather than a climb up two strings. It did keep
    // the box — and it wrecked the spider walk, whose whole point is four
    // adjacent frets on ONE string: at the E3 root, the "more strings" rule
    // preferred a window that scattered the four notes across the A, D and G
    // strings because each of them offered an alternative there. The window
    // itself already prevents the climb the tie-break was invented for: inside
    // five frets, two octaves of pentatonic cannot fit on two strings, so it has
    // to spread whether anything asks it to or not.
    //--------------------------------------------------------------------------
    int bestWindow = -1, bestFretted = -1;

    const auto playableIn = [&] (const Place& p, int window)
    {
        return p.fret == 0 || (p.fret >= window && p.fret < window + span);
    };

    const auto frettedIn = [&] (const Place& p, int window)
    {
        return p.fret > 0 && p.fret >= window && p.fret < window + span;
    };

    for (int window = 0; window + span - 1 <= kHighestFret; ++window)
    {
        bool coversAll = true;
        int  fretted = 0;

        for (const auto& o : options)
        {
            bool covered = false, hasFretted = false;

            for (const auto& p : o)
            {
                if (playableIn (p, window)) covered = true;
                if (frettedIn  (p, window)) hasFretted = true;
            }

            if (! covered)
            {
                coversAll = false;
                break;
            }

            if (hasFretted)
                ++fretted;
        }

        if (! coversAll)
            continue;

        // COVERAGE IS A CONSTRAINT; FRETTED COVERAGE IS THE SCORE.
        //
        // Because fret 0 belongs to every window, "the lowest window that fits"
        // is very nearly always window 0 — it fits by shoving whatever it cannot
        // reach onto an open string. That is what happened to the spider walk:
        // three notes on the D string at frets 2, 3, 4 and the fourth suddenly
        // on an open G, which is not the exercise and is not even the same hand
        // shape. Scoring by how many notes the window can FRET puts it back on
        // the D string at fret 5, and leaves genuine open-string exercises alone
        // because for those no window can fret the note at all and every window
        // ties.
        if (fretted > bestFretted)
        {
            bestWindow  = window;
            bestFretted = fretted;
        }

        // Nothing can beat a window that frets every note, and the lowest such
        // window is the position a player would actually use.
        if (bestFretted == (int) options.size())
            break;
    }

    //--------------------------------------------------------------------------
    // Assign a string to each pitch, IN ASCENDING PITCH ORDER, never moving back
    // down the neck.
    //
    // The same pitch is playable on several strings inside one window, and which
    // one is chosen is the difference between a diagram of the exercise and a
    // diagram of some other way to play those notes. The rule is the one a
    // player uses without thinking: as the line rises, you move ACROSS to the
    // next string, never back to a lower one. Concretely — take the lowest
    // string that can play this note and is not below the string the previous
    // note used.
    //
    // On the spider walk that keeps all four notes on one string (nothing forces
    // a move). On the pentatonic box it produces the textbook two-notes-per-
    // string shape, because each pair exhausts what that string can reach inside
    // the window before the next pitch needs the one above it.
    //--------------------------------------------------------------------------
    std::vector<size_t> order (midiNotes.size());

    for (size_t i = 0; i < order.size(); ++i)
        order[i] = i;

    std::stable_sort (order.begin(), order.end(),
                      [&] (size_t a, size_t b) { return midiNotes[a] < midiNotes[b]; });

    std::vector<FretPosition> byIndex (midiNotes.size());
    std::vector<bool> placed (midiNotes.size(), false);

    int previousString = -1;

    for (const auto i : order)
    {
        const Place* chosen = nullptr;

        if (bestWindow >= 0)
        {
            for (const auto& p : options[i])
            {
                if (! playableIn (p, bestWindow) || p.stringIndex < previousString)
                    continue;

                if (chosen == nullptr || p.stringIndex < chosen->stringIndex)
                    chosen = &p;
            }

            // Nothing at or above the previous string — a descending leap the
            // window can only answer lower down. Take the lowest string that
            // works rather than dropping the note.
            if (chosen == nullptr)
                for (const auto& p : options[i])
                    if (playableIn (p, bestWindow))
                        if (chosen == nullptr || p.stringIndex < chosen->stringIndex)
                            chosen = &p;
        }

        if (chosen == nullptr)
        {
            // No single window holds the pattern — a real shift, or a range
            // wider than a hand. Show the lowest fret for each note, which is
            // the position a player would actually start from.
            for (const auto& p : options[i])
                if (chosen == nullptr || p.fret < chosen->fret)
                    chosen = &p;
        }

        if (chosen == nullptr)
            continue;

        byIndex[i] = { chosen->stringIndex, chosen->fret, 0, midiNotes[i], (int) i };
        placed[i] = true;
        previousString = chosen->stringIndex;
    }

    std::vector<FretPosition> result;
    result.reserve (midiNotes.size());

    for (size_t i = 0; i < midiNotes.size(); ++i)
        if (placed[i])
            result.push_back (byIndex[i]);

    if (result.empty())
        return {};

    //--------------------------------------------------------------------------
    // The window actually drawn, and the finger for each fret inside it.
    //--------------------------------------------------------------------------
    int lowestFretted = kHighestFret + 1;

    for (const auto& f : result)
        if (f.fret > 0)
            lowestFretted = juce::jmin (lowestFretted, f.fret);

    firstFret = lowestFretted > kHighestFret ? 0 : lowestFretted;

    for (auto& f : result)
    {
        // One finger per fret, counting from the hand's index finger at
        // `firstFret`. Beyond four frets there is no finger to name, so it stays
        // 0 and the diagram prints the fret number instead of a lie.
        const auto offset = f.fret - firstFret;

        f.finger = (f.fret > 0 && offset >= 0 && offset < 4) ? offset + 1 : 0;
    }

    return result;
}

//==============================================================================
ExerciseDiagram Diagrams::build (const Chart& chart, const ExerciseSpec& spec)
{
    ExerciseDiagram d;

    d.instrument = spec.instrument;
    d.title      = ExerciseLibrary::getName (spec.kind);
    d.kind       = kindFor (spec.instrument);

    const auto& notes = chart.getNotes();

    if (notes.empty())
        return d;

    const auto beatSeconds = ExerciseLibrary::beatSeconds (spec);
    const auto leadIn      = ExerciseLibrary::leadInSeconds (spec);

    //--------------------------------------------------------------------------
    // ONE REPETITION, not the whole exercise.
    //
    // A diagram is the shape you repeat. The generated chart is that shape
    // walked up and back down the instrument for a minute and a half, and drawn
    // in full it is a strip of eighty cells that answers nothing. The first
    // phrase after the lead-in IS one repetition — that is what the generator's
    // phrase numbering means — so take that and stop.
    //--------------------------------------------------------------------------
    const ChartNote* first = nullptr;

    for (const auto& n : notes)
    {
        if (n.startSeconds + 1.0e-6 >= leadIn)
        {
            first = &n;
            break;
        }
    }

    // A chart with no lead-in (hand-built, or a spec with both counts zeroed)
    // still has a first note.
    if (first == nullptr)
        first = &notes.front();

    const auto phrase = first->phraseId;

    double previousEnd = -1.0;

    for (const auto& n : notes)
    {
        if (n.startSeconds + 1.0e-6 < first->startSeconds)
            continue;

        // phraseId is -1 on a chart whose phrases did not survive a round trip.
        // Falling back to "one repetition's worth of beats" keeps a diagram in
        // that case rather than drawing the entire exercise.
        if (phrase >= 0 ? n.phraseId != phrase
                        : n.startSeconds >= first->startSeconds + beatSeconds * 16.0)
            continue;

        if ((int) d.steps.size() >= kMaxSteps)
            break;

        // Real silence between the notes of a pattern is part of the pattern —
        // the breath in a long-tone drill, the gap in an octave leap — so it is
        // drawn rather than closed up.
        if (previousEnd > 0.0 && n.startSeconds - previousEnd > beatSeconds * 0.4)
        {
            DiagramStep rest;
            rest.rest  = true;
            rest.beats = std::max (0.25, std::round ((n.startSeconds - previousEnd)
                                                       / beatSeconds * 4.0) / 4.0);
            d.steps.push_back (rest);
        }

        DiagramStep step;
        step.label = n.syllable;
        step.midi  = n.midi;
        step.beats = beatsOf (n, beatSeconds);

        // Drums label their hits R/L/K/S/H and have no pitch to show; every
        // other instrument's syllable is already its solfege or note name.
        if (! Instruments::get (spec.instrument).pitched)
            step.midi = -1;

        d.steps.push_back (step);
        previousEnd = n.endSeconds();
    }

    if (d.steps.empty())
        return d;

    // The rudiments' accent: the first stroke of each group of four is what
    // keeps a paradiddle's shape audible, and the how-to says so in words.
    if (! Instruments::get (spec.instrument).pitched)
    {
        int played = 0;

        for (auto& s : d.steps)
            if (! s.rest)
                s.accent = (played++ % 4) == 0;
    }

    //--------------------------------------------------------------------------
    // The position picture.
    //--------------------------------------------------------------------------
    std::vector<int> pitches;

    for (const auto& s : d.steps)
        if (! s.rest && s.midi >= 0)
            pitches.push_back (s.midi);

    if (pitches.empty())
    {
        d.kind = DiagramKind::none;
        return d;
    }

    d.lowestMidi  = *std::min_element (pitches.begin(), pitches.end());
    d.highestMidi = *std::max_element (pitches.begin(), pitches.end());

    switch (d.kind)
    {
        case DiagramKind::fretboard:
        {
            d.openStrings = spec.instrument == InstrumentId::bass ? bassTuning()
                                                                  : guitarTuning();

            // Distinct pitches only: a run that returns to its root does not
            // need the same dot chosen twice, and a duplicate would fight the
            // "prefer more strings" tie-break.
            auto distinct = pitches;
            std::sort (distinct.begin(), distinct.end());
            distinct.erase (std::unique (distinct.begin(), distinct.end()), distinct.end());

            d.frets = fretPositionsFor (distinct, d.openStrings, d.fretSpan, d.firstFret);

            // Nothing playable on this instrument's strings — a bass exercise
            // written above the fretboard, say. The strip alone is honest; a
            // fretboard with no dots on it is not.
            if (d.frets.empty())
                d.kind = DiagramKind::none;

            break;
        }

        case DiagramKind::keyboard:
        {
            d.litKeys = pitches;
            std::sort (d.litKeys.begin(), d.litKeys.end());
            d.litKeys.erase (std::unique (d.litKeys.begin(), d.litKeys.end()),
                             d.litKeys.end());

            // Whole octaves, from the C at or below the lowest note to the B at
            // or above the highest: a keyboard that started mid-octave would be
            // a keyboard nobody has ever seen.
            d.lowestKeyMidi  = d.lowestMidi - ((d.lowestMidi % 12) + 12) % 12;
            d.highestKeyMidi = d.highestMidi + (11 - (((d.highestMidi % 12) + 12) % 12));

            // At least one octave, at most three — beyond that the keys are too
            // narrow to tell apart and the picture stops being a keyboard.
            while (d.highestKeyMidi - d.lowestKeyMidi < 11)
                d.highestKeyMidi += 12;

            while (d.highestKeyMidi - d.lowestKeyMidi > 35)
                d.highestKeyMidi -= 12;

            break;
        }

        case DiagramKind::contour:
        case DiagramKind::none:
            break;
    }

    return d;
}

} // namespace pr
