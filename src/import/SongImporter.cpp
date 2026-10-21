#include "../app/DataDirectory.h"
/*
  ==============================================================================

    SongImporter.cpp
    Practice Room — M3.5

  ==============================================================================
*/

#include "SongImporter.h"

namespace pr
{

namespace
{
    /** How long to wait for the CLI to notice the cancel file before killing it
        outright. It polls at stage boundaries and every 250 ms during
        separation, so this is generous. */
    constexpr int kCancelGraceMs = 8000;

    /** Non-protocol output kept for the error report. Enough to hold a Python
        traceback, not enough to hold a whole separation's worth of tqdm. */
    constexpr int kTailLines = 60;

    juce::String describeStage (const juce::String& stage)
    {
        // The two slow stages say so. A bar that sits still for two minutes is
        // only alarming if nothing told you it was going to.
        if (stage == "ingest")   return "Reading the file";
        if (stage == "separate") return "Separating the vocal from the backing"
                                        " - the slow one, a couple of minutes";
        if (stage == "f0")       return "Tracking the pitch of the vocal";
        if (stage == "notes")    return "Finding the notes";
        if (stage == "lyrics")   return "Transcribing the lyrics - this one takes a while too";
        if (stage == "chart")    return "Writing the chart";
        if (stage == "separate-parts") return "Separating this instrument's own part";
        if (stage == "sheet")    return "Working out the key, the beat and the chords";
        return stage;
    }
}

//==============================================================================
SongImporter::SongImporter()
    : juce::Thread ("pr-song-import")
{
}

SongImporter::~SongImporter()
{
    cancel();
    stopThread (kCancelGraceMs + 2000);
    cancelPendingUpdate();

    if (cancelFile.existsAsFile())
        cancelFile.deleteFile();
}

//==============================================================================
juce::File SongImporter::getSettingsFile()
{
    return dataDirectory()
              .getChildFile ("importer.json");
}

void SongImporter::setInterpreter (const juce::File& python)
{
    auto file = getSettingsFile();
    file.getParentDirectory().createDirectory();

    juce::DynamicObject::Ptr obj (new juce::DynamicObject());
    obj->setProperty ("pythonPath", python == juce::File() ? juce::String()
                                                           : python.getFullPathName());

    file.replaceWithText (juce::JSON::toString (juce::var (obj.get()), true));
}

juce::File SongImporter::searchForInterpreterNear (const juce::File& start)
{
    // Walk up from the executable. A Release build lives at
    // build/PracticeRoom_artefacts/Release/Standalone/, which is four levels
    // below the repo root, so eight is comfortable headroom without wandering
    // off into C:\.
    auto dir = start;

    for (int i = 0; i < 8 && dir != juce::File(); ++i)
    {
        const auto candidate = dir.getChildFile (".venv")
                                  .getChildFile ("Scripts")
                                  .getChildFile ("python.exe");

        if (candidate.existsAsFile())
            return candidate;

        const auto posix = dir.getChildFile (".venv").getChildFile ("bin").getChildFile ("python");

        if (posix.existsAsFile())
            return posix;

        const auto parent = dir.getParentDirectory();

        if (parent == dir)
            break;

        dir = parent;
    }

    return {};
}

juce::File SongImporter::findInterpreter()
{
    // 1. Explicitly chosen.
    if (auto settings = getSettingsFile(); settings.existsAsFile())
    {
        const auto parsed = juce::JSON::parse (settings.loadFileAsString());

        if (auto* obj = parsed.getDynamicObject())
        {
            const auto saved = obj->getProperty ("pythonPath").toString();

            if (saved.isNotEmpty() && juce::File (saved).existsAsFile())
                return juce::File (saved);
        }
    }

    // 2. Environment.
    const auto fromEnv = juce::SystemStats::getEnvironmentVariable ("PRACTICECHART_PYTHON", {});

    if (fromEnv.isNotEmpty() && juce::File (fromEnv).existsAsFile())
        return juce::File (fromEnv);

    // 3. The repo's own venv, found by walking up from the binary.
    return searchForInterpreterNear (
        juce::File::getSpecialLocation (juce::File::currentExecutableFile).getParentDirectory());
}

bool SongImporter::checkInterpreter (const juce::File& python, juce::String& error,
                                      std::function<bool()> cancelled, int timeoutMs)
{
    if (python == juce::File() || ! python.existsAsFile())
    {
        error = "No Python interpreter found. Point it at the venv's python.exe.";
        return false;
    }

    juce::ChildProcess probe;
    juce::StringArray cmd { python.getFullPathName(), "-c", "import practicechart" };

    if (! probe.start (cmd, juce::ChildProcess::wantStdOut | juce::ChildProcess::wantStdErr))
    {
        error = "Could not run " + python.getFileName();
        return false;
    }

    const auto deadline = juce::Time::getMillisecondCounterHiRes() + timeoutMs;
    while (! probe.waitForProcessToFinish (50))
    {
        if ((cancelled && cancelled())
            || juce::Time::getMillisecondCounterHiRes() >= deadline)
        {
            probe.kill();
            probe.waitForProcessToFinish (1000);
            error = cancelled && cancelled() ? "Import cancelled."
                                               : "Timed out checking " + python.getFileName();
            return false;
        }
    }
    const auto output = probe.readAllProcessOutput();

    if (probe.getExitCode() != 0)
    {
        error = "'practicechart' is not installed in " + python.getFullPathName()
                  + " - run: pip install -e python"
                  + (output.isNotEmpty() ? "\n" + output.trim() : juce::String());
        return false;
    }

    return true;
}

juce::String SongImporter::getAudioFilePatterns()
{
    return "*.wav;*.flac;*.mp3;*.m4a;*.aac;*.ogg;*.opus;*.wma;"
           "*.mp4;*.m4v;*.mkv;*.webm;*.mov;*.avi";
}

//==============================================================================
bool SongImporter::start (const juce::File& audioFile, const juce::String& partToChart,
                          juce::String& error)
{
    if (isThreadRunning())
    {
        error = "An import is already running.";
        return false;
    }

    if (! audioFile.existsAsFile())
    {
        error = "No such file: " + audioFile.getFullPathName();
        return false;
    }

    interpreter = findInterpreter();

    if (! interpreter.existsAsFile())
    {
        error = "No Python interpreter found. Choose the analysis environment's Python.";
        return false;
    }

    sourceFile = audioFile;

    // Anything other than a known part name falls back to the vocal chart —
    // an unknown value must never silently change what gets imported.
    //
    // Kept as an explicit list rather than "anything non-empty": the value
    // becomes a --part argument to the pipeline, whose click.Choice would
    // reject an unknown one with a stack trace the user has to read, and the
    // vocal chart is a far better answer to a typo than a crash.
    part = (partToChart == "bass" || partToChart == "guitar"
              || partToChart == "piano" || partToChart == "drums")
             ? partToChart : "voice";

    // In the temp directory rather than the song folder: the song folder does
    // not exist yet at this point, and a stray cancel file left in it by a
    // crash would silently abort every later run.
    cancelFile = juce::File::getSpecialLocation (juce::File::tempDirectory)
                   .getChildFile ("pr-import-cancel-"
                                    + juce::String (juce::Random::getSystemRandom().nextInt (1 << 30))
                                    + ".flag");
    cancelFile.deleteFile();

    {
        const juce::ScopedLock sl (lock);
        pending = {};
        outcome = {};
        havePendingProgress = false;
        haveOutcome = false;
        outcomeRecorded = false;
    }

    tail.clearQuick();

    startThread (juce::Thread::Priority::background);
    return true;
}

void SongImporter::cancel()
{
    if (! isThreadRunning())
        return;

    // Creating the file IS the cancel. See the header: the separator is a
    // grandchild in another venv and only the CLI can stop it cleanly.
    if (cancelFile != juce::File())
        cancelFile.replaceWithText ("cancel");

    signalThreadShouldExit();
}

//==============================================================================
void SongImporter::run()
{
    juce::String probeError;
    if (! checkInterpreter (interpreter, probeError, [this] { return threadShouldExit(); }))
    {
        const juce::ScopedLock sl (lock);
        outcome = {};
        outcome.message = probeError;
        outcome.cancelled = threadShouldExit();
        haveOutcome = true;
        triggerAsyncUpdate();
        return;
    }

    // Pipes on Windows block while waiting to fill a read. A regular file lets
    // us tail available bytes and check cancellation even when Python is silent.
    juce::TemporaryFile logFile (".log");
    if (! logFile.getFile().replaceWithText ({}))
    {
        const juce::ScopedLock sl (lock);
        outcome = {};
        outcome.message = "Could not create an import progress log.";
        haveOutcome = true;
        triggerAsyncUpdate();
        return;
    }
    juce::StringArray cmd {
        interpreter.getFullPathName(), "-u", "-c",
        "import os,runpy,sys; f=open(sys.argv[1],'ab',buffering=0); "
        "os.dup2(f.fileno(),1); os.dup2(f.fileno(),2); "
        "sys.stdout=sys.__stdout__=open(1,'w',encoding='utf-8',buffering=1,closefd=False); "
        "sys.stderr=sys.__stderr__=open(2,'w',encoding='utf-8',buffering=1,closefd=False); "
        "sys.argv=sys.argv[2:]; runpy.run_module('practicechart.cli',run_name='__main__')",
        logFile.getFile().getFullPathName(), "practicechart.cli", "add-song",
        sourceFile.getFullPathName(), "--progress-json", "--cancel-file",
        cancelFile.getFullPathName()
    };

    // Which part to chart. "voice" is the CLI default, so it is only sent when
    // it differs - keeps the command line identical to before for singers.
    if (part != "voice")
    {
        cmd.add ("--part");
        cmd.add (part);
    }

    juce::ChildProcess proc;

    if (! proc.start (cmd, 0))
    {
        const juce::ScopedLock sl (lock);
        outcome = {};
        outcome.message = "Could not start the chart pipeline.";
        haveOutcome = true;
        triggerAsyncUpdate();
        return;
    }

    std::string buffer;
    double cancelledAtMs = -1.0;
    juce::FileInputStream log (logFile.getFile());

    for (;;)
    {
        char raw[8192];
        const auto got = log.read (raw, (int) sizeof (raw));
        if (got > 0)
            buffer.append (raw, (size_t) got);

        for (auto nl = buffer.find ('\n'); nl != std::string::npos; nl = buffer.find ('\n'))
        {
            consume (juce::String::fromUTF8 (buffer.data(), (int) nl).trim());
            buffer.erase (0, nl + 1);
        }
        // Bound a malformed/noisy child's unfinished line. Decode only complete
        // lines, so a UTF-8 character split between reads is kept intact.
        if (buffer.size() > 1024 * 1024)
            buffer.clear();

        if (threadShouldExit())
        {
            const auto now = juce::Time::getMillisecondCounterHiRes();
            if (cancelledAtMs < 0.0)
                cancelledAtMs = now;
            if (now - cancelledAtMs >= kCancelGraceMs)
            {
                proc.kill();
                proc.waitForProcessToFinish (1000);
                break;
            }
        }
        if (got <= 0 && ! proc.isRunning())
            break;
        if (got <= 0)
            wait (25);
    }
    if (! buffer.empty())
        consume (juce::String::fromUTF8 (buffer.data(), (int) buffer.size()).trim());

    proc.waitForProcessToFinish (1000);
    const auto exitCode = proc.getExitCode();
    cancelFile.deleteFile();

    const juce::ScopedLock sl (lock);

    if (! outcomeRecorded)
    {
        // No done and no error event. Either the child died before it could say
        // anything, or it was killed. Report the captured text rather than a
        // bare exit code - that text is usually a Python traceback.
        outcome = {};
        outcome.message = "The chart pipeline stopped unexpectedly (exit "
                            + juce::String (exitCode) + ").";
        outcome.detail = tail.joinIntoString ("\n");
    }

    // Exit code 130 is the CLI's own "cancelled", and threadShouldExit() covers
    // the case where we killed it before it could say so. Deciding this here
    // rather than by pattern-matching the message keeps it out of the
    // translation surface.
    if (exitCode == 130 || threadShouldExit())
    {
        outcome.ok = false;
        outcome.cancelled = true;

        if (outcome.message.isEmpty() || ! outcomeRecorded)
            outcome.message = "Import cancelled.";
    }

    // Only NOW is the result published: run() is one statement from returning,
    // so onFinished can safely start another import.
    haveOutcome = true;
    triggerAsyncUpdate();
}

void SongImporter::consume (const juce::String& line)
{
    if (line.isEmpty())
        return;

    // Protocol lines are JSON objects. Everything else is log noise from the
    // child's stderr, kept only so a failure can show what happened.
    if (! line.startsWithChar ('{'))
    {
        tail.add (line);

        while (tail.size() > kTailLines)
            tail.remove (0);

        return;
    }

    const auto parsed = juce::JSON::parse (line);
    auto* obj = parsed.getDynamicObject();

    if (obj == nullptr || ! obj->hasProperty ("event"))
    {
        tail.add (line);
        return;
    }

    const auto event = obj->getProperty ("event").toString();

    // Each event type owns exactly one field. `progress` carries a message too,
    // but it is the raw stage name ("separate"), and `log` carries absolute
    // cache paths — letting either near the overlay replaces the one line the
    // user needs ("Separating vocals from the backing") with noise, several
    // times a second.
    if (event == "progress")
    {
        const juce::ScopedLock sl (lock);
        pending.percent = (double) obj->getProperty ("percent") / 100.0;
        havePendingProgress = true;
        triggerAsyncUpdate();
    }
    else if (event == "stage")
    {
        const juce::ScopedLock sl (lock);
        pending.stage = obj->getProperty ("name").toString();
        pending.message = describeStage (pending.stage);
        havePendingProgress = true;
        triggerAsyncUpdate();
    }
    else if (event == "log")
    {
        tail.add (obj->getProperty ("message").toString());

        while (tail.size() > kTailLines)
            tail.remove (0);
    }
    else if (event == "done")
    {
        // Recorded, NOT published. run() publishes once it is about to return,
        // so that onFinished cannot fire while this thread is still alive.
        const juce::ScopedLock sl (lock);
        outcome = {};
        outcome.ok = true;
        outcome.chartFile = juce::File (obj->getProperty ("chart").toString());
        outcome.songId = obj->getProperty ("songId").toString();
        outcome.notes = (int) obj->getProperty ("notes");
        outcome.warnings = (int) obj->getProperty ("warnings");
        outcome.message = "Imported " + outcome.songId + " - "
                            + juce::String (outcome.notes) + " notes";
        outcomeRecorded = true;
    }
    else if (event == "error")
    {
        const juce::ScopedLock sl (lock);
        outcome = {};
        outcome.ok = false;
        outcome.message = obj->getProperty ("message").toString();
        outcome.detail = obj->getProperty ("detail").toString();

        if (outcome.detail.isEmpty())
            outcome.detail = tail.joinIntoString ("\n");

        outcomeRecorded = true;
    }
}

//==============================================================================
void SongImporter::handleAsyncUpdate()
{
    Progress progressCopy;
    Result resultCopy;
    bool deliverProgress = false;
    bool deliverResult = false;

    {
        const juce::ScopedLock sl (lock);

        if (havePendingProgress)
        {
            progressCopy = pending;
            havePendingProgress = false;
            deliverProgress = true;
        }

        if (haveOutcome)
        {
            resultCopy = outcome;
            haveOutcome = false;
            deliverResult = true;
        }
    }

    // run() sets haveOutcome as its last act, so this returns immediately. It
    // exists so that onFinished can start another import without tripping the
    // "already running" check.
    if (deliverResult)
        waitForThreadToExit (2000);

    if (deliverProgress && onProgress != nullptr)
        onProgress (progressCopy);

    if (deliverResult && onFinished != nullptr)
        onFinished (resultCopy);
}

} // namespace pr
