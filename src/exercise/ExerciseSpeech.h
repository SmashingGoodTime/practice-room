/*
    ==========================================================================

    ExerciseSpeech.h — the exercise instructions, read aloud.

    WHY THIS EXISTS
    ---------------
    The instructions arrive at the worst possible moment. You have just picked
    an exercise, the count-in is about to start, and your hands are on the
    instrument — which is exactly when you cannot also be reading a paragraph.
    A drummer holding sticks cannot scroll, and a guitarist looking at the neck
    is not looking at the screen at all. Hearing "fingers one to four, one per
    fret, keep them down" while you get your hand into position is the same
    instruction delivered at a moment you can act on it.

    WHY THE OPERATING SYSTEM'S VOICE, AND NOT A BUNDLED ONE
    -------------------------------------------------------
    Piper, Coqui and friends are better voices, and every one of them costs a
    new dependency in the shipped binary plus a 20-60 MB model file plus an
    entry in THIRD-PARTY.md — for a feature that reads four sentences. The
    machine already has a speech synthesiser that the person has already chosen
    and already tuned to a rate they can follow, and using it costs nothing and
    ships nothing.

    The trade is that it might not be there. So this class is honest about that:
    isAvailable() is false, the button does not appear, and nothing anywhere
    behaves as though speech were required. Nothing in the app is speech-only —
    the words are on screen and, since the diagram landed, mostly in a picture
    too.

    HOW THE TEXT REACHES THE SYNTHESISER
    ------------------------------------
    Through argv on POSIX, and through a temp FILE on Windows. Never through a
    shell. The text is authored in ExerciseLibrary and is not attacker-supplied,
    but "the input is trusted" is exactly the assumption that stops being true
    the first time somebody makes the instructions editable, and a quoting bug
    in a command line is not a thing to leave lying around for that day.

    THREADING: message thread only. speak() returns as soon as the process is
    launched; the synthesiser does the talking on its own time.

    ==========================================================================
*/

#pragma once

#include <juce_core/juce_core.h>

#include <memory>

namespace pr
{

//==============================================================================
class ExerciseSpeech
{
public:
    ExerciseSpeech() = default;
    ~ExerciseSpeech();

    /** True when this machine has a speech service we know how to drive.

        Probed ONCE and cached: the answer cannot change while the app is
        running, and the probe costs a filesystem walk that has no business
        happening every time a call-out opens. */
    static bool isAvailable();

    /** What is doing the talking, or why nothing is — for the UI to show
        rather than leaving a missing button unexplained. */
    static juce::String describeBackend();

    /** Say `text`, cancelling anything already being said.

        Cancelling rather than queueing: the instructions for the exercise you
        just chose are the ones you want, and hearing the previous exercise's
        finish first is worse than useless. No-op when isAvailable() is false.

        Returns false if the process could not be launched. */
    bool speak (const juce::String& text);

    /** Stop talking now. Safe to call when nothing is. */
    void stop();

    /** True while a speech process this object launched is still running. */
    bool isSpeaking() const;

    /** Strips the text down to something worth hearing.

        Prose written to be READ carries things that are noise out loud: an em
        dash is a pause on the page and a mumbled word in a synthesiser, and
        "1-2-3-2-1" is read as a subtraction. Public and pure so it can be
        tested without a speech service anywhere near it. */
    static juce::String toSpokenForm (const juce::String& text);

private:
    std::unique_ptr<juce::ChildProcess> process;

    /** Only on Windows, where the text goes via a file. Deleted on the next
        speak() and in the destructor. */
    juce::File scratch;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ExerciseSpeech)
};

} // namespace pr
