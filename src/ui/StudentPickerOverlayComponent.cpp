#include "StudentPickerOverlayComponent.h"

#include "../app/StudentProfile.h"

namespace pr
{

//==============================================================================
StudentPickerOverlayComponent::StudentPickerOverlayComponent (Theme& t)
    : theme (t)
{
    addAndMakeVisible (titleLabel);
    addAndMakeVisible (subtitleLabel);
    addAndMakeVisible (studentList);
    addAndMakeVisible (newButton);
    addChildComponent (newName);
    addAndMakeVisible (startButton);
    addChildComponent (skipButton);

    studentList.setTextWhenNothingSelected ("Choose your name...");
    studentList.onChange = [this]
    {
        // Picking from the list leaves the new-name editor; it is only shown
        // when asked for, so there is never a question about which of the two
        // fields the Start button will read.
        newName.setVisible (false);
        startButton.triggerClick();
    };

    newButton.onClick = [this]
    {
        enteringNewName = true;
        studentList.setSelectedId (0, juce::dontSendNotification);
        newName.clear();
        newName.setVisible (true);
        newName.grabKeyboardFocus();
        resized();
    };

    // Return in the editor is Start: typing your name and reaching for the
    // mouse are different gestures, and half the class will do each.
    newName.onReturnKey = [this] { start(); };

    startButton.onClick = [this] { start(); };
    skipButton.onClick  = [this] { if (onSkip != nullptr) onSkip(); };

    applyTheme();
}

void StudentPickerOverlayComponent::applyTheme()
{
    const auto& t = theme.get();

    titleLabel.setColour     (juce::Label::textColourId, t.text);
    subtitleLabel.setColour  (juce::Label::textColourId, t.textDim);
    studentList.setColour    (juce::ComboBox::backgroundColourId, t.panel);
    studentList.setColour    (juce::ComboBox::textColourId, t.text);
    studentList.setColour    (juce::ComboBox::outlineColourId, t.gridLine);
    newName.setColour        (juce::TextEditor::backgroundColourId, t.panel);
    newName.setColour        (juce::TextEditor::textColourId, t.text);
    newName.setColour        (juce::TextEditor::outlineColourId, t.gridLine);

    for (auto* button : { &newButton, &startButton, &skipButton })
    {
        button->setColour (juce::TextButton::buttonColourId, t.panel);
        button->setColour (juce::TextButton::textColourOffId, t.text);
    }

    repaint();
}

void StudentPickerOverlayComponent::refresh()
{
    const auto names = StudentProfiles::listNames();

    studentList.clear (juce::dontSendNotification);

    for (int i = 0; i < names.size(); ++i)
        studentList.addItem (names[i], i + 1);
}

void StudentPickerOverlayComponent::select (const juce::String& name)
{
    if (name.isEmpty())
        return;

    const auto names = StudentProfiles::listNames();

    for (int i = 0; i < names.size(); ++i)
    {
        if (names[i].equalsIgnoreCase (name))
        {
            studentList.setSelectedItemIndex (i, juce::dontSendNotification);
            return;
        }
    }
}

juce::String StudentPickerOverlayComponent::chosenName() const
{
    // The typed name wins only while the editor is the active path.
    if (enteringNewName)
    {
        const auto typed = newName.getText().trim();

        return typed.isNotEmpty() && StudentProfiles::isValidName (typed)
                 ? typed
                 : juce::String();
    }

    return studentList.getText();
}

void StudentPickerOverlayComponent::start()
{
    const auto name = chosenName();

    if (name.isEmpty() || onStudentChosen == nullptr)
        return;

    onStudentChosen (name);
}

//==============================================================================
void StudentPickerOverlayComponent::paint (juce::Graphics& g)
{
    g.fillAll (theme.get().background.withAlpha (0.96f));
}

void StudentPickerOverlayComponent::resized()
{
    auto area = getLocalBounds();
    area.reduce (60, 0);

    constexpr int kRow       = 34;
    constexpr int kGap       = 10;
    constexpr int kHalfWidth = 380;

    // Centre a column of controls. Fixed width rather than stretching: a form
    // that grows with its window reads as empty, not as spacious.
    auto column = juce::Rectangle<int> (kHalfWidth, 0,
                                        getWidth() - 2 * kHalfWidth, getHeight())
                      .withSizeKeepingCentre (juce::jmin (420, getWidth() - 80), getHeight());

    titleLabel.setFont (juce::Font (juce::FontOptions (30.0f)));
    titleLabel.setJustificationType (juce::Justification::centred);
    titleLabel.setBounds (column.removeFromTop (48));

    column.removeFromTop (6);

    subtitleLabel.setMinimumHorizontalScale (1.0f);
    subtitleLabel.setJustificationType (juce::Justification::centred);
    subtitleLabel.setBounds (column.removeFromTop (26));

    column.removeFromTop (22);

    studentList.setVisible (! enteringNewName);
    newButton.setVisible  (! enteringNewName);

    if (enteringNewName)
    {
        newName.setBounds (column.removeFromTop (kRow + 4));
        column.removeFromTop (kGap);
    }
    else
    {
        studentList.setBounds (column.removeFromTop (kRow));
        column.removeFromTop (kGap);
        newButton.setBounds (column.removeFromTop (28).withSizeKeepingCentre (
                                 juce::jmin (200, column.getWidth()), 28));
    }

    column.removeFromTop (26);

    startButton.setBounds (column.removeFromTop (38).withSizeKeepingCentre (
                               juce::jmin (220, column.getWidth()), 38));

    column.removeFromTop (8);

    if (onSkip != nullptr)
        skipButton.setBounds (column.removeFromTop (24).withSizeKeepingCentre (
                                  juce::jmin (180, column.getWidth()), 24));
}

} // namespace pr
