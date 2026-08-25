/*
    ==========================================================================

    test_instruments.cpp — Instrument profiles and per-instrument exercises.

    WHAT IS WORTH ASSERTING HERE
    ----------------------------
    Everything downstream treats an exercise as an ordinary chart, so a bad
    profile or a bad generator does not fail loudly — it produces a chart that
    LOOKS plausible on the highway while being unusable for its instrument.
    The checks below assert the properties a player would notice within one
    exercise:

      - every profile contains its own default root and tempo;
      - every exercise's generated notes sit inside its profile's range
        (the whole-exercise shift is what guarantees this, so a violation means
        the shift itself broke);
      - drum charts carry no pitch reference beats and label their hits with
        hand/voice letters rather than note names;
      - the onset detector fires once per synthetic strike, not per sample of
        ringing tail (this is the property the whole rhythm-only mode rides on).

    ==========================================================================
*/

#include <juce_core/juce_core.h>

#include <cmath>
#include <iostream>
#include <vector>

#include "app/Instrument.h"
#include "chart/Chart.h"
#include "dsp/OnsetDetector.h"
#include "exercise/ExerciseLibrary.h"

namespace pr
{

namespace
{
    int failures = 0;
    int checks = 0;

    void check (bool ok, const juce::String& name, const juce::String& detail = {})
    {
        ++checks;

        if (! ok)
            ++failures;

        std::cout << (ok ? "[PASS] " : "[FAIL] ")
                  << name.paddedRight (' ', 62).toStdString();

        if (detail.isNotEmpty())
            std::cout << detail.toStdString();

        std::cout << std::endl;
    }

} // namespace

} // namespace pr

using namespace pr;

