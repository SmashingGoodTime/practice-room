/*
    ==========================================================================

    StudentProfile.h — who is standing at the microphone.

    WHY THIS EXISTS
    ---------------
    The app is about to be tested with a class of students sharing one machine.
    Until now every persisted value — instrument, root, tempo, latency
    offsets — belonged to the INSTALL (AppSettings), so student B inherited
    student A's bass register and Bluetooth delay. A profile is the same set of
    numbers, keyed to a PERSON instead:

      name                  who they are (also the file name)
      instrument            what they practise
      rangeLow/HighMidi     their measured comfortable range (the range finder)
      rootMidi / bpm        where their exercises start
      tFullCents/tZeroCents their scoring tolerances
      input/outputLatencyMs their headphones' round trip

    STORAGE: one small JSON file per student under
    %APPDATA%/PracticeRoom/students/<name>.json. Hand-editable, deletable,
    copyable onto a USB stick with the rest of a class's profiles — which is
    the whole reason it is not rows in a database.

    TAKE HISTORY: takes already live on disk next to their songs, keyed by
    timestamp; what was missing was WHO sang. Each finished, recorded take
    appends one line to students/<name>.history.jsonl (see appendHistory), and
    AppSettings::getTakesDirectory files the WAVs under takes/<student>/ so a
    song folder's takes directory answers "what did this class do" per student
    without opening a single sidecar.

    THREADING: message thread only, like AppSettings. Pure juce_core.

    ==========================================================================
*/

#pragma once

#include <juce_core/juce_core.h>

namespace pr
{

struct StudentProfile
{
    juce::String name;

    juce::String instrumentName;     // an InstrumentProfile name; empty = default

    /** Measured comfortable range, MIDI numbers. `rangeKnown` is false until
        the range finder has run for this student — an unmeasured range must
        never constrain anything, because a guess would be worse than the
        instrument default it replaces. */
    int  rangeLowMidi  = 0;
    int  rangeHighMidi = 0;
    bool rangeKnown    = false;

    int  rootMidi          = 0;      // 0 = "nothing stored, use AppSettings"
    int  bpm               = 0;
    float tFullCents       = 0.0f;   // 0 = not stored
    float tZeroCents       = 0.0f;
    int  inputLatencyMs    = -1;     // negative = not stored
    int  outputLatencyMs   = -1;
};

//==============================================================================
/** Load/save/list for StudentProfile, plus the per-student take history.
    All static; no state anywhere. */
namespace StudentProfiles
{

/** %APPDATA%/PracticeRoom/students. Created on first use. */
juce::File directory();

/** Every saved student name, alphabetically. Derived from the files that are
    there — there is no registry to fall out of sync with the folder. */
juce::StringArray listNames();

/** Loads by name. Returns false if no such student; `out` is then untouched. */
bool load (const juce::String& name, StudentProfile& out);

/** Writes the profile atomically enough for a shared machine: write-to-temp
    then move, so a half-written profile can never be loaded. */
bool save (const StudentProfile& profile);

/** True when the name can be turned into a legal file name and back — the
    gate every new-student entry goes through. Whitespace is trimmed, not an
    error; an empty result is. */
bool isValidName (const juce::String& name);

/** One line per recorded take, appended in order:
    students/<name>.history.jsonl
    Fields: dateISO, songId, title, percentInTune, meanCents, headline, file.
    A missing or unreadable history file is not an error — it just starts. */
bool appendHistory (const juce::String& name,
                    const juce::String& dateISO,
                    const juce::String& songId,
                    const juce::String& title,
                    float percentInTune,
                    float meanCents,
                    const juce::String& headline,
                    const juce::File& takeFile);

/** Reads the whole history file back, one JSON object per line. Tolerant of
    blank lines and (by design) nothing else — a corrupt line is skipped. */
juce::Array<juce::var> readHistory (const juce::String& name);

} // namespace StudentProfiles

} // namespace pr
