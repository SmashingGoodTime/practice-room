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
        ringing tail (this is the property the whole rhythm-only mode rides on);
      - a measured range is matched to the voice type a teacher would name, and
        an unmeasurable one is refused rather than guessed at.

    ==========================================================================
*/

#include <juce_core/juce_core.h>

#include <cmath>
#include <algorithm>
#include <iostream>
#include <vector>

#include "app/Instrument.h"
#include "chart/Chart.h"
#include "dsp/OnsetDetector.h"
#include "exercise/ExerciseDiagram.h"
#include "exercise/ExerciseLibrary.h"
#include "ui/NoteNaming.h"
#include "app/StudentProfile.h"
#include "app/VoiceType.h"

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
    // Nashville numbers and the third naming mode.
    //
    // Theory Foundations reads degrees by ear first, so the generated
    // syllables must be degrees OF THE ROOT — transposition-invariant, the
    // whole reason the camp teaches this vocabulary.
    //==========================================================================
    {
        check (nashvilleNumber (0) == "1",  "nashville: root is 1");
        check (nashvilleNumber (7) == "5",  "nashville: fifth is 5");
        check (nashvilleNumber (12) == "1", "nashville: octave wraps to 1");
        check (nashvilleNumber (-12) == "1","nashville: octave below wraps to 1");
        check (nashvilleNumber (4) == "3",  "nashville: major third is 3");
        check (nashvilleNumber (10) == "#6","nashville: minor seventh is #6");

        ExerciseSpec spec;
        spec.kind = ExerciseSpec::Kind::majorScale;
        spec.rootMidi = 57;                       // A2 — deliberately not C

        spec.lyricNaming = ExerciseSpec::LyricNaming::nashville;

        juce::String error;
        auto chart = ExerciseLibrary::buildChart (spec, error);

        check (chart != nullptr, "nashville exercise builds",
               error);

        if (chart != nullptr)
        {
            const auto& notes = chart->getNotes();

            bool degreesRelative = true;
            bool sawDegreeOne = false;

            for (const auto& n : notes)
            {
                const int degree = ((n.midi - spec.rootMidi) % 12 + 12) % 12;
                const juce::String expected = nashvilleNumber (degree);

                if (n.syllable != expected)
                    degreesRelative = false;

                if (degree == 0 && n.syllable == "1")
                    sawDegreeOne = true;
            }

            check (degreesRelative,
                   "nashville syllables are degrees of the exercise root");
            check (sawDegreeOne, "nashville: the root is labelled 1");
        }

        // Solfege still works after the enum change — a silent regression here
        // would reach the classroom as gibberish syllables on every warm-up.
        spec.lyricNaming = ExerciseSpec::LyricNaming::solfege;
        chart = ExerciseLibrary::buildChart (spec, error);

        if (chart != nullptr && ! chart->getNotes().empty())
            check (chart->getNotes().front().syllable == "do",
                   "solfege: root of a major scale is do");
        else
            check (false, "solfege exercise builds");

        spec.lyricNaming = ExerciseSpec::LyricNaming::letters;
        chart = ExerciseLibrary::buildChart (spec, error);

        if (chart != nullptr && ! chart->getNotes().empty())
            check (chart->getNotes().front().syllable == "A2",
                   "letters: root names the actual pitch");
        else
            check (false, "letters exercise builds");
    }

    //==========================================================================
    // Student profiles: round-trip through disk, and name validation.
    //==========================================================================
    {
        StudentProfile p;
        p.name            = "_pr_test_student";
        p.instrumentName  = "Voice";
        p.rangeLowMidi    = 48;
        p.rangeHighMidi   = 72;
        p.rangeKnown      = true;
        p.rootMidi        = 57;
        p.bpm             = 84;
        p.tFullCents      = 25.0f;
        p.tZeroCents      = 100.0f;
        p.inputLatencyMs  = 170;
        p.outputLatencyMs = 210;

        check (StudentProfiles::save (p), "profile save round one");

        StudentProfile loaded;
        check (StudentProfiles::load ("_pr_test_student", loaded),
               "profile load finds saved student");
        check (loaded.rangeKnown && loaded.rangeLowMidi == 48
                 && loaded.rangeHighMidi == 72 && loaded.rootMidi == 57
                 && loaded.bpm == 84 && loaded.inputLatencyMs == 170,
               "profile fields survive the round trip");

        check (StudentProfiles::isValidName ("Jordan K."),
               "names with spaces and dots are legal");
        check (! StudentProfiles::isValidName (""),
               "an empty name is not a student");
        check (! StudentProfiles::isValidName ("   "),
               "whitespace is not a student");
        check (! StudentProfiles::isValidName (".hidden"),
               "a leading dot would hide the file - rejected");

        check (StudentProfiles::appendHistory ("_pr_test_student",
                                               "2026-08-25T10:00:00Z",
                                               "demo", "Demo Song",
                                               88.0f, -4.2f, "Solid take.",
                                               juce::File ("/tmp/x.wav")),
               "history append succeeds");

        const auto history = StudentProfiles::readHistory ("_pr_test_student");
        check (history.size() == 1, "history reads back one entry",
               "size: " + juce::String (history.size()));

        // Clean up: the test must leave no phantom student behind.
        StudentProfiles::directory().getChildFile ("_pr_test_student.json")
                                    .deleteFile();
        StudentProfiles::directory()
            .getChildFile ("_pr_test_student.history.jsonl").deleteFile();

        StudentProfile gone;
        check (! StudentProfiles::load ("_pr_test_student", gone),
               "cleanup removed the test student");
    }

    //==========================================================================
    // The instruction text actually survives the trip to the screen.
    //
    // juce::String(const char*) decodes as CharPointer_ASCII and mangles any
    // byte above 127 — silently, in Release. The prose in ExerciseLibrary is
    // full of em dashes, so every instruction the app displayed was cut off at
    // the first one. Nothing failed; the words just were not there.
    //
    // These checks are about the ACCESSORS, not the table: they are what the
    // app calls, and the fix belongs in them so a new exercise written with a
    // proper dash in it does not silently lose half its instruction.
    {
        int withDashes = 0;

        for (const auto& def : ExerciseLibrary::getAll())
        {
            const auto name    = ExerciseLibrary::getName (def.kind);
            const auto purpose = ExerciseLibrary::getPurpose (def.kind);
            const auto howTo   = ExerciseLibrary::getHowTo (def.kind);

            // The mangled form of a UTF-8 lead byte read as Latin-1. If this
            // appears, the ASCII constructor is back.
            for (const auto& text : { name, purpose, howTo })
            {
                check (! text.containsChar (juce::juce_wchar (0x00e2)),
                       "exercise text is not mojibake: " + juce::String (def.name),
                       text.substring (0, 60));

                check (text.isNotEmpty(),
                       "exercise text is present: " + juce::String (def.name));
            }

            // The whole instruction arrives, not just the part before the dash.
            check (howTo.length() >= 80,
                   "how-to is a whole instruction: " + juce::String (def.name),
                   juce::String (howTo.length()) + " chars");

            if (howTo.containsChar (juce::juce_wchar (0x2014)))
                ++withDashes;
        }

        // If the table stops using em dashes entirely this check stops proving
        // anything, so say so rather than passing vacuously.
        check (withDashes > 0,
               "at least one how-to still carries a real em dash to decode",
               juce::String (withDashes) + " of "
                 + juce::String ((int) ExerciseLibrary::getAll().size()));
    }

    //==========================================================================
    // The diagram: the exercise as a picture, derived from its own chart.
    //
    // The value of deriving it is that it cannot go stale — and the cost is that
    // a derivation bug produces a picture that is confidently wrong rather than
    // obviously missing. A fretboard diagram showing the right notes in the
    // wrong POSITION is a plausible-looking lie, and the player would learn it.
    //==========================================================================
    {
        for (const auto& def : ExerciseLibrary::getAll())
        {
            const auto spec = ExerciseLibrary::makeDefaultSpec (
                def.kind, Instruments::get (def.instrument).defaultRootMidi,
                90, ExerciseLibrary::kMediumSeconds);

            juce::String error;
            auto chart = ExerciseLibrary::buildChart (spec, error);

            if (chart == nullptr)
            {
                check (false, "diagram: its exercise builds at all: "
                                + juce::String (def.name), error);
                continue;
            }

            const auto d = Diagrams::build (*chart, spec);

            check (! d.isEmpty(),
                   "diagram: every exercise produces one: " + juce::String (def.name));

            // ONE REPETITION. The whole point of the picture is the shape you
            // repeat; drawn in full, the interval drill is eighty cells that
            // answer nothing.
            check ((int) d.steps.size() <= Diagrams::kMaxSteps,
                   "diagram: is one repetition, not the whole exercise: "
                     + juce::String (def.name),
                   juce::String ((int) d.steps.size()) + " steps vs "
                     + juce::String ((int) chart->getNotes().size()) + " chart notes");

            check (d.noteCount() > 0,
                   "diagram: has at least one note in it: " + juce::String (def.name));

            switch (Diagrams::kindFor (def.instrument))
            {
                case DiagramKind::fretboard:
                {
                    // A pitch is playable at up to six places on a guitar and
                    // only one set of them is "in position". Every dot inside a
                    // five-fret window is what makes the picture the exercise
                    // rather than merely the right notes.
                    bool inPosition = true;
                    int  badFinger = -1;

                    for (const auto& f : d.frets)
                    {
                        if (f.fret != 0 && (f.fret < d.firstFret
                                              || f.fret >= d.firstFret + d.fretSpan))
                            inPosition = false;

                        if (f.finger < 0 || f.finger > 4)
                            badFinger = f.finger;

                        // An open string has no finger on it, by definition.
                        if (f.fret == 0 && f.finger != 0)
                            badFinger = f.finger;
                    }

                    check (! d.frets.empty(),
                           "diagram: the fretboard has dots on it: " + juce::String (def.name));

                    check (inPosition,
                           "diagram: every dot is inside one hand position: "
                             + juce::String (def.name),
                           "first fret " + juce::String (d.firstFret));

                    check (badFinger < 0,
                           "diagram: no dot claims a fifth finger: " + juce::String (def.name),
                           "finger " + juce::String (badFinger));

                    // And the dots are the notes: a diagram of the right shape
                    // on the wrong pitches is the worst of both.
                    bool pitchesMatch = true;

                    for (const auto& f : d.frets)
                        if (f.midi != d.openStrings[(size_t) f.stringIndex] + f.fret)
                            pitchesMatch = false;

                    check (pitchesMatch,
                           "diagram: each dot's string and fret really sound its note: "
                             + juce::String (def.name));
                    break;
                }

                case DiagramKind::keyboard:
                {
                    check (! d.litKeys.empty(),
                           "diagram: the keyboard has keys lit: " + juce::String (def.name));

                    // Whole octaves, or it is not a keyboard anybody has seen.
                    check (d.lowestKeyMidi % 12 == 0,
                           "diagram: the keyboard starts on a C: " + juce::String (def.name),
                           juce::String (d.lowestKeyMidi));

                    check ((d.highestKeyMidi - d.lowestKeyMidi + 1) % 12 == 0,
                           "diagram: the keyboard is whole octaves: " + juce::String (def.name),
                           juce::String (d.highestKeyMidi - d.lowestKeyMidi + 1) + " keys");

                    bool allInRange = true;

                    for (const auto k : d.litKeys)
                        if (k < d.lowestKeyMidi || k > d.highestKeyMidi)
                            allInRange = false;

                    check (allInRange,
                           "diagram: every lit key is on the drawn keyboard: "
                             + juce::String (def.name));
                    break;
                }

                case DiagramKind::contour:
                    check (d.highestMidi >= d.lowestMidi,
                           "diagram: the contour has a range: " + juce::String (def.name));
                    break;

                case DiagramKind::none:
                    // Drums. The sticking IS the picture, so the strip has to
                    // carry the labels — an unlabelled row of cells would be a
                    // rudiment with the rudiment taken out.
                    if (! Instruments::get (def.instrument).pitched)
                    {
                        bool labelled = true, accented = false;

                        for (const auto& step : d.steps)
                        {
                            if (! step.rest && step.label.isEmpty())
                                labelled = false;

                            if (step.accent)
                                accented = true;
                        }

                        check (labelled,
                               "diagram: every drum hit says which hand: "
                                 + juce::String (def.name));

                        check (accented,
                               "diagram: the drum strip marks the group of four: "
                                 + juce::String (def.name));
                    }
                    break;
            }
        }
    }

    //==========================================================================
    // Fret positions, directly.
    //==========================================================================
    {
        const auto& guitar = Diagrams::guitarTuning();

        // A chromatic run of four, which is the spider walk. It has to land as
        // four adjacent frets on ONE string rather than scattered across the
        // neck, or the picture describes a different exercise.
        int firstFret = 0;
        const auto walk = Diagrams::fretPositionsFor ({ 60, 61, 62, 63 }, guitar, 5, firstFret);

        check (walk.size() == 4, "frets: a four-note chromatic run places every note",
               juce::String ((int) walk.size()));

        if (walk.size() == 4)
        {
            int lowest = 99, highest = -1;
            bool oneString = true;

            for (const auto& f : walk)
            {
                lowest  = juce::jmin (lowest, f.fret);
                highest = juce::jmax (highest, f.fret);

                if (f.stringIndex != walk.front().stringIndex)
                    oneString = false;
            }

            check (highest - lowest <= 4,
                   "frets: a chromatic four sits inside one hand position",
                   "frets " + juce::String (lowest) + "-" + juce::String (highest));

            // ON ONE STRING. This is the check the first version of this file
            // did NOT have, and its absence let a genuinely wrong diagram pass:
            // the spider walk came out scattered over the A, D and G strings,
            // every dot dutifully inside the five-fret window and the picture
            // describing an exercise nobody asked for. "In position" is not the
            // same claim as "in one place", and only the drawing showed it.
            check (oneString,
                   "frets: four adjacent chromatic frets stay on ONE string",
                   "strings " + juce::String (walk[0].stringIndex)
                     + juce::String (walk[1].stringIndex)
                     + juce::String (walk[2].stringIndex)
                     + juce::String (walk[3].stringIndex));
        }

        // And the same claim about the exercise the rule exists for, generated
        // rather than hand-written: the spider walk at its own default root.
        {
            const auto spec = ExerciseLibrary::makeDefaultSpec (
                ExerciseSpec::Kind::spiderWalk,
                Instruments::get (InstrumentId::guitar).defaultRootMidi, 90);

            juce::String err;

            if (auto walkChart = ExerciseLibrary::buildChart (spec, err))
            {
                const auto d = Diagrams::build (*walkChart, spec);

                bool oneString = ! d.frets.empty();

                for (const auto& f : d.frets)
                    if (f.stringIndex != d.frets.front().stringIndex)
                        oneString = false;

                check (oneString,
                       "frets: the generated spider walk is four frets on one string",
                       juce::String ((int) d.frets.size()) + " dots");
            }
        }

        // The pentatonic box is the OPPOSITE claim, and the rule has to serve
        // both: two octaves cannot fit on one string inside a hand position, so
        // this one must spread across the neck.
        {
            const auto spec = ExerciseLibrary::makeDefaultSpec (
                ExerciseSpec::Kind::pentatonicBoxRun,
                Instruments::get (InstrumentId::guitar).defaultRootMidi, 90);

            juce::String err;

            if (auto boxChart = ExerciseLibrary::buildChart (spec, err))
            {
                const auto d = Diagrams::build (*boxChart, spec);

                std::vector<bool> used (d.openStrings.size(), false);

                for (const auto& f : d.frets)
                    if (f.stringIndex >= 0 && f.stringIndex < (int) used.size())
                        used[(size_t) f.stringIndex] = true;

                const auto count = (int) std::count (used.begin(), used.end(), true);

                check (count >= 3,
                       "frets: the pentatonic box really is a box, not a climb",
                       juce::String (count) + " strings used");
            }
        }

        // An open low E belongs at the NUT, not at the first fret: fret 0 is
        // available from every window, and a diagram that pushed it to fret 1
        // would be telling the player to fret a string they should let ring.
        int openFirst = 0;
        const auto open = Diagrams::fretPositionsFor ({ 40 }, guitar, 5, openFirst);

        check (open.size() == 1 && open.front().fret == 0,
               "frets: an open string is drawn open",
               open.empty() ? juce::String ("none") : juce::String (open.front().fret));

        // Below the lowest string there is no picture to draw, and a fretboard
        // with no dots on it is worse than no fretboard.
        int lowFirst = 0;
        check (Diagrams::fretPositionsFor ({ 24 }, guitar, 5, lowFirst).empty(),
               "frets: a pitch below the instrument produces no diagram");

        // The bass has four strings and its own tuning; the same call must not
        // quietly use the guitar's.
        int bassFirst = 0;
        const auto bass = Diagrams::fretPositionsFor ({ 28, 30, 32, 33 },
                                                      Diagrams::bassTuning(), 5, bassFirst);

        check (bass.size() == 4, "frets: the bass tuning places a bass line",
               juce::String ((int) bass.size()));

        bool onBassStrings = true;

        for (const auto& f : bass)
            if (f.stringIndex < 0 || f.stringIndex >= (int) Diagrams::bassTuning().size())
                onBassStrings = false;

        check (onBassStrings, "frets: bass dots land on strings a bass has");
    }

    //==========================================================================
    // Voice type from a measured range.
    //
    // The screen this feeds tells a fifteen-year-old what kind of singer they
    // are, so the two things worth asserting are that the obvious cases come
    // out right and that the un-obvious ones ADMIT IT rather than picking a
    // side. See VoiceType.h for why the match is on the centre.
    //==========================================================================
    {
        // Textbook ranges, straight off the table: each must name itself.
        for (int i = 0; i < VoiceTypes::kCount; ++i)
        {
            const auto& info = VoiceTypes::all()[i];
            const auto  m    = VoiceTypes::classify (info.lowMidi, info.highMidi);

            check (m.valid && m.best == info.id,
                   juce::String ("voice type: ") + info.name + " matches its own range",
                   VoiceTypes::describe (m));
        }

        // A comfortable range is NARROWER than the canonical one, and the whole
        // reason the match is on the centre is that narrowing must not move the
        // answer. Squeeze every entry by a fourth at each end and re-ask.
        bool survivesNarrowing = true;

        for (int i = 0; i < VoiceTypes::kCount; ++i)
        {
            const auto& info = VoiceTypes::all()[i];

            if (VoiceTypes::classify (info.lowMidi + 5, info.highMidi - 5).best != info.id)
                survivesNarrowing = false;
        }

        check (survivesNarrowing,
               "voice type: a comfortable range still names the same type");

        // Dead between tenor (centre 60) and contralto (65) — the honest answer
        // names both, and the description says so.
        {
            const auto m = VoiceTypes::classify (51, 74);   // centre 62

            check (m.borderline, "voice type: a centre between two types reads as borderline",
                   VoiceTypes::describe (m));

            check (VoiceTypes::describe (m).contains (","),
                   "voice type: the borderline description names the neighbour too",
                   VoiceTypes::describe (m));
        }

        // A real bass and a real soprano are not borderline anything.
        check (! VoiceTypes::classify (40, 62).borderline,
               "voice type: a clear bass is not reported as borderline");

        check (VoiceTypes::classify (62, 84).best == VoiceType::soprano,
               "voice type: a high range comes out soprano");

        // Half an octave is a measurement that did not finish, and the caller
        // has to be able to tell.
        check (VoiceTypes::classify (58, 64).spanIsThin,
               "voice type: a range under an octave is flagged as thin");

        check (! VoiceTypes::classify (45, 69).spanIsThin,
               "voice type: two octaves is not flagged as thin");

        // Refused rather than guessed: an unmeasured profile carries zeroes and
        // an inverted range is a bug upstream. Neither may produce a label.
        check (! VoiceTypes::classify (0, 0).valid,
               "voice type: an unmeasured range is refused");

        check (! VoiceTypes::classify (72, 48).valid,
               "voice type: an inverted range is refused");

        check (VoiceTypes::describe (VoiceTypes::classify (0, 0)).isEmpty(),
               "voice type: a refused match describes itself as nothing");
    }

    //==========================================================================
    std::cout << "-------------------------" << std::endl;

    if (failures == 0)
        std::cout << "ALL " << checks << " CHECKS PASSED" << std::endl;
    else
        std::cout << failures << " of " << checks << " CHECKS FAILED" << std::endl;

    return failures == 0 ? 0 : 1;
}
