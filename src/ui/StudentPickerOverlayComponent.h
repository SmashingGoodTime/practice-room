/*
  ==============================================================================

    StudentPickerOverlayComponent.h
    Practice Room — Mars College

    Who is at the microphone? Shown over the whole playing area when the app
    opens with no student chosen, and from "Switch student..." in the overflow
    menu afterwards.

    It is a full-area overlay rather than a dialog because a class of students
    shares one machine: the answer to this question decides which profile —
    instrument, range, tolerances, latency offsets, take history — every other
    control in the app reads and writes. That decision should be unmissable,
    not a small combo box tucked into a corner.

  ==============================================================================
*/

#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

#include "Theme.h"

namespace pr
{

class StudentPickerOverlayComponent final : public juce::Component
{
public:
    explicit StudentPickerOverlayComponent (Theme&);

    void paint (juce::Graphics&) override;
    void resized() override;

    /** Re-reads students/<name>.json from disk and rebuilds the list. */
    void refresh();

    /** Pre-selects `name` in the list, if present. */
    void select (const juce::String& name);

    /** The chosen name, or empty if nothing valid is selected/typed. */
    juce::String chosenName() const;

    void applyTheme();

    std::function<void (const juce::String& name)> onStudentChosen;
    std::function<void()> onSkip;

private:
    void start();

    Theme& theme;

    juce::Label titleLabel;
    juce::Label subtitleLabel;
    juce::ComboBox studentList;
    juce::TextButton newButton { "New student..." };
    juce::TextEditor newName;
    juce::TextButton startButton { "Start" };
    juce::TextButton skipButton { "Just look around" };

    bool enteringNewName = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StudentPickerOverlayComponent)
};

} // namespace pr
