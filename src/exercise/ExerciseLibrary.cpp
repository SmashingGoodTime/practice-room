#include "ExerciseLibrary.h"

#include "../ui/NoteNaming.h"     // nashvilleNumber() for the third lyric naming

#include <algorithm>
#include <cmath>

namespace pr
{

namespace
{
    /** A guard, not a design limit: a spec asking for 60 repeats of a chromatic
        scale should produce a long exercise, not run the machine out of memory. */
    constexpr int kMaxNotes = 1200;

    /** Repetition ceiling. High enough that a three-minute five-note run at 132
        bpm — 60-odd repetitions of a six-beat pattern — is generated in full
        rather than silently stopping half way. */
    constexpr int kMaxRepeats = 72;

    /** Most an exercise will transpose away from its starting note before it
        turns round. An octave is already a long climb; beyond it the exercise
        stops being "the same warm-up on a different note" and becomes a range
        test the singer did not ask for. */
    constexpr int kMaxClimbSemitones = 12;

    /** The gap between one repetition and the next, in beats.

        TWO, not one. A single beat between repetitions is not a pause, it is a
        gap you have to hit: at 72 bpm it is 833 ms to hear how the last pass
        went, take a breath, and be back in position for the first note of the
        next one — so the singer arrives late, cracks the entry, and the drill
        starts teaching the panic rather than the shape. Two beats is a bar's
        worth of turnaround at every tempo the app offers, and because
        beatsPerRepetition() is MEASURED off the pattern rather than tabulated,
        widening it here lengthens the exercise honestly: the length presets ask
        for seconds and get the repeat count that actually fits them.

        Deliberately NOT applied to rests that are part of a pattern — the
        push in the bass octave riff, the gaps between drum hits — which are the
        figure itself rather than a turnaround. The long tone keeps its own
        four-beat breath, which is longer than this and for a different reason. */
    constexpr double kRepeatRestBeats = 2.0;

