#include "ExerciseSpeech.h"

namespace pr
{

namespace
{
    /** The command that speaks, per platform, or an empty array if none is
        installed. Resolved once by findBackend(). */
    struct Backend
    {
        juce::String name;          ///< shown in the UI
        juce::File   executable;    ///< empty == nothing usable here
    };

    juce::File findOnPath (const juce::String& exeName)
    {
        // JUCE has no which(2), and PATH is the only place any of these live.
        const auto path = juce::SystemStats::getEnvironmentVariable ("PATH", {});

       #if JUCE_WINDOWS
        const auto separator = ";";
       #else
        const auto separator = ":";
       #endif

        for (const auto& dir : juce::StringArray::fromTokens (path, separator, {}))
        {
            if (dir.isEmpty())
                continue;

            const auto candidate = juce::File (dir).getChildFile (exeName);

            if (candidate.existsAsFile())
                return candidate;
        }

        return {};
    }

    const Backend& findBackend()
    {
        // Function-local static: computed on first use, and the standard
        // guarantees the initialisation is thread safe even though this is only
        // ever touched from the message thread.
        static const Backend backend = []
        {
           #if JUCE_MAC
            // Shipped with every macOS since forever. No probe worth the name.
            if (auto exe = findOnPath ("say"); exe != juce::File())
                return Backend { "macOS say", exe };
           #elif JUCE_WINDOWS
            // PowerShell drives System.Speech, which is part of .NET Framework
            // and present on every supported Windows.
            for (const auto* name : { "powershell.exe", "pwsh.exe" })
                if (auto exe = findOnPath (name); exe != juce::File())
                    return Backend { "Windows System.Speech", exe };
           #else
            // speech-dispatcher is the standard Linux speech service and what
            // every desktop screen reader already talks to, so a person who has
            // configured a voice has configured THIS voice. espeak-ng is the
            // fallback for a machine that has the synthesiser but not the
            // daemon in front of it.
            if (auto exe = findOnPath ("spd-say"); exe != juce::File())
                return Backend { "speech-dispatcher", exe };

            for (const auto* name : { "espeak-ng", "espeak" })
                if (auto exe = findOnPath (name); exe != juce::File())
                    return Backend { juce::String (name), exe };
           #endif

            return Backend {};
        }();

        return backend;
    }
}

//==============================================================================
ExerciseSpeech::~ExerciseSpeech()
{
    stop();

    if (scratch != juce::File())
        scratch.deleteFile();
}

bool ExerciseSpeech::isAvailable()
{
    return findBackend().executable != juce::File();
}

juce::String ExerciseSpeech::describeBackend()
{
    const auto& backend = findBackend();

    if (backend.executable == juce::File())
    {
       #if JUCE_LINUX || JUCE_BSD
        return "No speech service found. Install speech-dispatcher "
               "(spd-say) or espeak-ng to have instructions read aloud.";
       #else
        return "No speech service found on this machine.";
       #endif
    }

    return backend.name;
}

//==============================================================================
juce::String ExerciseSpeech::toSpokenForm (const juce::String& text)
{
    auto spoken = text;

    // Dashes. An em dash is a beat of silence on the page; handed to a
    // synthesiser it is either mumbled or read as "dash". A comma is the same
    // pause and is what every voice already knows what to do with.
    spoken = spoken.replace (juce::String::fromUTF8 ("\xe2\x80\x94"), ",")     // em
                   .replace (juce::String::fromUTF8 ("\xe2\x80\x93"), ",");    // en

    // Patterns like "1-2-3-2-1" and "R L R R". Hyphens BETWEEN DIGITS are the
    // shape of the exercise and must be read as a sequence, not subtracted:
    // most voices say "one minus two" for "1-2". A space makes them separate
    // numbers, which is how a teacher counts them out.
    //
    // Hyphens elsewhere ("re-picked", "five-note") are ordinary word joins and
    // are left alone, because breaking those makes the prose worse.
    juce::String rebuilt;
    rebuilt.preallocateBytes ((size_t) spoken.getNumBytesAsUTF8() + 16);

    const auto chars = spoken.toUTF32();
    const auto length = spoken.length();

    for (int i = 0; i < length; ++i)
    {
        const auto c = chars[i];

        const bool digitRun = c == '-'
                                && i > 0 && i + 1 < length
                                && juce::CharacterFunctions::isDigit (chars[i - 1])
                                && juce::CharacterFunctions::isDigit (chars[i + 1]);

        rebuilt += digitRun ? juce::juce_wchar (' ') : c;
    }

    // Abbreviations the prose uses because they are short to read.
    spoken = rebuilt.replace ("b7th", "flat seventh")
                    .replace ("b3rd", "flat third")
                    .replace ("5th", "fifth")
                    .replace ("6th", "sixth")
                    .replace ("4th", "fourth")
                    .replace ("3rd", "third")
                    .replace ("bpm", "beats per minute");

    // The on-screen affordance is not part of the instruction.
    spoken = spoken.replace ("Click anywhere to close.", "");

    return spoken.trim();
}

//==============================================================================
bool ExerciseSpeech::speak (const juce::String& text)
{
    const auto& backend = findBackend();

    if (backend.executable == juce::File())
        return false;

    // Whatever is being said now is about the exercise you were looking at a
    // moment ago, and is not what you asked for.
    stop();

    const auto spoken = toSpokenForm (text);

    if (spoken.isEmpty())
        return false;

    juce::StringArray args;
    args.add (backend.executable.getFullPathName());

   #if JUCE_MAC
    args.add (spoken);
   #elif JUCE_WINDOWS
    // VIA A FILE, not the command line. Windows has no argv — JUCE joins the
    // StringArray back into one string and the process re-splits it — so the
    // instruction text would have to survive two layers of quoting, PowerShell's
    // included. Only the PATH goes on the command line this way.
    if (scratch != juce::File())
        scratch.deleteFile();

    scratch = juce::File::getSpecialLocation (juce::File::tempDirectory)
                  .getChildFile ("PracticeRoom-speak-"
                                   + juce::String (juce::Random::getSystemRandom().nextInt (1 << 30))
                                   + ".txt");

    if (! scratch.replaceWithText (spoken))
        return false;

    args.add ("-NoProfile");
    args.add ("-NonInteractive");
    args.add ("-Command");
    args.add ("Add-Type -AssemblyName System.Speech; "
              "$s = New-Object System.Speech.Synthesis.SpeechSynthesizer; "
              "$s.Speak([IO.File]::ReadAllText('"
                + scratch.getFullPathName().replace ("'", "''") + "'))");
   #else
    if (backend.name == "speech-dispatcher")
    {
        // -e cancels anything already speaking on the same connection.
        args.add ("-e");
        args.add ("--");
    }

    args.add (spoken);
   #endif

    process = std::make_unique<juce::ChildProcess>();

    if (! process->start (args, 0))          // 0: we want neither stdout nor stderr
    {
        process.reset();
        return false;
    }

    return true;
}

void ExerciseSpeech::stop()
{
    if (process == nullptr)
        return;

    if (process->isRunning())
        process->kill();

    process.reset();

   #if JUCE_LINUX || JUCE_BSD
    // spd-say hands the text to a DAEMON and exits, so killing the client stops
    // nothing — the sentence keeps playing to the end. -S is the documented way
    // to tell the daemon itself to shut up, and it costs one short-lived
    // process.
    const auto& backend = findBackend();

    if (backend.name == "speech-dispatcher")
    {
        juce::ChildProcess canceller;
        canceller.start (juce::StringArray { backend.executable.getFullPathName(), "-S" }, 0);
        canceller.waitForProcessToFinish (400);
    }
   #endif
}

bool ExerciseSpeech::isSpeaking() const
{
    return process != nullptr && process->isRunning();
}

} // namespace pr
