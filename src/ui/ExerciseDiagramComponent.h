/*
    ==========================================================================

    ExerciseDiagramComponent.h — draws an ExerciseDiagram.

    Split from ExerciseDiagram (which is pure and console-testable) for the same
    reason ExerciseLibrary is split from the highway: deciding WHAT the shape is
    and deciding how many pixels it gets are different jobs, and only one of them
    needs a window to test.

    THE STRIP IS ALWAYS THERE; THE POSITION PICTURE IS NOT. Every instrument
    gets the sequence strip along the bottom — "what do I play, in what order,
    for how long" is the same question everywhere. Above it goes the picture
    that is specific to the instrument: a fretboard, a keyboard, a pitch
    contour, or nothing at all for a rudiment, where the sticking IS the whole
    answer.

    Colours come from the Theme like everything else, and the diagram borrows
    the SAME meanings the highway uses: targetBarActive for a note you play,
    gridLine for the instrument's own structure, textDim for labels. A diagram
    in its own palette would be a second visual language to learn.

    ==========================================================================
*/

#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "../exercise/ExerciseDiagram.h"
#include "Theme.h"

namespace pr
{

//==============================================================================
class ExerciseDiagramComponent final : public juce::Component
{
public:
    explicit ExerciseDiagramComponent (Theme&);

    void setDiagram (ExerciseDiagram);
    const ExerciseDiagram& getDiagram() const noexcept { return diagram; }

    /** Height this diagram wants at `width`. Zero when there is nothing to
        draw, so the caller can leave the space out entirely rather than
        reserving a blank box. */
    int preferredHeight (int width) const;

    void paint (juce::Graphics&) override;

private:
    void paintFretboard (juce::Graphics&, juce::Rectangle<float>);
    void paintKeyboard  (juce::Graphics&, juce::Rectangle<float>);
    void paintContour   (juce::Graphics&, juce::Rectangle<float>);
    void paintStrip     (juce::Graphics&, juce::Rectangle<float>);

    /** Height of the position picture alone, above the strip. */
    int pictureHeight() const;

    Theme& theme;
    ExerciseDiagram diagram;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ExerciseDiagramComponent)
};

} // namespace pr
