/*
    ==========================================================================

    Instrument.h — the one place that knows what instruments exist.

    An instrument is a PROFILE, not a code path. Everything downstream of the
    analysis front end already works on fractional MIDI against time, so the
    difference between singing a scale and playing it on a guitar is, almost
    entirely, three numbers: what range the exercise generator may write for,
    how many cents earn full credit, and where the pitch detector should look.

    The ONE structural exception is drums. A drum has no pitch, so there is
    nothing for the MPM detector or the cents ramp to say about one. Drums set
    `pitched == false`, which switches the worker thread to ONSET analysis:
    hits are detected in time and reported as "voiced at exactly the target
    note", which means the existing chart, highway and scorer keep working with
    no drum-specific code anywhere else. Timing accuracy becomes accuracy;
    pitch becomes irrelevant by construction rather than by special case.

    THREADING: pure data. Profiles are read on the message thread; the worker
    only ever sees the pitched/onset flag, bridged through an atomic in
    AudioEngine like every other cross-thread scalar.

    ==========================================================================
*/

#pragma once

#include <juce_core/juce_core.h>

namespace pr
{

//==============================================================================
enum class InstrumentId
{
    voice,
    guitar,
    bass,
    piano,
    drums
};

//==============================================================================
struct InstrumentProfile
{
    InstrumentId id;
    const char* name;

    /** False ONLY for drums: rhythm-only practice, onset-detected. */
    bool pitched;

    /** The MIDI range exercises are generated inside. Wider than any one
        player's comfort, narrower than the instrument's theoretical range —
        an exercise should stretch, not require a fretboard map to survive. */
    int lowestMidi;
    int highestMidi;

    /** Bounds of the exercise "Starting note" menu for this instrument. */
    int lowestRootMidi;
    int highestRootMidi;

    /** Where a fresh install starts this instrument's exercises. */
    int defaultRootMidi;
    int defaultBpm;

    /** Scoring tolerance defaults applied when the instrument is selected.
        A piano is an exact-pitch instrument and is scored tighter than a
        voice, whose vibrato the tolerances exist to accommodate (DESIGN.md
        section 6). The user can still retune both from the UI afterwards. */
    float tFullCents;
    float tZeroCents;

    /** Free-play search range for the pitch detector, in Hz. A bass low E is
        41 Hz — below the voice detector's old floor and invisible unless the
        search range follows the instrument. */
    float detectorMinHz;
    float detectorMaxHz;

    /** How far above/below a chart's current note the detector may search, in
        semitones. A voice stays within an octave of its chart; a bass line
        under a vocal melody does not, and without a wider window the bassist
        is simply not heard. */
    float targetMarginSemitones;
};

namespace Instruments
{

constexpr int kNumInstruments = 5;

/** Ordered voice-first, matching the menu order everywhere. */
const InstrumentProfile& get (InstrumentId);

/** Case-insensitive lookup by profile name. Returns nullptr for anything that
    is not exactly one of the five names — an unknown stored value must fall
    back to the default, never invent a sixth instrument. */
const InstrumentProfile* findByName (const juce::String& name);

inline juce::String nameOf (InstrumentId id) { return get (id).name; }

inline const InstrumentProfile& getDefault() { return get (InstrumentId::voice); }

} // namespace Instruments

} // namespace pr
