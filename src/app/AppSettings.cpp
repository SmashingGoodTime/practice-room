#include "DataDirectory.h"
#include "AppSettings.h"

// For the length presets only. Header-only use of a constant — this file gains
// no link dependency on the exercise generator, and the alternative is the same
// number written down in two places, which is how the two would drift.
#include "../exercise/ExerciseLibrary.h"

namespace pr
{

namespace
{
    // Keys are written into a file a user may one day open, so they are spelled
    // out rather than abbreviated.
    constexpr const char* kSongLibraryRoot   = "songLibraryRoot";
    constexpr const char* kLastChartDir      = "lastChartDirectory";
    constexpr const char* kLastAudioDir      = "lastAudioDirectory";
    constexpr const char* kMonitorGainDb     = "monitorGainDb";
    constexpr const char* kMonitorEnabled    = "monitorEnabled";
    constexpr const char* kOutputLatencyMs   = "outputLatencyMs";
    constexpr const char* kInputLatencyMs    = "inputLatencyMs";
    constexpr const char* kExerciseRootMidi  = "exerciseRootMidi";
    constexpr const char* kExerciseBpm       = "exerciseBpm";
    constexpr const char* kExerciseLengthSec = "exerciseLengthSeconds";
    constexpr const char* kInstrument        = "instrument";
    constexpr const char* kStudentName       = "studentName";
    constexpr const char* kNoteNamingMode    = "noteNamingMode";

    /** How far up from the executable to look for the repo. A Release build
        lands in build/PracticeRoom_artefacts/Release/Standalone/, which is four
        levels down; six gives room for a differently-nested build tree without
        wandering off into C:\. */
    constexpr int kMaxParentHops = 6;

   #if JUCE_LINUX || JUCE_BSD
    /** Where the settings file belongs on Linux.

        juce::PropertiesFile::Options builds its Linux path as `~/<folderName>`
        and ignores userApplicationDataDirectory entirely, so the stock default
        is a VISIBLE ~/PracticeRoom/ — while theme.json (Theme.cpp) and the
        song-library fallback (defaultLibraryRoot, below) both sit under
        ~/.config/PracticeRoom/. Three pieces of state for one app, in two
        places, one of them not hidden and not XDG-conformant.

        Deriving the path from userApplicationDataDirectory puts all three in one
        directory AND honours XDG_CONFIG_HOME, which a hardcoded ".config" would
        quietly get wrong on a machine that sets it. */
    juce::File xdgSettingsFile (const juce::PropertiesFile::Options& options)
    {
        return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                  .getChildFile (options.folderName)
                  .getChildFile (options.applicationName)
                  .withFileExtension (options.filenameSuffix);
    }

