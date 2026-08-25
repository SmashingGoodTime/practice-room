#include "Instrument.h"

namespace pr
{

namespace
{
    // clang-format off
    const InstrumentProfile kProfiles[] =
    {
        // Voice keeps the historical constants exactly: the same 36-84 range the
        // exercise generator and the target-note parameter have always used, and
        // the same 25/100 cent tolerances DESIGN.md section 6 was calibrated with.
        { InstrumentId::voice,  "Voice",
          true,
          36, 84,
          48, 72,
          60, 72,
          25.0f, 100.0f,
          80.0f, 1100.0f,
          12.0f },

        // Guitar: low E (40) to E5-ish. The box is where pentatonic practice
        // actually lives; above ~76 the mic hears more pick noise than pitch.
        { InstrumentId::guitar, "Guitar",
          true,
          40, 76,
          40, 64,
          52, 84,
          20.0f, 90.0f,
          70.0f, 800.0f,
          19.0f },

        // Bass: four strings, E1 (28) to a generous G3-plus. The detector floor
        // has to reach 41 Hz or the open E string simply does not exist.
        { InstrumentId::bass,   "Bass",
          true,
          28, 60,
          28, 48,
          33, 80,
          25.0f, 100.0f,
          35.0f, 320.0f,
          26.0f },

        // Piano: two octaves below middle C to two well above. Scored tightest —
        // an in-tune piano IS the reference the other instruments are tuned to.
        // The search range is the one place a piano needs more than the voice
        // constants: 27 Hz reaches A0, and the ceiling has to clear the profile's
        // OWN top note (MIDI 96 = C7 = 2093 Hz). At 1100 — the inherited Free
        // Sing constant — everything above D6 was simply not heard in free play.
        { InstrumentId::piano,  "Piano",
          true,
          36, 96,
          48, 72,
          60, 72,
          15.0f, 80.0f,
          27.0f, 2200.0f,
          24.0f },

        // Drums: unpitched. The MIDI numbers below are only the display lanes
        // the drum exercise generator writes its kick/snare/hat lines on.
        { InstrumentId::drums,  "Drums",
          false,
          24, 96,
          48, 72,
          60, 85,
          25.0f, 100.0f,
          50.0f, 2000.0f,
          12.0f },
    };
    // clang-format on
}

//==============================================================================
const InstrumentProfile& Instruments::get (InstrumentId id)
{
    for (const auto& p : kProfiles)
        if (p.id == id)
            return p;

    return kProfiles[0];
}

const InstrumentProfile* Instruments::findByName (const juce::String& name)
{
    for (const auto& p : kProfiles)
        if (name.equalsIgnoreCase (p.name))
            return &p;

    return nullptr;
}

} // namespace pr
