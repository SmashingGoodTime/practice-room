#include "StudentProfile.h"

namespace pr
{

namespace
{
juce::File fileFor (const juce::String& name)
{
    // createLegalFileName rather than a hash: the point of one file per
    // student is that a teacher can see and copy them.
    return StudentProfiles::directory().getChildFile (
               juce::File::createLegalFileName (name) + ".json");
}

juce::File historyFileFor (const juce::String& name)
{
    return StudentProfiles::directory().getChildFile (
               juce::File::createLegalFileName (name) + ".history.jsonl");
}
}

//==============================================================================
juce::File StudentProfiles::directory()
{
    auto dir = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                  .getChildFile ("PracticeRoom")
                  .getChildFile ("students");

    dir.createDirectory();
    return dir;
}

juce::StringArray StudentProfiles::listNames()
{
    juce::StringArray names;

    for (const auto& entry : directory().findChildFiles (
             juce::File::findFiles, false, "*.json"))
        names.add (entry.getFileNameWithoutExtension());

    names.sortNatural();
    return names;
}

bool StudentProfiles::load (const juce::String& name, StudentProfile& out)
{
    if (! isValidName (name))
        return false;

    const auto root = juce::JSON::parse (fileFor (name));

    if (root.getDynamicObject() == nullptr)
        return false;

    const auto get = [&root] (const char* key) -> juce::var
    {
        return root.getProperty (juce::Identifier (key), juce::var());
    };

    const auto asInt = [] (const juce::var& v, int fallback) -> int
    {
        return v.isVoid() ? fallback : (int) v;
    };

    const auto asFloat = [] (const juce::var& v, float fallback) -> float
    {
        return v.isVoid() ? fallback : (float) (double) v;
    };

    out.name            = name;
    out.instrumentName  = get ("instrument").toString();
    out.rangeLowMidi    = asInt   (get ("rangeLowMidi"), 0);
    out.rangeHighMidi   = asInt   (get ("rangeHighMidi"), 0);
    out.rangeKnown      = (bool) get ("rangeKnown");
    out.rootMidi        = asInt   (get ("rootMidi"), 0);
    out.bpm             = asInt   (get ("bpm"), 0);
    out.tFullCents      = asFloat (get ("tFullCents"), 0.0f);
    out.tZeroCents      = asFloat (get ("tZeroCents"), 0.0f);
    out.inputLatencyMs  = asInt   (get ("inputLatencyMs"), -1);
    out.outputLatencyMs = asInt   (get ("outputLatencyMs"), -1);

    return true;
}

bool StudentProfiles::save (const StudentProfile& profile)
{
    if (! isValidName (profile.name))
        return false;

    juce::DynamicObject::Ptr root (new juce::DynamicObject());

    root->setProperty ("name",            profile.name);
    root->setProperty ("instrument",      profile.instrumentName);

    // A measured range is written even when rangeKnown is false — the two
    // numbers are then inert — so a half-finished range-finding session is
    // not silently forgotten by a save from somewhere else.
    root->setProperty ("rangeLowMidi",    profile.rangeLowMidi);
    root->setProperty ("rangeHighMidi",   profile.rangeHighMidi);
    root->setProperty ("rangeKnown",      profile.rangeKnown);

    root->setProperty ("rootMidi",        profile.rootMidi);
    root->setProperty ("bpm",             profile.bpm);
    root->setProperty ("tFullCents",      (double) profile.tFullCents);
    root->setProperty ("tZeroCents",      (double) profile.tZeroCents);
    root->setProperty ("inputLatencyMs",  profile.inputLatencyMs);
    root->setProperty ("outputLatencyMs", profile.outputLatencyMs);

    const auto target = fileFor (profile.name);
    const auto temp   = target.getSiblingFile (target.getFileName() + ".tmp");

    if (! temp.replaceWithText (juce::JSON::toString (juce::var (root.get()), false, 2)))
        return false;

    return temp.moveFileTo (target);
}

bool StudentProfiles::isValidName (const juce::String& name)
{
    const auto trimmed = name.trim();

    if (trimmed.isEmpty())
        return false;

    // The round-trip test: whatever the picker accepted has to survive becoming
    // a file name AND coming back off the directory listing unchanged, or the
    // student's second session would silently be someone new.
    const auto legal = juce::File::createLegalFileName (trimmed).trim();

    return legal.isNotEmpty() && legal.equalsIgnoreCase (trimmed)
             && ! legal.startsWithChar ('.');
}

bool StudentProfiles::appendHistory (const juce::String& name,
                                     const juce::String& dateISO,
                                     const juce::String& songId,
                                     const juce::String& title,
                                     float percentInTune,
                                     float meanCents,
                                     const juce::String& headline,
                                     const juce::File& takeFile)
{
    if (! isValidName (name))
        return false;

    juce::DynamicObject::Ptr entry (new juce::DynamicObject());

    entry->setProperty ("dateISO",        dateISO);
    entry->setProperty ("songId",         songId);
    entry->setProperty ("title",          title);
    entry->setProperty ("percentInTune",  (double) percentInTune);
    entry->setProperty ("meanCents",      (double) meanCents);
    entry->setProperty ("headline",       headline);
    entry->setProperty ("file",           takeFile.getFullPathName());

    auto stream = historyFileFor (name).createOutputStream();

    if (stream == nullptr)
        return false;

    // Appended text, one object per line: a class of thirty students produces
    // thousands of these over a term, and rewriting the whole file per take
    // would be paying O(n^2) for nothing. allOnOneLine is load-bearing — the
    // default layout is multi-line, and this file is read line by line.
    stream->writeText (juce::JSON::toString (juce::var (entry.get()), true) + "\n",
                       false, false, "\n");
    stream->flush();
    return true;
}

juce::Array<juce::var> StudentProfiles::readHistory (const juce::String& name)
{
    juce::Array<juce::var> entries;

    const auto text = historyFileFor (name).loadFileAsString();

    for (const auto& line : juce::StringArray::fromLines (text))
    {
        const auto trimmed = line.trim();

        if (trimmed.isEmpty())
            continue;

        const auto parsed = juce::JSON::parse (trimmed);

        if (parsed.getDynamicObject() != nullptr)
            entries.add (parsed);
    }

    return entries;
}

} // namespace pr
