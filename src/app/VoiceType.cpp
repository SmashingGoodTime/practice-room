#include "VoiceType.h"

#include <cmath>
#include <limits>

namespace pr
{

namespace
{
    // clang-format off
    /** The classroom table: six types, two octaves each, evenly overlapping.
        Scientific pitch in the comments; MIDI is what the code uses, because
        this app names middle C as C3 (see NoteNaming.h) and a hardcoded name
        would be an octave out on every screen it reached. */
    const VoiceTypeInfo kVoiceTypes[VoiceTypes::kCount] =
    {
        { VoiceType::bass,         "Bass",           // E2 - E4
          "The floor of a choir. Roots and fifths under everything else, and "
          "the one part that is missed the moment it is not there.",
          40, 64 },

        { VoiceType::baritone,     "Baritone",       // A2 - A4
          "The most common male voice by a long way. Strong in the middle "
          "rather than at either end, which is where most songs actually live.",
          45, 69 },

        { VoiceType::tenor,        "Tenor",          // C3 - C5
          "The high male voice, and the one that carries a melody over a band. "
          "The work is the top fourth of the range, every time.",
          48, 72 },

        { VoiceType::contralto,    "Contralto",      // F3 - F5
          "The lowest of the female voices and the rarest. Dark and even, and "
          "it holds the harmony line most choirs are short of.",
          53, 77 },

        { VoiceType::mezzoSoprano, "Mezzo-soprano",  // A3 - A5
          "The most common female voice. Warm in the middle with a real top to "
          "it, which is why so much pop writing sits exactly here.",
          57, 81 },

        { VoiceType::soprano,      "Soprano",        // C4 - C6
          "The highest voice, and the one that usually has the tune. Carries "
          "above a full arrangement without being loud.",
          60, 84 }
    };
    // clang-format on

    /** How much closer the best centre has to be than the runner-up before
        naming only the best is honest.

        The canonical centres are three to five semitones apart, so a whole tone
        of separation is a real preference rather than rounding — and anything
        inside it genuinely IS a borderline voice, which is a thing that exists
        and that singers are told about by teachers all the time. */
    constexpr int kBorderlineSemitones = 2;

    /** Under this the measurement is too narrow to classify. An octave is not
        an ambitious ask — it is what a comfortable range IS, near enough — so
        a smaller answer is a finder that got a shrug, not a discovery. */
    constexpr int kThinSpanSemitones = 12;
}

//==============================================================================
const VoiceTypeInfo* VoiceTypes::all() noexcept
{
    return kVoiceTypes;
}

const VoiceTypeInfo& VoiceTypes::get (VoiceType id) noexcept
{
    for (const auto& v : kVoiceTypes)
        if (v.id == id)
            return v;

    // Unreachable while the table covers the enum, and the table is the enum's
    // only definition of itself. Returning the middle of the six rather than
    // the first: a wrong answer that is wrong by three types is worse than one
    // that is wrong by one.
    return kVoiceTypes[2];
}

//==============================================================================
VoiceTypes::Match VoiceTypes::classify (int lowMidi, int highMidi) noexcept
{
    Match m;

    if (lowMidi <= 0 || highMidi <= 0 || highMidi <= lowMidi)
        return m;

    m.valid         = true;
    m.centreMidi    = (lowMidi + highMidi) / 2;
    m.spanSemitones = highMidi - lowMidi;
    m.spanIsThin    = m.spanSemitones < kThinSpanSemitones;

    // Two smallest distances in one pass. Six entries, so there is nothing to
    // gain from sorting and something to lose: the table's order is meaningful
    // (lowest voice first) and every caller relies on it.
    int bestIndex = 0, bestDistance = std::abs (m.centreMidi - kVoiceTypes[0].centreMidi());
    int nextIndex = 0, nextDistance = std::numeric_limits<int>::max();

    for (int i = 1; i < kCount; ++i)
    {
        const auto d = std::abs (m.centreMidi - kVoiceTypes[i].centreMidi());

        if (d < bestDistance)
        {
            nextIndex = bestIndex;  nextDistance = bestDistance;
            bestIndex = i;          bestDistance = d;
        }
        else if (d < nextDistance)
        {
            nextIndex = i;          nextDistance = d;
        }
    }

    m.best       = kVoiceTypes[bestIndex].id;
    m.neighbour  = kVoiceTypes[nextIndex].id;
    m.borderline = (nextDistance - bestDistance) < kBorderlineSemitones;

    return m;
}

//==============================================================================
juce::String VoiceTypes::describe (const Match& m)
{
    if (! m.valid)
        return {};

    const juce::String best (get (m.best).name);

    if (! m.borderline)
        return best;

    // Lower-cased, because it is the second half of a sentence rather than a
    // second label: "Tenor, close to baritone" is a teacher talking, "Tenor,
    // close to Baritone" is a form being filled in.
    return best + ", close to " + juce::String (get (m.neighbour).name).toLowerCase();
}

} // namespace pr