    /** Movable-do, chromatic. Ascending and descending chromatic solfege
        traditionally use different syllables (di/ri vs ra/me); one table is used
        here on purpose — the singer is reading a pitch cue, not sitting an aural
        exam, and two tables for the same note would be noise. */
    const char* const kSolfege[12] =
        { "do", "di", "re", "me", "mi", "fa", "fi", "sol", "le", "la", "te", "ti" };
}

//==============================================================================
juce::String ExerciseLibrary::solfegeFor (int semitoneOffset)
{
    // An octave in either direction is "do" again, which is the one place the
    // wrap-around answer would be misleading if it were not special-cased.
    if (semitoneOffset == 12 || semitoneOffset == -12)
        return "do";

    const auto wrapped = ((semitoneOffset % 12) + 12) % 12;
    return kSolfege[wrapped];
}

juce::String ExerciseLibrary::noteNameFor (int midi)
{
    // ONE convention, app-wide (see NoteNaming.h): middle C is C3, matching
    // Ableton and the highway's own grid labels, so the syllable in the lyric
    // strip, the label on the line the note sits on and the exercise title all
    // read the same octave.
    return midiNoteName (midi);
}

juce::String ExerciseLibrary::intervalName (int semitones)
{
    static const char* const names[13] =
    {
        "Unison", "Minor 2nd", "Major 2nd", "Minor 3rd", "Major 3rd",
        "Perfect 4th", "Tritone", "Perfect 5th", "Minor 6th", "Major 6th",
        "Minor 7th", "Major 7th", "Octave"
    };

    const auto s = std::abs (semitones);
    return s <= 12 ? juce::String (names[s]) : juce::String (s) + " semitones";
}

//==============================================================================
std::vector<ExerciseLibrary::Definition> ExerciseLibrary::getAll()
{
    // Menu order within each instrument: what you would actually do in a
    // session. Warm-up first, hardest last.
    return {
        //------------------------------------------------------------ voice
        { ExerciseSpec::Kind::sustainedTone,   InstrumentId::voice,
          "Long tones",
          "Breath support and steadiness. Hold each note dead still — the review "
          "reports how far it wandered after the attack.",
          "Take a low breath (belly out, shoulders still) and sing ONE note, "
          "dead even, for the whole eight counts. No swells, no vibrato pushing. "
          "If it fades, push your belly out gently rather than squeezing the "
          "throat. The four silent beats are a real breath: in through the nose, "
          "low.", 4, 0, 0 },

        { ExerciseSpec::Kind::fiveNoteRun,     InstrumentId::voice,
          "Five-note run (1-2-3-2-1)",
          "The standard warm-up. Walks up a semitone each time, so it finds the "
          "edge of your comfortable range.",
          "Sing do-re-mi-re-do on one breath, light and connected — think of "
          "one long vowel with five pitches in it rather than five separate "
          "notes. Each repeat sits one semitone higher; stop straining and let "
          "it climb back down on its own.", 5, 1, 0 },

        { ExerciseSpec::Kind::majorScale,      InstrumentId::voice,
          "Major scale",
          "Stepwise accuracy up and back down. The descent is where most singers "
          "go flat.",
          "One note per click, straight up then straight down. Listen hardest on "
          "the way DOWN: descending lines drift flat because you stop supporting "
          "as the line falls. Keep the same vowel throughout.", 2, 1, 0 },

        { ExerciseSpec::Kind::minorScale,      InstrumentId::voice,
          "Natural minor scale",
          "Same as the major scale, but the flattened 3rd, 6th and 7th are the "
          "notes people habitually sing too high.",
          "Same plan as the major scale — one note per click, up and down — but "
          "aim the flattened notes LOW on purpose. If they were drifting sharp "
          "you would not notice; sing them deliberately small and let them land.",
          2, 1, 0 },

        { ExerciseSpec::Kind::pentatonicScale, InstrumentId::voice,
          "Major pentatonic",
          "No semitone steps at all, so it isolates interval accuracy from "
          "semitone tuning. A good first scale.",
          "do-re-mi-sol-la-do, one per click, up and back down. Every step is at "
          "least a whole tone, so nothing needs careful squeezing — just place "
          "each note confidently and listen to the gaps.", 2, 1, 0 },

        { ExerciseSpec::Kind::majorArpeggio,   InstrumentId::voice,
          "Major arpeggio (1-3-5-8)",
          "Leaps inside one chord. Trains hearing the next note before you sing "
          "it rather than sliding up to find it.",
          "Sing do-mi-sol-do and back down. HEAR the next note in your head "
          "before you move to it, then jump straight there — no sliding up to "
          "find it. Sliding is exactly the habit this drill exists to break.",
          2, 1, 0 },

        { ExerciseSpec::Kind::fifthLeaps,      InstrumentId::voice,
          "Fifth leaps (1-5-1)",
          "The interval most used in melodies, and the one worth being exact on. "
          "Rises a semitone each repeat.",
          "Sing the bottom note, jump to the fifth, come home. Think of the top "
          "note as arriving from above rather than being pushed up from below. "
          "Each repeat moves up one semitone.", 5, 1, 0 },

        { ExerciseSpec::Kind::octaveLeaps,     InstrumentId::voice,
          "Octave leaps (1-8-1)",
          "Range work. Scoring is octave-agnostic, so this is one exercise where "
          "the display will tell you something the score cannot.",
          "Two full counts per note: low, high, low. Drop your jaw and lift your "
          "cheeks for the top note instead of reaching your chin up at it. If "
          "the top note cracks, sing quieter, not harder.", 3, 1, 0 },

        { ExerciseSpec::Kind::intervalDrill,   InstrumentId::voice,
          "Interval drill (all 12)",
          "Every interval from a minor 2nd to an octave, back to the root each "
          "time. The review groups your errors by interval, so this is the "
          "exercise that tells you which one to practise.",
          "Root, interval, root — for every interval up to an octave. Come all "
          "the way back HOME before each new leap; the return is where you hear "
          "whether the leap was true. Check the review afterwards: it ranks the "
          "intervals you missed.", 1, 0, 0 },

        { ExerciseSpec::Kind::chromaticScale,  InstrumentId::voice,
          "Chromatic scale",
          "Every semitone. The hardest tuning test here — expect it to be ugly "
          "the first few times.",
          "Every semitone, one per click, up then down. Small, even, unhurried — "
          "each note only a hair from its neighbour. It will feel awkward at "
          "first; that awkwardness IS the tuning work.", 1, 1, 0 },

        //------------------------------------------------------------ guitar
        { ExerciseSpec::Kind::pentatonicBoxRun, InstrumentId::guitar,
          "Pentatonic box run",
          "Two octaves of minor pentatonic in one position, up and back down. "
          "The pattern every rock and blues lead lives inside — play it clean "
          "before you play it fast.",
          "Play it in one position — no shifting hands. One note per click, "
          "alternate picking (down-up-down-up), fingers staying over their "
          "frets. Let each note ring its full length; muted or choked notes are "
          "the thing to fix before speed.", 2, 0, 84 },

        { ExerciseSpec::Kind::spiderWalk,       InstrumentId::guitar,
          "Spider walk (1-2-3-4)",
          "All four fingers in sequence, shifting up a tone each pass and back. "
          "The classic synchronisation drill: even pressure, even timing, no "
          "rushing the shift.",
          "Fingers 1-2-3-4 on four adjacent frets, one finger per fret, playing "
          "in order. Keep each finger DOWN until the hand shifts. Every pass "
          "moves up two frets, then walks back down. Slow and perfectly even "
          "beats fast and lumpy — the metronome will tell you which you are.",
          4, 2, 72 },

        { ExerciseSpec::Kind::powerRiff,        InstrumentId::guitar,
          "Power riff (root-5th-octave)",
          "A galloping riff skeleton on one root. Trains picking accuracy and "
          "palm-muted note separation — every note distinct, none ringing into "
          "the next.",
          "All down-strokes, palm resting lightly near the bridge so each note "
          "stays short and separate. Root-root-fifth-octave-fifth-root, eighth "
          "notes. The gaps between the notes matter as much as the notes — if "
          "it blurs, mute harder.", 4, 0, 96 },

        { ExerciseSpec::Kind::boogieRiff,       InstrumentId::guitar,
          "Boogie riff (root-5th-6th-b7th)",
          "The shuffle figure behind a century of blues and rock and roll. "
          "Trains the pinky reaching the 6th and b7th cleanly while the index "
          "holds the root — the stretch every shuffle lives on.",
          "Keep the root barred with finger 1; fingers 3 and 4 reach the 6th "
          "and b7th. Root-fifth-sixth-b7th-sixth-fifth in even eighths, all "
          "down-strokes or alternate — but pick EVERY note; no sweeping. If "
          "the top two fretted notes buzz, roll the fingertip slightly.",
          4, 0, 100 },

        { ExerciseSpec::Kind::guitarArpeggio,   InstrumentId::guitar,
          "Major arpeggio (1-3-5-8)",
          "One chord picked apart note by note, climbing a tone each pass. "
          "Trains hearing the chord shape under your fingers instead of "
          "memorising a scale run.",
          "Play do-mi-sol-do up and back down, one note per click, letting "
          "each ring its full length. Hold the shape — fingers stay over "
          "their frets even when not sounding. Each repeat moves up one "
          "tone; stop before the stretch hurts.", 4, 2, 80 },

        //------------------------------------------------------------ bass
        { ExerciseSpec::Kind::bassOctaveRiff,   InstrumentId::bass,
          "Octave riff (root-octave-fifth)",
          "The groove figure underneath half of all bass playing. Trains landing "
          "the octave leap cleanly without sliding into it.",
          "Rest the thumb on the pickup and pull through — or use two fingers, "
          "whichever your line uses. Play root, breathe, octave, fifth, breathe. "
          "Land the octave WITHOUT a slide into it: lift, move, place, pluck. "
          "Even tone both hands, every note the same volume.", 4, 0, 88 },

        { ExerciseSpec::Kind::walkingBass,      InstrumentId::bass,
          "Walking bass (1-3-5-6)",
          "Even quarters through the chord tones, climbing a fourth each pass. "
          "Trains the steady pulse a bass line exists to provide.",
          "Four even quarters per bar: root-third-fifth-sixth. No note louder "
          "than another, no rush into the bar line — the pulse IS the exercise. "
          "Each repeat starts a fourth higher, so listen for the leap landing "
          "exactly on beat one.", 4, 5, 80 },

        { ExerciseSpec::Kind::rootFifthBass,    InstrumentId::bass,
          "Root-fifth alternation",
          "Two notes per bar, root then fifth, the figure underneath country, "
          "rock and polka alike. Trains the silent jump between the two shapes "
          "without looking.",
          "Root-root-fifth-fifth in even quarters — two beats on the root, two "
          "on the fifth, no fill in between. The move between the shapes must "
          "be invisible: lift and land DURING the ringing note, not after it. "
          "Each repeat starts a fourth higher.", 4, 5, 92 },

        { ExerciseSpec::Kind::bassDescendingLine, InstrumentId::bass,
          "Descending line (8-b7-6-5)",
          "The falling tetrachord that ends half of all songs, walked down "
          "from the octave to the fifth. Descending lines drift sharp exactly "
          "where ascending ones drift flat — this is where you find out.",
          "Start on the octave, then four even quarters walking DOWN: octave, "
          "flat seventh, sixth, fifth. Aim each note a hair low on purpose; "
          "descending bass lines die by landing sharp. Keep every note the "
          "same length — no note longer just because it felt good.", 4, 0, 84 },

        //------------------------------------------------------------ piano
        { ExerciseSpec::Kind::albertiFigure,    InstrumentId::piano,
          "Alberti figure (1-5-3-5)",
          "The broken-chord accompaniment pattern behind centuries of piano "
          "music. Trains an even left-hand roll with the thumb landing exactly "
          "on the beat.",
          "Left hand: play bottom-highest-middle-highest (fingering 5-1-3-1) as "
          "even eighths. The accent belongs nowhere — perfectly flat dynamics. "
          "Each repeat changes the chord, so watch the lane for where the hand "
          "moves next.", 4, 7, 66 },

        { ExerciseSpec::Kind::scaleInThirds,    InstrumentId::piano,
          "Scale in thirds",
          "The diatonic third-sequence up and back down. The fingering workout: "
          "where the thumb tucks decide whether it flows or stumbles.",
          "Two-note pairs stepping up the scale — skip a third, step down, "
          "repeat. Standard fingering: tuck the thumb under smoothly rather than "
          "jerking the hand. Hands separately first if it stumbles, then "
          "together.", 1, 2, 60 },

        { ExerciseSpec::Kind::fiveFingerRun,    InstrumentId::piano,
          "Five-finger run (1-2-3-4-5)",
          "Up and back down inside one hand position. The first thing any "
          "method book teaches, and still the cleanest test of even fingers — "
          "the 4th and 5th are always the weak ones.",
          "Fingers 1-2-3-4-5 up, 4-3-2-1 coming back, one note per click. "
          "Keep the wrist level and the hand still — only the fingers move. "
          "Listen for the ring finger: if any note sounds weaker, it is "
          "almost always that one. Each repeat sits a tone higher.", 4, 2, 72 },

        { ExerciseSpec::Kind::pianoArpeggio,    InstrumentId::piano,
          "Two-octave arpeggio (1-3-5-8-10-12)",
          "One chord stretched across two octaves and back. Trains the thumb "
          "crossing under at speed and an even tone from bottom to top.",
          "Bottom to top and straight back down in even eighths: root-third-"
          "fifth-octave-tenth-twelfth. Cross the thumb UNDER early and quietly "
          "— a lumpy arpeggio is almost always a loud thumb crossing. No pedal; "
          "let the fingering connect the notes.", 4, 0, 76 },

        //------------------------------------------------------------ drums
        { ExerciseSpec::Kind::singleStrokeRoll, InstrumentId::drums,
          "Single strokes (R L R L)",
          "Even alternating strokes. The metronome test for hands: every hit the "
          "same volume and exactly on the grid, accents included by accident "
          "only.",
          "Alternate R-L-R-L in even eighths on a pad or snare. Matched grip, "
          "wrist doing the work, sticks returning to the same low height after "
          "every hit. Every stroke IDENTICAL: if you can hear accents, they are "
          "accidents — kill them. Scored purely on timing.", 4, 0, 85 },

        { ExerciseSpec::Kind::doubleStrokeRoll, InstrumentId::drums,
          "Double strokes (RR LL)",
          "Two clean strokes per hand before switching. Builds the rebound that "
          "every fast rudiment borrows — the second note comes from the stick, "
          "not from squeezing.",
          "Two strokes per hand — RR LL RR LL in sixteenths. Let the stick "
          "REBOUND for the second hit; do not muscle it. Start slow enough that "
          "both notes of every pair are the same height and volume. Sixteenths "
          "at this tempo are quick — get even before getting fast.", 4, 0, 76 },

        { ExerciseSpec::Kind::paradiddle,       InstrumentId::drums,
          "Paradiddle (RLRR LRLL)",
          "The rudiment everything else borrows from. Watch the review's onset "
          "spread: the two 'rr' doubles are where timing usually falls apart.",
          "One paradiddle per bar-half: R L R R, L R L L, even eighths. Give a "
          "small accent to the FIRST stroke of each group of four so the shape "
          "stays audible. The doubles must be as wide and clean as the singles — "
          "they are where the timing dies.", 4, 0, 72 },

        { ExerciseSpec::Kind::rockBeat,         InstrumentId::drums,
          "Rock beat (kick-snare-hat)",
          "The standard groove as one playable line: kick on 1 and 3, snare on 2 "
          "and 4, hats filling the eighths. Scored purely on WHEN each hit "
          "lands.",
          "Count out loud: \"1 & 2 & 3 & 4 &\". Kick on 1 and 3, snare on 2 and "
          "4, hi-hat on every '&'. One microphone hears one line, so play it as "
          "a LINE — kick where K shows, snare where S shows, hat where H shows. "
          "Scored purely on when each hit lands.", 4, 0, 90 },

        { ExerciseSpec::Kind::tripletRoll,      InstrumentId::drums,
          "Triplets (R L R L)",
          "Single strokes in threes instead of pairs. The shuffle foundation — "
          "and the honest test of whether your hands are even, because nothing "
          "exposes a lazy left hand like a triplet.",
          "Twelve equal hits per bar, three per click: R L R L R L all the way "
          "round. Say \"trip-a-let\" out loud as you play; if the syllables stop "
          "being even, the hands have stopped too. Same height, same volume, "
          "every stroke.", 4, 0, 70 },

        { ExerciseSpec::Kind::funkBeat,         InstrumentId::drums,
          "Funk beat (displaced kick)",
          "The sixteenth-note groove with the kick pushed off beat three. Trains "
          "landing syncopated kicks BETWEEN the hats without rushing them.",
          "Sixteenth-note hats throughout, snare on 2 and 4, but the second "
          "kick lands on the 'a' of 3 — the late one. Count \"1 e & a\" and put "
          "the displaced kick exactly on 'a', not a hair early. Ghost the hat "
          "lighter than the kick and snare; only the timing is scored.", 4, 0, 96 }
    };
}

ExerciseLibrary::Definition ExerciseLibrary::getDefinition (ExerciseSpec::Kind kind)
{
    for (const auto& d : getAll())
        if (d.kind == kind)
            return d;

    return getAll().front();
}

/*  fromUTF8, NOT the const char* constructor.

    juce::String(const char*) reads its input as CharPointer_ASCII, and asserts
    in a debug build on any byte above 127 — in Release it silently mangles.
    The prose in this file is full of em dashes (0xE2 0x80 0x94), so every
    instruction the app showed was cut off at the first one: "light and
    connected â" and then nothing, which is the whole reason the how-to panel
    looked truncated.

    Fixed HERE, in the three accessors, rather than by flattening the dashes to
    hyphens in the table: the next person to type a proper dash into a new
    exercise should not have to know this.  */
juce::String ExerciseLibrary::getName (ExerciseSpec::Kind kind)
{
    return juce::String::fromUTF8 (getDefinition (kind).name);
}

juce::String ExerciseLibrary::getPurpose (ExerciseSpec::Kind kind)
{
    return juce::String::fromUTF8 (getDefinition (kind).purpose);
}

juce::String ExerciseLibrary::getHowTo (ExerciseSpec::Kind kind)
{
    return juce::String::fromUTF8 (getDefinition (kind).howTo);
}

//==============================================================================
int ExerciseLibrary::lowestMidiFor (const ExerciseSpec& spec)
{
    return Instruments::get (spec.instrument).lowestMidi;
}

int ExerciseLibrary::highestMidiFor (const ExerciseSpec& spec)
{
    return Instruments::get (spec.instrument).highestMidi;
}

//==============================================================================
ExerciseSpec ExerciseLibrary::makeDefaultSpec (ExerciseSpec::Kind kind, int rootMidi, int bpm,
                                               int targetSeconds)
{
    const auto def = getDefinition (kind);
    const auto& profile = Instruments::get (def.instrument);

    ExerciseSpec spec;
    spec.kind          = kind;
    spec.instrument    = def.instrument;
    spec.rootMidi      = juce::jlimit (profile.lowestMidi, profile.highestMidi, rootMidi);

    // A rudiment has a tempo it is meant to teach at; the definition's bpm wins
    // over whatever the session was last doing, because "the length preset asked
    // for more repeats so the tempo moved" is never what anyone wanted.
    spec.bpm           = juce::jlimit (30, 200, def.defaultBpm > 0 ? def.defaultBpm : bpm);
    spec.transposeStep = def.defaultTransposeStep;

    // No pitch reference for an unpitched instrument: there is no note to ring,
    // and a count-in is all a drum pattern needs.
    if (! profile.pitched)
        spec.referenceBeats = 0;

    // The definition's count is a FLOOR, not the answer: one pass of the interval
    // drill has to happen whatever length was asked for, and a "short" session
    // must not amputate it half way through the tritone.
    spec.repeats = juce::jmax (1, def.defaultRepeats,
                               repeatsForTargetSeconds (spec, targetSeconds));

    return spec;
}

//==============================================================================
double ExerciseLibrary::beatsPerRepetition (const ExerciseSpec& spec)
{
    ExerciseSpec one = spec;
    one.repeats       = 1;
    one.transposeStep = 0;      // also stops climbSteps() recursing back in here

    double beats = 0.0;

    for (const auto& e : buildPattern (one).events)
        beats += e.beats;

    return beats;
}

int ExerciseLibrary::repeatsForTargetSeconds (const ExerciseSpec& spec, int targetSeconds)
{
    ExerciseSpec one = spec;
    one.repeats = 1;

    const auto perRepetition = beatsPerRepetition (spec) * beatSeconds (spec);

    if (perRepetition <= 0.0)
        return 1;

    const auto want = juce::jmax (0.0, (double) targetSeconds - leadInSeconds (spec));

    // Round to NEAREST rather than up. The interval drill is fifty seconds in one
    // repetition; rounding up would turn a request for ninety seconds into a
    // hundred-second exercise, and there is no honest way to give a target
    // duration a granularity finer than one repetition.
    auto repeats = (int) std::llround (want / perRepetition);

    // The note budget is a hard limit, so it has to bound the answer rather than
    // truncating the chart later — a warm-up that stops mid-phrase because it ran
    // out of ids looks like a bug in the exercise, not a limit being hit.
    auto notesPerRepetition = 0;

    for (const auto& e : buildPattern (one).events)
        if (! e.rest)
            ++notesPerRepetition;

    if (notesPerRepetition > 0)
        repeats = juce::jmin (repeats, kMaxNotes / notesPerRepetition);

    return juce::jlimit (1, kMaxRepeats, repeats);
}

double ExerciseLibrary::estimateDurationSeconds (const ExerciseSpec& spec)
{
    const auto repeats = juce::jlimit (1, kMaxRepeats, spec.repeats);

    return leadInSeconds (spec)
             + beatsPerRepetition (spec) * beatSeconds (spec) * (double) repeats;
}

//==============================================================================
int ExerciseLibrary::climbSteps (const ExerciseSpec& spec)
{
    if (spec.transposeStep == 0)
        return 0;

    // The pattern's own span, untransposed. Measured rather than tabulated: an
    // octave-leap pattern reaches twelve semitones above its root and a
    // five-note run four, and a hardcoded headroom figure would be wrong for one
    // of them the first time either pattern changed.
    ExerciseSpec flat = spec;
    flat.repeats       = 1;
    flat.transposeStep = 0;

    int lowest = 0, highest = 0;
    getMidiRange (flat, lowest, highest);

    const auto step     = std::abs (spec.transposeStep);
    const auto headroom = spec.transposeStep > 0 ? highestMidiFor (spec) - highest
                                                 : lowest - lowestMidiFor (spec);

    return juce::jmax (0, juce::jmin (juce::jmax (0, headroom) / step,
                                      kMaxClimbSemitones / step,
                                      juce::jlimit (1, kMaxRepeats, spec.repeats) / 2));
}

//==============================================================================
ExerciseLibrary::Pattern ExerciseLibrary::buildPattern (const ExerciseSpec& spec)
{
    Pattern pattern;

    const auto repeats = juce::jlimit (1, kMaxRepeats, spec.repeats);
    const auto sign    = spec.descending ? -1 : 1;

    //-------------------------------------------------------------------------
    // Each helper appends one repetition's worth of events and one phrase
    // label. Phrases exist so the review can rank repetitions worst-first and
    // offer loop-and-retry on the one that went wrong — without them an
    // exercise would be one undifferentiated blob in the review screen.
    //-------------------------------------------------------------------------
    const auto beginPhrase = [&pattern] (const juce::String& label)
    {
        pattern.phraseLabels.add (label);
        return pattern.phraseLabels.size() - 1;
    };

    const auto addNotes = [&pattern] (const std::vector<int>& offsets, double beats,
                                      int transpose, int phrase)
    {
        for (const auto o : offsets)
        {
            Event e;
            e.semitoneOffset = o + transpose;
            e.beats          = beats;
            e.phrase         = phrase;
            pattern.events.push_back (e);
        }
    };

    const auto addRest = [&pattern] (double beats)
    {
        Event e;
        e.beats = beats;
        e.rest  = true;
        pattern.events.push_back (e);
    };

    //-------------------------------------------------------------------------
    // Transposition walks UP to the turning point and back DOWN again, as a
    // triangle wave, rather than climbing one step per repetition forever.
    //
    // Forever is what a two-repeat exercise made look reasonable. Ask for three
    // minutes of five-note runs and it becomes forty repetitions — forty
    // semitones, three and a half octaves — at which point the range clamp in
    // buildChartJson drags the whole exercise down to fit and hands back a
    // warm-up in a key nobody chose. Walking back down is also simply what a
    // warm-up does: up through the passaggio and back, not off the top.
    //-------------------------------------------------------------------------
    const auto climb = climbSteps (spec);

    const auto transposeFor = [&spec, climb] (int repeat)
    {
        if (climb <= 0)
            return 0;

        const auto period = 2 * climb;
        const auto m      = repeat % period;

        return (m <= climb ? m : period - m) * spec.transposeStep;
    };

    switch (spec.kind)
    {
        case ExerciseSpec::Kind::sustainedTone:
        {
            for (int r = 0; r < repeats; ++r)
            {
                const auto phrase = beginPhrase ("Long tone " + juce::String (r + 1));

                // EIGHT beats, not four. Four beats is under three and a half
                // seconds at 72 bpm, which is inside anyone's comfortable breath
                // and therefore tests nothing: the wobble that breath support is
                // meant to fix only shows up once the note outlasts the easy part
                // of the exhale. Four beats of rest, likewise, is a breath rather
                // than a snatched gasp.
                addNotes ({ 0 }, 8.0, transposeFor (r), phrase);
                addRest (4.0);
            }
            break;
        }

        case ExerciseSpec::Kind::majorScale:
        case ExerciseSpec::Kind::minorScale:
        case ExerciseSpec::Kind::pentatonicScale:
        case ExerciseSpec::Kind::chromaticScale:
        {
            std::vector<int> up, down;

            if (spec.kind == ExerciseSpec::Kind::majorScale)
            {
                up   = { 0, 2, 4, 5, 7, 9, 11, 12 };
                down = { 11, 9, 7, 5, 4, 2, 0 };
            }
            else if (spec.kind == ExerciseSpec::Kind::minorScale)
            {
                up   = { 0, 2, 3, 5, 7, 8, 10, 12 };
                down = { 10, 8, 7, 5, 3, 2, 0 };
            }
            else if (spec.kind == ExerciseSpec::Kind::pentatonicScale)
            {
                up   = { 0, 2, 4, 7, 9, 12 };
                down = { 9, 7, 4, 2, 0 };
            }
            else
            {
                for (int i = 0; i <= 12; ++i) up.push_back (i);
                for (int i = 11; i >= 0; --i) down.push_back (i);
            }

            if (spec.descending)
                std::swap (up, down);

            for (int r = 0; r < repeats; ++r)
            {
                const auto suffix = repeats > 1 ? " " + juce::String (r + 1) : juce::String();

                addNotes (up, 1.0, transposeFor (r),
                          beginPhrase ((spec.descending ? "Descending" : "Ascending") + suffix));

                addNotes (down, 1.0, transposeFor (r),
                          beginPhrase ((spec.descending ? "Ascending" : "Descending") + suffix));

                addRest (kRepeatRestBeats);
            }
            break;
        }

        case ExerciseSpec::Kind::majorArpeggio:
        {
            for (int r = 0; r < repeats; ++r)
            {
                const auto phrase = beginPhrase ("Arpeggio " + juce::String (r + 1));
                addNotes ({ 0, 4, 7, 12, 7, 4, 0 }, 1.0, transposeFor (r), phrase);
                addRest (kRepeatRestBeats);
            }
            break;
        }

        case ExerciseSpec::Kind::fiveNoteRun:
        {
            for (int r = 0; r < repeats; ++r)
            {
                const auto phrase = beginPhrase ("Run " + juce::String (r + 1));
                addNotes ({ 0, 2, 4, 2, 0 }, 1.0, transposeFor (r), phrase);
                addRest (kRepeatRestBeats);
            }
            break;
        }

        case ExerciseSpec::Kind::fifthLeaps:
        {
            for (int r = 0; r < repeats; ++r)
            {
                const auto phrase = beginPhrase ("Fifth " + juce::String (r + 1));
                addNotes ({ 0, 7 * sign, 0 }, 1.0, transposeFor (r), phrase);
                addRest (kRepeatRestBeats);
            }
            break;
        }

        case ExerciseSpec::Kind::octaveLeaps:
        {
            for (int r = 0; r < repeats; ++r)
            {
                const auto phrase = beginPhrase ("Octave " + juce::String (r + 1));

                // Two beats per note: an octave leap needs time to be PLACED
                // rather than scooped up to, and the note either side of it is
                // where the singer hears whether they landed.
                addNotes ({ 0, 12 * sign, 0 }, 2.0, transposeFor (r), phrase);
                addRest (kRepeatRestBeats);
            }
            break;
        }

        case ExerciseSpec::Kind::intervalDrill:
        {
            for (int r = 0; r < repeats; ++r)
                for (int interval = 1; interval <= 12; ++interval)
                {
                    const auto phrase = beginPhrase ((spec.descending ? "Descending "
                                                                      : "Ascending ")
                                                        + intervalName (interval).toLowerCase());

                    addNotes ({ 0, interval * sign, 0 }, 1.0, transposeFor (r), phrase);
                    addRest (kRepeatRestBeats);
                }
            break;
        }

        //=====================================================================
        // Guitar / bass / piano. All single-line: the analysis is monophonic,
        // so a drill that asks for two notes at once would be scored against
        // whichever one the detector happened to lock onto.
        //=====================================================================
        case ExerciseSpec::Kind::pentatonicBoxRun:
        {
            // Two octaves of MINOR pentatonic — the box shape every guitarist
            // learns first, written out in semitones from the root.
            const std::vector<int> up   { 0, 3, 5, 7, 10, 12, 15, 17, 19, 22, 24 };
            const std::vector<int> down { 22, 19, 17, 15, 12, 10, 7, 5, 3, 0 };

            for (int r = 0; r < repeats; ++r)
            {
                const auto suffix = repeats > 1 ? " " + juce::String (r + 1) : juce::String();

                addNotes (up, 1.0, transposeFor (r),
                          beginPhrase ("Ascending" + suffix));
                addNotes (down, 1.0, transposeFor (r),
                          beginPhrase ("Descending" + suffix));
                addRest (kRepeatRestBeats);
            }
            break;
        }

        case ExerciseSpec::Kind::spiderWalk:
        {
            // One-2-3-4 per pass, the transpose machinery shifting the whole
            // pattern up a tone each time and back down — which is exactly how
            // the drill is practised on a fretboard.
            for (int r = 0; r < repeats; ++r)
            {
                const auto phrase = beginPhrase ("Walk " + juce::String (r + 1));
                addNotes ({ 0, 1, 2, 3 }, 1.0, transposeFor (r), phrase);
                addRest (kRepeatRestBeats);
            }
            break;
        }

        case ExerciseSpec::Kind::powerRiff:
        {
            // Root-root-fifth-octave-fifth-root, eighths: the skeleton of half
            // of all riff-based playing, at a tempo that punishes sloppy
            // picking rather than fast hands.
            for (int r = 0; r < repeats; ++r)
            {
                const auto phrase = beginPhrase ("Riff " + juce::String (r + 1));
                addNotes ({ 0, 0, 7 * sign, 12 * sign, 7 * sign, 0 }, 0.5,
                          transposeFor (r), phrase);
                addRest (kRepeatRestBeats);
            }
            break;
        }

        case ExerciseSpec::Kind::boogieRiff:
        {
            // Root-fifth-sixth-b7th-sixth-fifth in eighths — the one-bar
            // shuffle cell, with the rests that keep it a riff rather than
            // a scale.
            for (int r = 0; r < repeats; ++r)
            {
                const auto phrase = beginPhrase ("Shuffle " + juce::String (r + 1));
                addNotes ({ 0, 7 * sign, 9 * sign, 10 * sign, 9 * sign, 7 * sign },
                          0.5, transposeFor (r), phrase);
                addRest (kRepeatRestBeats);
            }
            break;
        }

        case ExerciseSpec::Kind::guitarArpeggio:
        {
            // One chord picked apart, up and back down; the tone-per-repeat
            // climb moves the whole shape the way it is practised on the
            // fretboard.
            for (int r = 0; r < repeats; ++r)
            {
                const auto phrase = beginPhrase ("Arpeggio " + juce::String (r + 1));
                addNotes ({ 0, 4 * sign, 7 * sign, 12 * sign,
                            7 * sign, 4 * sign, 0 }, 1.0, transposeFor (r), phrase);
                addRest (kRepeatRestBeats);
            }
            break;
        }

        case ExerciseSpec::Kind::bassOctaveRiff:
        {
            for (int r = 0; r < repeats; ++r)
            {
                const auto phrase = beginPhrase ("Groove " + juce::String (r + 1));

                // Root ... octave ... fifth, with the rests that give the
                // figure its push — an octave leap landed ON the rest's edge
                // is the whole trick being trained.
                addNotes ({ 0 }, 1.0, transposeFor (r), phrase);
                addRest (1.0);
                addNotes ({ 12 * sign }, 1.0, transposeFor (r), phrase);
                addNotes ({ 7 * sign }, 1.0, transposeFor (r), phrase);
                addRest (kRepeatRestBeats);
            }
            break;
        }

        case ExerciseSpec::Kind::walkingBass:
        {
            // Even quarters through 1-3-5-6; the default fifth-up transposition
            // walks the exercise around the cycle the way a real line moves.
            for (int r = 0; r < repeats; ++r)
            {
                const auto phrase = beginPhrase ("Bar " + juce::String (r + 1));
                addNotes ({ 0, 4 * sign, 7 * sign, 9 * sign }, 1.0, transposeFor (r),
                          phrase);
            }
            break;
        }

        case ExerciseSpec::Kind::rootFifthBass:
        {
            // Two beats of root, two of fifth — the alternation that carries
            // a whole song on two shapes. The fifth-up transposition walks
            // the figure around the cycle like the walking bass does.
            for (int r = 0; r < repeats; ++r)
            {
                const auto phrase = beginPhrase ("Bar " + juce::String (r + 1));
                addNotes ({ 0, 0, 7 * sign, 7 * sign }, 1.0, transposeFor (r),
                          phrase);
                addRest (kRepeatRestBeats);
            }
            break;
        }

        case ExerciseSpec::Kind::bassDescendingLine:
        {
            // The falling tetrachord: octave, b7, 6, 5. Voiced from the
            // UPPER octave so the whole figure sits above the root and
            // stays inside the instrument's range at any starting note.
            // Held on one pitch — the exercise is the descent itself.
            for (int r = 0; r < repeats; ++r)
            {
                const auto phrase = beginPhrase ("Bar " + juce::String (r + 1));
                addNotes ({ 12 * sign, 10 * sign, 9 * sign, 7 * sign }, 1.0,
                          transposeFor (r), phrase);
                addRest (kRepeatRestBeats);
            }
            break;
        }

        case ExerciseSpec::Kind::albertiFigure:
        {
            // Bottom-highest-middle-highest, one chord per repeat; the default
            // seventh-up transposition steps through I-V-VI-ish harmony the
            // way the figure is drilled at a keyboard.
            for (int r = 0; r < repeats; ++r)
            {
                const auto phrase = beginPhrase ("Bar " + juce::String (r + 1));
                addNotes ({ 0, 7 * sign, 4 * sign, 7 * sign }, 0.5, transposeFor (r),
                          phrase);
                addRest (kRepeatRestBeats);
            }
            break;
        }

        case ExerciseSpec::Kind::scaleInThirds:
        {
            // C-E D-F E-G F-A G-B A-C B-D, then back down — the sequence that
            // makes the thumb tuck earn its keep.
            const std::vector<int> up   { 0, 4, 2, 5, 4, 7, 5, 9, 7, 11, 9, 12, 11, 14 };
            const std::vector<int> down { 13, 11, 9, 7, 5, 4, 2, 0 };

            for (int r = 0; r < repeats; ++r)
            {
                const auto suffix = repeats > 1 ? " " + juce::String (r + 1) : juce::String();

                addNotes (up, 1.0, transposeFor (r),
                          beginPhrase ("Ascending" + suffix));
                addNotes (down, 1.0, transposeFor (r),
                          beginPhrase ("Descending" + suffix));
                addRest (kRepeatRestBeats);
            }
            break;
        }

        case ExerciseSpec::Kind::fiveFingerRun:
        {
            // 1-2-3-4-5 and straight back, one hand position; the
            // tone-per-repeat climb is how the five-finger drill is taken
            // round the keys.
            for (int r = 0; r < repeats; ++r)
            {
                const auto suffix = repeats > 1 ? " " + juce::String (r + 1) : juce::String();

                addNotes ({ 0, 2 * sign, 4 * sign, 5 * sign, 7 * sign }, 1.0,
                          transposeFor (r), beginPhrase ("Up" + suffix));
                addNotes ({ 5 * sign, 4 * sign, 2 * sign, 0 }, 1.0,
                          transposeFor (r), beginPhrase ("Down" + suffix));
                addRest (kRepeatRestBeats);
            }
            break;
        }

        case ExerciseSpec::Kind::pianoArpeggio:
        {
            // Two octaves of the major triad in even eighths — the thumb
            // crossing under twice per pass. Held on one pitch: the work is
            // the crossing, not the key.
            for (int r = 0; r < repeats; ++r)
            {
                const auto phrase = beginPhrase ("Arpeggio " + juce::String (r + 1));
                addNotes ({ 0, 4 * sign, 7 * sign, 12 * sign,
                            16 * sign, 19 * sign, 16 * sign, 12 * sign,
                            7 * sign, 4 * sign, 0 }, 0.5, transposeFor (r),
                          phrase);
                addRest (kRepeatRestBeats);
            }
            break;
        }

        //=====================================================================
        // Drums. Unpitched: each hit lands on a FIXED lane chosen for display
        // clarity (kick low, snare middle, hat high) and carries its own
        // syllable label, because no note name means anything on a rudiment.
        // The scorer only ever sees WHEN the frames went voiced, so scoring is
        // pure timing by construction.
        //=====================================================================
        case ExerciseSpec::Kind::singleStrokeRoll:
        {
            static const char* const rl[] = { "R", "L" };

            for (int r = 0; r < repeats; ++r)
            {
                const auto phrase = beginPhrase ("Bar " + juce::String (r + 1));

                for (int i = 0; i < 8; ++i)
                {
                    Event e;
                    e.semitoneOffset = -12;          // snare lane
                    e.beats          = 0.5;
                    e.phrase         = phrase;
                    e.label          = rl[i % 2];
                    pattern.events.push_back (e);
                }

                addRest (kRepeatRestBeats);
            }
            break;
        }

        case ExerciseSpec::Kind::doubleStrokeRoll:
        {
            static const char* const hands[] = { "R", "R", "L", "L" };

            for (int r = 0; r < repeats; ++r)
            {
                const auto phrase = beginPhrase ("Bar " + juce::String (r + 1));

                // Four passes of RR LL per bar, so one bar is two full
                // alternations and the hand switch happens on the beat, not
                // buried inside it.
                for (int i = 0; i < 16; ++i)
                {
                    Event e;
                    e.semitoneOffset = -12;
                    e.beats          = 0.25;
                    e.phrase         = phrase;
                    e.label          = hands[(i / 2) % 4];
                    pattern.events.push_back (e);
                }

                addRest (kRepeatRestBeats);
            }
            break;
        }

        case ExerciseSpec::Kind::paradiddle:
        {
            static const char* const para[] = { "R", "L", "R", "R", "L", "R", "L", "L" };

            for (int r = 0; r < repeats; ++r)
            {
                const auto phrase = beginPhrase ("Paradiddle " + juce::String (r + 1));

                for (const auto* hand : para)
                {
                    Event e;
                    e.semitoneOffset = -12;
                    e.beats          = 0.5;
                    e.phrase         = phrase;
                    e.label          = hand;
                    pattern.events.push_back (e);
                }

                addRest (kRepeatRestBeats);
            }
            break;
        }

        case ExerciseSpec::Kind::rockBeat:
        {
            // One bar of the standard groove as a SINGLE LINE, which is what
            // one microphone can actually score: kick on 1 and 3, snare on 2
            // and 4, hats on the off-beat eighths between them. Events are
            // strictly sequential, so each gap becomes an explicit rest.
            struct Hit { double beat; int lane; const char* label; };
            static const Hit hits[]
                { { 0.0, -24, "K" }, { 0.5, 0, "H" },
                  { 1.0, -12, "S" }, { 1.5, 0, "H" },
                  { 2.0, -24, "K" }, { 2.5, 0, "H" },
                  { 3.0, -12, "S" }, { 3.5, 0, "H" } };

            for (int r = 0; r < repeats; ++r)
            {
                const auto phrase = beginPhrase ("Bar " + juce::String (r + 1));

                double previousBeat = 0.0;

                for (const auto& h : hits)
                {
                    if (h.beat > previousBeat)
                        addRest (h.beat - previousBeat);

                    Event e;
                    e.semitoneOffset = h.lane;
                    e.beats          = 0.5;
                    e.phrase         = phrase;
                    e.label          = h.label;
                    pattern.events.push_back (e);

                    previousBeat = h.beat + 0.5;
                }

                addRest (kRepeatRestBeats);
            }
            break;
        }

        case ExerciseSpec::Kind::tripletRoll:
        {
            static const char* const rl[] = { "R", "L" };

            for (int r = 0; r < repeats; ++r)
            {
                const auto phrase = beginPhrase ("Bar " + juce::String (r + 1));

                // Twelve triplet eighths fill one 4/4 bar exactly; each hit
                // is a third of a beat and the sticking alternates every
                // stroke, so the hands switch on the click each time.
                for (int i = 0; i < 12; ++i)
                {
                    Event e;
                    e.semitoneOffset = -12;          // snare lane
                    e.beats          = 1.0 / 3.0;
                    e.phrase         = phrase;
                    e.label          = rl[i % 2];
                    pattern.events.push_back (e);
                }

                addRest (kRepeatRestBeats);
            }
            break;
        }

        case ExerciseSpec::Kind::funkBeat:
        {
            // The rock beat's syncopated cousin: sixteenth-note hats all
            // bar, snare on 2 and 4, kick on 1 — and the second kick
            // displaced onto the 'a' of 3, which is the whole point of the
            // exercise. Single line again: one microphone, sequential hits.
            struct Hit { double beat; int lane; const char* label; };
            static const Hit hits[]
                { { 0.00, -24, "K" }, { 0.25, 0, "H" }, { 0.50, 0, "H" }, { 0.75, 0, "H" },
                  { 1.00, -12, "S" }, { 1.25, 0, "H" }, { 1.50, 0, "H" }, { 1.75, 0, "H" },
                  { 2.00, -24, "K" }, { 2.25, 0, "H" }, { 2.50, 0, "H" },
                  { 2.75, -24, "K" },
                  { 3.00, -12, "S" }, { 3.25, 0, "H" }, { 3.50, 0, "H" }, { 3.75, 0, "H" } };

            for (int r = 0; r < repeats; ++r)
            {
                const auto phrase = beginPhrase ("Bar " + juce::String (r + 1));

                double previousBeat = 0.0;

                for (const auto& h : hits)
                {
                    if (h.beat > previousBeat)
                        addRest (h.beat - previousBeat);

                    Event e;
                    e.semitoneOffset = h.lane;
                    e.beats          = 0.25;
                    e.phrase         = phrase;
                    e.label          = h.label;
                    pattern.events.push_back (e);

                    previousBeat = h.beat + 0.25;
                }

                addRest (kRepeatRestBeats);
            }
            break;
        }
    }

    return pattern;
}

//==============================================================================
void ExerciseLibrary::getMidiRange (const ExerciseSpec& spec, int& lowest, int& highest)
{
    const auto pattern = buildPattern (spec);

    lowest = highest = spec.rootMidi;

    for (const auto& e : pattern.events)
    {
        if (e.rest)
            continue;

        const auto midi = spec.rootMidi + e.semitoneOffset;
        lowest  = std::min (lowest,  midi);
        highest = std::max (highest, midi);
    }
}

//==============================================================================
juce::var ExerciseLibrary::buildChartJson (const ExerciseSpec& spec)
{
    const auto pattern = buildPattern (spec);
    const auto beat    = beatSeconds (spec);

    //-------------------------------------------------------------------------
    // Shift the whole exercise into the instrument's practice range rather than
    // clipping individual notes. A scale with its top three notes silently
    // removed is a different exercise, and one the player did not ask for.
    //-------------------------------------------------------------------------
    int lowest = 0, highest = 0;
    getMidiRange (spec, lowest, highest);

    int rootMidi = spec.rootMidi;

    if (highest > highestMidiFor (spec)) rootMidi -= (highest - highestMidiFor (spec));
    if (lowest  < lowestMidiFor (spec))  rootMidi += (lowestMidiFor (spec) - lowest);

    juce::Array<juce::var> notesArray;
    juce::Array<juce::var> phrasesArray;

    // Per-phrase bookkeeping, filled as the notes are laid out.
    struct PhraseBuild
    {
        double start = -1.0;
        double end = 0.0;
        int firstMidi = -1;
        juce::Array<juce::var> noteIds;
    };

    std::vector<PhraseBuild> phraseBuilds ((size_t) juce::jmax (1, pattern.phraseLabels.size()));

    double t = leadInSeconds (spec);
    int nextId = 0;

    for (const auto& e : pattern.events)
    {
        const auto duration = e.beats * beat;

        if (e.rest)
        {
            t += duration;
            continue;
        }

        if (nextId >= kMaxNotes)
            break;

        const auto midi = rootMidi + e.semitoneOffset;

        if (midi < 0 || midi > 127)
        {
            t += duration;
            continue;
        }

        juce::DynamicObject::Ptr note (new juce::DynamicObject());
        note->setProperty ("id", nextId);
        note->setProperty ("startSeconds", t);

        // A hair of air between notes, so consecutive bars are visibly separate
        // on the highway and so the note-boundary median clear in TakeScorer has
        // an unambiguous edge to fire on.
        note->setProperty ("durationSeconds", juce::jmax (0.08, duration - 0.06));
        note->setProperty ("midi", midi);
        note->setProperty ("centsOffset", 0.0);
        note->setProperty ("type", "normal");
        note->setProperty ("syllable", e.label != nullptr
                            ? juce::String (e.label)
                            : spec.lyricNaming == ExerciseSpec::LyricNaming::nashville
                              ? nashvilleNumber (e.semitoneOffset)
                            : spec.lyricNaming == ExerciseSpec::LyricNaming::solfege
                              ? solfegeFor (e.semitoneOffset)
                            : noteNameFor (midi));
        note->setProperty ("syllableRole", "wordStart");
        note->setProperty ("phraseId", e.phrase);
        note->setProperty ("confidence", 1.0);

        notesArray.add (juce::var (note.get()));

        if (e.phrase >= 0 && e.phrase < (int) phraseBuilds.size())
        {
            auto& pb = phraseBuilds[(size_t) e.phrase];

            if (pb.start < 0.0)
            {
                pb.start     = t;
                pb.firstMidi = midi;
            }

            pb.end = t + duration;
            pb.noteIds.add (nextId);
        }

        ++nextId;
        t += duration;
    }

    for (int i = 0; i < pattern.phraseLabels.size(); ++i)
    {
        const auto& pb = phraseBuilds[(size_t) i];

        if (pb.start < 0.0)
            continue;

        // A transposing exercise names the key each repetition sits in. "Run 9"
        // is a number; "Run 9 (F4)" is the thing the review is actually telling
        // you about — that the wheels come off at F, which is a fact about the
        // singer's voice rather than about the ninth time round.
        const auto label = (spec.transposeStep != 0 && pb.firstMidi >= 0)
                             ? pattern.phraseLabels[i] + " (" + noteNameFor (pb.firstMidi) + ")"
                             : pattern.phraseLabels[i];

        juce::DynamicObject::Ptr phrase (new juce::DynamicObject());
        phrase->setProperty ("id", i);
        phrase->setProperty ("startSeconds", pb.start);
        phrase->setProperty ("endSeconds", pb.end);
        phrase->setProperty ("text", label);
        phrase->setProperty ("noteIds", pb.noteIds);

        phrasesArray.add (juce::var (phrase.get()));
    }

    //-------------------------------------------------------------------------
    const auto rootName = noteNameFor (rootMidi);

    juce::DynamicObject::Ptr song (new juce::DynamicObject());
    song->setProperty ("id", "exercise-" + getName (spec.kind).toLowerCase()
                                              .replaceCharacter (' ', '-')
                                              .retainCharacters ("abcdefghijklmnopqrstuvwxyz0123456789-"));
    song->setProperty ("title", getName (spec.kind) + " on " + rootName);
    song->setProperty ("artist", juce::String (spec.bpm) + " bpm exercise");
    song->setProperty ("durationSeconds", t + 1.5);
    song->setProperty ("tuningHz", 440.0);

    // The exercise's own root, as a pitch class: what makes degree-based
    // naming on a SAVED exercise mean the same thing as it did when generated.
    song->setProperty ("key", ((rootMidi % 12) + 12) % 12);

    juce::DynamicObject::Ptr generator (new juce::DynamicObject());

    // "manual", not "asr": these syllables are generated and exact. Marking
    // them auto-transcribed would put the italic "auto-transcribed" badge on a
    // lyric that is not a guess (see LyricStripComponent), which would teach the
    // singer to distrust the one lyric in the app that is definitely right.
    generator->setProperty ("lyricSource", "manual");
    generator->setProperty ("name", "ExerciseLibrary");

    juce::DynamicObject::Ptr root (new juce::DynamicObject());
    root->setProperty ("schemaVersion", "1.0");
    root->setProperty ("song", juce::var (song.get()));
    root->setProperty ("generator", juce::var (generator.get()));
    root->setProperty ("notes", notesArray);
    root->setProperty ("phrases", phrasesArray);

    return juce::var (root.get());
}

//==============================================================================
std::unique_ptr<Chart> ExerciseLibrary::buildChart (const ExerciseSpec& spec, juce::String& error)
{
    return Chart::parse (buildChartJson (spec), error);
}

} // namespace pr