//==============================================================================
int main()
{
    //======================================================================
    // Profiles are self-consistent.
    //======================================================================
    for (int i = 0; i < Instruments::kNumInstruments; ++i)
    {
        const auto& p = Instruments::get ((InstrumentId) i);
        const auto id = juce::String (p.name);

        check (p.lowestRootMidi >= p.lowestMidi && p.highestRootMidi <= p.highestMidi,
               id + ": root menu inside practice range");
        check (p.defaultRootMidi >= p.lowestRootMidi && p.defaultRootMidi <= p.highestRootMidi,
               id + ": default root inside root menu");
        check (p.detectorMinHz > 0.0f && p.detectorMaxHz > p.detectorMinHz,
               id + ": detector search range ordered");
    }

    // The bass floor must reach the open E string: 41.2 Hz. This is the exact
    // regression the voice-era 80 Hz constant would have shipped.
    check (Instruments::get (InstrumentId::bass).detectorMinHz < 41.2f,
           "bass: detector reaches the open E string");

    //======================================================================
    // The free-play CEILING must clear the profile's own top note, or that
    // instrument's highest exercises are inaudible to the detector with no
    // chart loaded — which looks exactly like a dead microphone.
    //
    // There is deliberately no mirrored FLOOR assertion. Voice floors at
    // 80 Hz, above its own nominal C2 (65.4 Hz), because MPM octave-halving
    // costs a singer more than the bottom few semitones are worth; that is a
    // documented trade (DESIGN.md section 5). A ceiling buys nothing in
    // exchange, so there is no reason for one to sit below its own range.
    //======================================================================
    for (int i = 0; i < Instruments::kNumInstruments; ++i)
    {
        const auto& p = Instruments::get ((InstrumentId) i);

        if (! p.pitched)
            continue;

        const auto topHz = 440.0f * std::pow (2.0f, (float) (p.highestMidi - 69) / 12.0f);

        check (p.detectorMaxHz >= topHz,
               juce::String (p.name) + ": detector reaches its own top note",
               "top note " + juce::String (topHz, 1) + " Hz, detector max "
                 + juce::String (p.detectorMaxHz, 1) + " Hz");
    }

    check (! Instruments::get (InstrumentId::drums).pitched,
           "drums: profile is unpitched");

    // Lookup by name round-trips; unknown names do not invent an instrument.
    check (Instruments::findByName ("guitar") != nullptr
             && Instruments::findByName ("GUITAR ") == nullptr,
           "findByName: case-insensitive, no fuzzy match");

    //======================================================================
    // Every definition's exercise generates inside its own instrument.
    //======================================================================
    for (const auto& def : ExerciseLibrary::getAll())
    {
        const auto spec = ExerciseLibrary::makeDefaultSpec (
            def.kind, Instruments::get (def.instrument).defaultRootMidi,
            90, ExerciseLibrary::kMediumSeconds);

        check (spec.instrument == def.instrument,
               juce::String (def.name) + ": spec carries the definition's instrument");

        int lowest = 0, highest = 0;
        ExerciseLibrary::getMidiRange (spec, lowest, highest);

        const auto& p = Instruments::get (def.instrument);

        check (lowest >= p.lowestMidi && highest <= p.highestMidi,
               juce::String (def.name) + ": generated range inside profile");

        juce::String error;
        auto chart = ExerciseLibrary::buildChart (spec, error);

        check (chart != nullptr, juce::String (def.name) + ": builds a chart", error);

        if (chart != nullptr && ! p.pitched)
        {
            // Drum charts: every hit labelled with a hand or voice letter —
            // never a solfege syllable or a note name.
            bool labelsClean = true;

            for (const auto& n : chart->getNotes())
                if (juce::String ("RLKSH").contains (n.syllable)
                      && n.syllable.length() == 1)
                    continue;
                else
                    labelsClean = false;

            check (labelsClean, juce::String (def.name) + ": hits labelled R/L/K/S/H");
            check (spec.referenceBeats == 0,
                   juce::String (def.name) + ": no pitch reference beats");
        }
    }

    //======================================================================
    // A transposing guitar drill stays in range across its whole climb.
    //======================================================================
    {
        auto spec = ExerciseLibrary::makeDefaultSpec (ExerciseSpec::Kind::spiderWalk,
                                                      52, 72, ExerciseLibrary::kLongSeconds);
        spec.repeats = 40;   // far past any length preset: stress the climb

        int lowest = 0, highest = 0;
        ExerciseLibrary::getMidiRange (spec, lowest, highest);
        const auto& g = Instruments::get (InstrumentId::guitar);

        check (lowest >= g.lowestMidi && highest <= g.highestMidi,
               "spider walk at max repeats: triangle climb stays in range");
    }

    //======================================================================
    // OnsetDetector: one strike -> one active window.
    //======================================================================
    {
        OnsetDetector det;
        det.prepare (16000.0);

        constexpr int hop = 128;
        std::vector<float> silence (hop, 0.0f);
        std::vector<float> strike (hop, 0.0f);

        // A hit: loud impulse followed by decaying ring inside one hop.
        strike[0] = 0.9f;

        for (int i = 1; i < hop; ++i)
            strike[(size_t) i] = 0.5f * std::exp (-i / 30.0f) * std::sin (i * 0.7f);

        int activeWindows = 0;
        int onsetsSeen = 0;
        bool previousActive = false;

        // Two strikes, two seconds apart.
        for (int frame = 0; frame < 500; ++frame)
        {
            const bool isStrike = (frame == 100 || frame == 350);
            const auto& buf = isStrike ? strike : silence;

            const bool active = det.pushHop (buf.data(), hop);

            if (active && ! previousActive)
                ++onsetsSeen;

            previousActive = active;

            if (active)
                ++activeWindows;
        }

        check (onsetsSeen == 2, "onset detector: exactly one rising edge per strike",
               "saw " + juce::String (onsetsSeen));
        check (activeWindows >= 2 && activeWindows < 60,
               "onset detector: active tail is bounded",
               "active hops: " + juce::String (activeWindows));
    }

    //==========================================================================
    std::cout << "-------------------------" << std::endl;

    if (failures == 0)
        std::cout << "ALL " << checks << " CHECKS PASSED" << std::endl;
    else
        std::cout << failures << " of " << checks << " CHECKS FAILED" << std::endl;

    return failures == 0 ? 0 : 1;
}