    /** One-time move of a pre-XDG settings file.

        Without this, changing the path silently orphans every existing setting:
        the app comes up with defaults, the user's monitor level and remembered
        folders appear to have been forgotten, and the old file sits in the home
        directory forever with nothing to point at it.

        Only ever moves INTO an empty slot, so a file already at the new location
        always wins and this cannot clobber newer state. The old directory is
        removed only when empty — File::deleteFile() is rmdir() for a directory,
        which fails on a non-empty one — so anything else a user put in there
        survives. */
    void migrateLegacySettingsFile (const juce::File& legacy, const juce::File& target)
    {
        if (target.existsAsFile() || ! legacy.existsAsFile() || legacy == target)
            return;

        target.getParentDirectory().createDirectory();

        if (legacy.moveFileTo (target))
            legacy.getParentDirectory().deleteFile();
    }
   #endif
}

//==============================================================================
AppSettings::AppSettings()
{
    juce::PropertiesFile::Options options;
    options.applicationName     = "PracticeRoom";
    options.filenameSuffix      = ".settings";
    options.folderName          = "PracticeRoom";
    options.osxLibrarySubFolder = "Application Support";

    if (juce::SystemStats::getEnvironmentVariable ("PRACTICE_ROOM_DATA", {}).isNotEmpty())
    {
        props = std::make_unique<juce::PropertiesFile> (
            dataDirectory().getChildFile ("PracticeRoom.settings"), options);
        return;
    }

    // Autosave on a timer as well as on demand, so a setting survives a crash
    // that never reaches our own save().
    options.millisecondsBeforeSaving = 2000;
    options.storageFormat            = juce::PropertiesFile::storeAsXML;

   #if JUCE_LINUX || JUCE_BSD
    // getDefaultFile() would hand back ~/PracticeRoom/PracticeRoom.settings here.
    // Take the XDG path instead, carrying any existing file across on the way.
    const auto settingsFile = xdgSettingsFile (options);
    migrateLegacySettingsFile (options.getDefaultFile(), settingsFile);
   #else
    // Byte-identical to PropertiesFile(Options), which is itself defined as
    // PropertiesFile(o.getDefaultFile(), o). Windows and macOS are untouched.
    const auto settingsFile = options.getDefaultFile();
   #endif

    props = std::make_unique<juce::PropertiesFile> (settingsFile, options);
}

AppSettings::~AppSettings()
{
    save();
}

void AppSettings::save()
{
    if (props != nullptr)
        props->saveIfNeeded();
}

juce::File AppSettings::getSettingsFile() const
{
    return props != nullptr ? props->getFile() : juce::File();
}

//==============================================================================
juce::File AppSettings::defaultLibraryRoot()
{
    return dataDirectory()
              .getChildFile ("songs");
}

juce::File AppSettings::detectRepoSongsDirectory()
{
    // Walk up from the executable. `songs` alone is too weak a signal — plenty
    // of unrelated folders are called that — so require it to sit next to the
    // things that make this THIS repo.
    auto dir = juce::File::getSpecialLocation (juce::File::currentExecutableFile)
                  .getParentDirectory();

    for (int hop = 0; hop < kMaxParentHops && dir.isDirectory(); ++hop)
    {
        const auto songs = dir.getChildFile ("songs");

        const auto looksLikeTheRepo = dir.getChildFile ("CMakeLists.txt").existsAsFile()
                                   || dir.getChildFile ("docs").getChildFile ("DESIGN.md").existsAsFile()
                                   || dir.getChildFile ("python").getChildFile ("practicechart").isDirectory();

        if (songs.isDirectory() && looksLikeTheRepo)
            return songs;

        const auto parent = dir.getParentDirectory();

        if (parent == dir)          // reached the volume root
            break;

        dir = parent;
    }

    return {};
}

juce::File AppSettings::getSongLibraryRoot() const
{
    // 1. An explicit choice always wins — but only while it still exists. A
    //    stale saved path (unplugged drive) must fall through to something
    //    usable rather than opening a chooser at a dead location.
    if (props != nullptr)
    {
        const auto saved = props->getValue (kSongLibraryRoot);

        if (saved.isNotEmpty())
        {
            const juce::File dir (saved);

            if (dir.isDirectory())
                return dir;
        }
    }

    // 2. The repo's own songs/, which is where the CLI puts them.
    if (const auto repo = detectRepoSongsDirectory(); repo.isDirectory())
        return repo;

    // 3. The documented library root. Created, so the chooser has somewhere to
    //    open even on a first run with no songs at all.
    auto fallback = defaultLibraryRoot();
    fallback.createDirectory();
    return fallback;
}

void AppSettings::setSongLibraryRoot (const juce::File& dir)
{
    if (props == nullptr)
        return;

    if (dir.isDirectory())
        props->setValue (kSongLibraryRoot, dir.getFullPathName());
    else
        props->removeValue (kSongLibraryRoot);      // back to auto-detection
}

//==============================================================================
juce::File AppSettings::getLastChartDirectory() const
{
    if (props != nullptr)
    {
        const auto saved = props->getValue (kLastChartDir);

        if (saved.isNotEmpty())
        {
            const juce::File dir (saved);

            if (dir.isDirectory())
                return dir;
        }
    }

    return getSongLibraryRoot();
}

void AppSettings::setLastChartDirectory (const juce::File& dir)
{
    if (props != nullptr && dir.isDirectory())
        props->setValue (kLastChartDir, dir.getFullPathName());
}

juce::File AppSettings::getLastAudioDirectory() const
{
    if (props != nullptr)
    {
        const auto saved = props->getValue (kLastAudioDir);

        if (saved.isNotEmpty())
        {
            const juce::File dir (saved);

            if (dir.isDirectory())
                return dir;
        }
    }

    return juce::File::getSpecialLocation (juce::File::userMusicDirectory);
}

void AppSettings::setLastAudioDirectory (const juce::File& dir)
{
    if (props != nullptr && dir.isDirectory())
        props->setValue (kLastAudioDir, dir.getFullPathName());
}

//==============================================================================
juce::File AppSettings::getTakesDirectory (const juce::File& songDirectory,
                                           const juce::String& songId,
                                           const juce::String& studentName) const
{
    // Prefer the song's own folder: a take is only meaningful next to the chart
    // it was sung against, and keeping them together means copying a song
    // folder copies its history too.
    if (songDirectory.isDirectory() && songDirectory.hasWriteAccess())
    {
        // Keyed by student when there is one: on a shared machine the flat
        // takes/ directory answers "what did this class sing" and nothing else,
        // which is the wrong granularity for a teacher handing back feedback.
        const auto sub = studentName.trim().isNotEmpty()
                           ? juce::File::createLegalFileName (studentName.trim())
                           : juce::String();

        auto takes = songDirectory.getChildFile ("takes");

        if (sub.isNotEmpty())
            takes = takes.getChildFile (sub);

        if (takes.createDirectory().wasOk())
            return takes;
    }

    const auto safeId = songId.isNotEmpty()
                          ? juce::File::createLegalFileName (songId)
                          : juce::String ("unsorted");

    auto fallback = dataDirectory()
                       .getChildFile ("takes")
                       .getChildFile (safeId);

    fallback.createDirectory();
    return fallback;
}

//==============================================================================
float AppSettings::getMonitorGainDb() const
{
    if (props == nullptr)
        return -6.0f;

    // -6 dB rather than unity: the singer is already hearing themselves through
    // bone conduction and (on this rig) the Apollo Console, so monitoring here
    // is a supplement, not the whole signal.
    return juce::jlimit (-40.0f, 6.0f, (float) props->getDoubleValue (kMonitorGainDb, -6.0));
}

void AppSettings::setMonitorGainDb (float db)
{
    if (props != nullptr)
        props->setValue (kMonitorGainDb, (double) juce::jlimit (-40.0f, 6.0f, db));
}

bool AppSettings::getMonitorEnabled() const
{
    // OFF by default, and that default is load-bearing — see the long comment
    // on setMonitorMic() in AudioEngine.h.
    return props != nullptr && props->getBoolValue (kMonitorEnabled, false);
}

void AppSettings::setMonitorEnabled (bool shouldMonitor)
{
    if (props != nullptr)
        props->setValue (kMonitorEnabled, shouldMonitor);
}

//==============================================================================
int AppSettings::getOutputLatencyMs() const
{
    if (props == nullptr)
        return 0;

    return juce::jlimit (0, kMaxLatencyMs, props->getIntValue (kOutputLatencyMs, 0));
}

void AppSettings::setOutputLatencyMs (int ms)
{
    if (props != nullptr)
        props->setValue (kOutputLatencyMs, juce::jlimit (0, kMaxLatencyMs, ms));
}

int AppSettings::getInputLatencyMs() const
{
    if (props == nullptr)
        return 0;

    return juce::jlimit (0, kMaxLatencyMs, props->getIntValue (kInputLatencyMs, 0));
}

void AppSettings::setInputLatencyMs (int ms)
{
    if (props != nullptr)
        props->setValue (kInputLatencyMs, juce::jlimit (0, kMaxLatencyMs, ms));
}

//==============================================================================
int AppSettings::getExerciseRootMidi() const
{
    if (props == nullptr)
        return 60;

    return juce::jlimit (36, 84, props->getIntValue (kExerciseRootMidi, 60));
}

void AppSettings::setExerciseRootMidi (int midi)
{
    if (props != nullptr)
        props->setValue (kExerciseRootMidi, juce::jlimit (36, 84, midi));
}

int AppSettings::getExerciseBpm() const
{
    if (props == nullptr)
        return 72;

    return juce::jlimit (30, 200, props->getIntValue (kExerciseBpm, 72));
}

void AppSettings::setExerciseBpm (int bpm)
{
    if (props != nullptr)
        props->setValue (kExerciseBpm, juce::jlimit (30, 200, bpm));
}

int AppSettings::getExerciseLengthSeconds() const
{
    // Defaults to the medium preset rather than the shortest one: a warm-up you
    // finish before your voice has warmed up is not a warm-up.
    if (props == nullptr)
        return ExerciseLibrary::kMediumSeconds;

    return juce::jlimit (20, 600, props->getIntValue (kExerciseLengthSec,
                                                      ExerciseLibrary::kMediumSeconds));
}

void AppSettings::setExerciseLengthSeconds (int seconds)
{
    if (props != nullptr)
        props->setValue (kExerciseLengthSec, juce::jlimit (20, 600, seconds));
}

//==============================================================================
juce::String AppSettings::getInstrument() const
{
    if (props == nullptr)
        return Instruments::getDefault().name;

    // An unknown stored value falls back to the default rather than being
    // passed on — nothing downstream should ever have to invent a sixth
    // instrument because a settings file was hand-edited.
    const auto stored = props->getValue (kInstrument, Instruments::getDefault().name);

    return Instruments::findByName (stored) != nullptr ? stored
                                                       : Instruments::getDefault().name;
}

void AppSettings::setInstrument (const juce::String& name)
{
    if (props == nullptr || Instruments::findByName (name) == nullptr)
        return;

    props->setValue (kInstrument, name);
}

//==============================================================================
juce::String AppSettings::getStudentName() const
{
    return props != nullptr ? props->getValue (kStudentName).trim() : juce::String();
}

void AppSettings::setStudentName (const juce::String& name)
{
    if (props != nullptr)
        props->setValue (kStudentName, name.trim());
}

int AppSettings::getNoteNamingMode() const
{
    // Anything the UI did not write is treated as letters rather than trusted:
    // a hand-edited settings file must not invent a fourth vocabulary.
    const auto mode = props != nullptr ? props->getIntValue (kNoteNamingMode, 0) : 0;

    return juce::jlimit (0, 2, mode);
}

void AppSettings::setNoteNamingMode (int mode)
{
    if (props != nullptr)
        props->setValue (kNoteNamingMode, juce::jlimit (0, 2, mode));
}

} // namespace pr
