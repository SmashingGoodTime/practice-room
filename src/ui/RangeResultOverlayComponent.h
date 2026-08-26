/*
    ==========================================================================

    RangeResultOverlayComponent.h — what the range finder found.

    The finder used to end in a footer line: "Range saved: F1 to D3. Exercises
    will now fit it." Twelve seconds of the most personal measurement the app
    makes, reported in the same strip that shows the clarity number, in a font
    the singer is not looking at, gone the moment the next frame overwrote it.

    So this is the range finder's REVIEW SCREEN, and it is deliberately built
    the same way ReviewOverlayComponent is: a full-area layer over the playing
    area, painted rather than assembled out of child components, dismissed with
    one button.

    WHAT IT SAYS, IN THE ORDER IT SAYS IT
    -------------------------------------
      1. The two notes, big. This is the measurement; everything else is
         interpretation of it.
      2. The voice type the range most resembles, with the neighbour it sits
         next to — see VoiceType.h for why the answer is framed as a
         resemblance and not as a verdict.
      3. A chart of all six types on one pitch axis with the measured span laid
         across them. This is the part that actually teaches: "soprano" is a
         word, but a gold band sitting over the top half of the mezzo row and
         the bottom half of the soprano row is a picture of where the voice is.
      4. What it CHANGED — every warm-up from here on is transposed to fit —
         because a measurement that quietly alters the app's behaviour and does
         not say so is a measurement the singer will not trust later.

    ==========================================================================
*/

#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

#include "Theme.h"
#include "../app/VoiceType.h"

namespace pr
{

class RangeResultOverlayComponent final : public juce::Component
{
public:
    explicit RangeResultOverlayComponent (Theme&);

    void paint (juce::Graphics&) override;
    void resized() override;

    /** Shows the result of a completed measurement. `studentName` may be empty,
        in which case the screen simply says "your". */
    void show (int lowMidi, int highMidi, const juce::String& studentName);

    void applyTheme();

    std::function<void()> onClose;
    std::function<void()> onMeasureAgain;

private:
    void paintHeadline (juce::Graphics&, juce::Rectangle<int>);
    void paintVoiceType (juce::Graphics&, juce::Rectangle<int>);
    void paintChart (juce::Graphics&, juce::Rectangle<int>);
    void paintNotes (juce::Graphics&, juce::Rectangle<int>);

    /** Lowest and highest MIDI the chart's axis covers: the whole table, widened
        if the singer went outside it. A measured note off the end of the axis
        would be the one thing the picture must never do. */
    void axisRange (int& lowest, int& highest) const;

    Theme& theme;

    int lowMidi  = 0;
    int highMidi = 0;
    juce::String studentName;
    VoiceTypes::Match match;

    juce::TextButton closeButton { "Done" };
    juce::TextButton againButton { "Measure again" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RangeResultOverlayComponent)
};

} // namespace pr
