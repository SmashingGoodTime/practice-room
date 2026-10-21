#pragma once

#include "ChartWriter.h"
#include "../app/DataDirectory.h"

namespace pr
{
// Drafts are separate from chart.json and retain the original audio directory.
// The source fingerprint prevents silently applying a draft to a rebuilt chart.
class ChartDrafts
{
public:
    explicit ChartDrafts (juce::File folder = dataDirectory().getChildFile ("drafts"))
        : directory (std::move (folder)) {}

    juce::File fileFor (const Chart& chart) const
    {
        const auto identity = chart.getSourceFile() == juce::File()
            ? "exercise:" + chart.getSongId() : chart.getSourceFile().getFullPathName();
        return directory.getChildFile (juce::String::toHexString (identity.hashCode64()) + ".json");
    }

    bool save (const Chart& chart) const
    {
        if (! chart.isModified()) return discard (chart);
        if (directory.createDirectory().failed()) return false;
        auto* obj = new juce::DynamicObject();
        juce::var draft (obj);
        const auto source = chart.getSourceFile();
        obj->setProperty ("sourceFile", source == juce::File() ? juce::String() : source.getFullPathName());
        obj->setProperty ("sourceHash", source.loadFileAsString().hashCode64());
        obj->setProperty ("title", chart.getTitle());
        obj->setProperty ("savedAt", juce::Time::getCurrentTime().toISO8601 (true));
        obj->setProperty ("chart", ChartWriter::toJson (chart, juce::JSON::parse (source)));
        return fileFor (chart).replaceWithText (juce::JSON::toString (draft));
    }

    bool discard (const Chart& chart) const { return fileFor (chart).deleteFile(); }

    bool matchesSource (const Chart& chart) const
    {
        const auto draft = juce::JSON::parse (fileFor (chart));
        return draft.isObject()
            && draft["sourceFile"].toString() == chart.getSourceFile().getFullPathName()
            && (juce::int64) draft["sourceHash"] == chart.getSourceFile().loadFileAsString().hashCode64();
    }

    std::unique_ptr<Chart> load (const juce::File& file, juce::String& error) const
    {
        const auto draft = juce::JSON::parse (file);
        auto result = Chart::parse (draft["chart"], error);
        if (result != nullptr)
        {
            const auto source = draft["sourceFile"].toString();
            result->setSourceFile (source.isEmpty() ? juce::File() : juce::File (source));
            result->markRecovered();
        }
        return result;
    }

    juce::Array<juce::File> list() const
    {
        return directory.findChildFiles (juce::File::findFiles, false, "*.json");
    }

private:
    juce::File directory;
};
} // namespace pr
