/*
    ==========================================================================

    VoiceType.h — putting a name to a measured range.

    The range finder asks for two notes: the lowest the singer is comfortable
    on and the highest. That is enough to transpose their warm-ups, which is
    what it was built for — and it is also the first thing anybody wants a name
    for. "Am I a tenor?" is the question every singer asks in their first
    lesson, and answering it with two MIDI numbers and a shrug is a wasted
    teaching moment.

    WHAT THIS IS, AND WHAT IT IS NOT
    --------------------------------
    It is a RANGE MATCH. Real voice classification is not: teachers weigh
    tessitura (where the voice is comfortable for a long time, not where it can
    reach), timbre, the location of the passaggio, and how the voice behaves
    when it is tired. Two singers with identical ranges are routinely classified
    differently, and a beginner's range grows for years.

    So the answer here is deliberately framed as "the type your range most
    resembles" and the screen that shows it says so out loud. Getting that
    framing wrong is worse than not answering: a fifteen-year-old told flatly
    that they are a bass will sing like one, including the parts of it that are
    not true yet.

    HOW IT DECIDES: THE MIDDLE, NOT THE ENDS
    ----------------------------------------
    Matching the measured endpoints against the canonical ones looks like the
    obvious method and is in fact degenerate. Every canonical range in the table
    below is exactly two octaves wide, so minimising |low error| + |high error|
    has the same value anywhere the measured range sits INSIDE the canonical
    one — a plateau, not a minimum, and the winner would be decided by floating
    point noise. Worse, the finder measures COMFORTABLE notes, which is a
    narrower span than the canonical full range by an amount that varies per
    singer, so both endpoint errors carry the same unknown bias.

    The centre carries neither problem: it is unbiased under a symmetric
    narrowing, and it puts a unique canonical centre nearest to it. Where two
    are nearly equidistant the match reports BOTH, because "tenor, close to
    baritone" is the honest answer and is also the more useful one.

    THREADING: pure functions over constants. No state anywhere.

    ==========================================================================
*/

#pragma once

#include <juce_core/juce_core.h>

namespace pr
{

//==============================================================================
enum class VoiceType
{
    bass,
    baritone,
    tenor,
    contralto,
    mezzoSoprano,
    soprano
};

//==============================================================================
struct VoiceTypeInfo
{
    VoiceType id;

    /** What it is called, e.g. "Mezzo-soprano". */
    const char* name;

    /** One line on what the voice is FOR, in the terms a student can use
        tomorrow — which part they will be handed in a choir, and what the
        register actually does. Not a physiological description. */
    const char* summary;

    /** The canonical full range, in MIDI. Two octaves each, which is the
        standard classroom table and the reason the centre is what gets matched
        (see the header comment).

        NOTE ON NOTE NAMES: these are the SCIENTIFIC-pitch ranges — bass E2-E4,
        soprano C4-C6 — but this app displays middle C as C3 (see
        NoteNaming.h), so on screen the same numbers read an octave lower.
        Which is exactly why nothing here stores a note NAME: every name the
        user sees is derived from these numbers by midiNoteName(). */
    int lowMidi;
    int highMidi;

    int centreMidi() const noexcept { return (lowMidi + highMidi) / 2; }
};

//==============================================================================
namespace VoiceTypes
{

constexpr int kCount = 6;

/** The six, lowest first. */
const VoiceTypeInfo* all() noexcept;

const VoiceTypeInfo& get (VoiceType) noexcept;

//==============================================================================
struct Match
{
    /** False when there was nothing sensible to classify — an unmeasured or
        inverted range. Every other field is then meaningless. */
    bool valid = false;

    VoiceType best = VoiceType::tenor;

    /** The runner-up. Always filled in when `valid`: even a clear match is
        worth showing next to its neighbour, because "and the one below it
        starts here" is how a singer learns to place themselves. */
    VoiceType neighbour = VoiceType::tenor;

    /** True when `best` and `neighbour` are too close together for naming only
        one of them to be honest. */
    bool borderline = false;

    int centreMidi    = 0;
    int spanSemitones = 0;

    /** True when the measured range is under an octave — which is not a voice
        type, it is a range finder that was cut short or a singer who did not
        push. The caller should say so rather than dressing the guess up. */
    bool spanIsThin = false;
};

/** Matches a measured comfortable range against the table. `lowMidi` and
    `highMidi` are as the range finder stored them. */
Match classify (int lowMidi, int highMidi) noexcept;

/** "Baritone", or "Tenor, close to baritone" when the match is borderline. */
juce::String describe (const Match&);

} // namespace VoiceTypes

} // namespace pr
