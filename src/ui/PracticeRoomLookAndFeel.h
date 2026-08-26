/*
    ==========================================================================

    PracticeRoomLookAndFeel.h — the toolbar, drawn from the theme.

    WHY THIS EXISTS
    ---------------
    Everything below the toolbar was themed to the pixel and everything above it
    was stock juce::LookAndFeel_V4 with a handful of colour IDs poked at it. The
    result read as two programs in one window: a considered dark instrument with
    a grey utility bar bolted to the top. Gradients that no other surface has,
    a focus ring in JUCE's blue rather than the app's, a ComboBox arrow drawn in
    a weight nothing else uses, and — worst — popup menus, which is where the
    entire exercise library lives, in a colour scheme the app does not own.

    So: one LookAndFeel, driven by ThemeValues, applied at the top of the editor
    so every child and every CallOutBox inherits it.

    IT HOLDS NO COLOURS OF ITS OWN. Every colour is derived at paint time from
    the palette that is already there — `panel` for fills, `gridLine` for
    borders, `text`/`textDim` for type, `targetBarActive` as the accent. That is
    what makes a new preset get a matching toolbar for nothing: Neon's buttons
    are neon, Sheet Music's are ink on paper, and neither needed a single extra
    key in seven preset builders. The one thing it reads directly is the type
    and spacing scale (ThemeValues::uiFontPx and friends).

    NOTHING HERE BRANCHES ON WHICH PRESET IS LOADED. A LookAndFeel that special
    cases "if Sheet Music" is a second theme system competing with the first.
    Where a light background needs different treatment from a dark one, ask the
    COLOUR (readableOn, getPerceivedBrightness), never the name.

    THREADING: message thread only, like Theme itself. Reads theme.get() on
    every paint so a hot-reloaded theme.json restyles the chrome on the next
    frame with no extra wiring.

    ==========================================================================
*/

#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "Theme.h"

namespace pr
{

//==============================================================================
class PracticeRoomLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    explicit PracticeRoomLookAndFeel (const Theme&);
    ~PracticeRoomLookAndFeel() override = default;

    /** Re-pushes the palette into the JUCE colour IDs that are read outside of
        any draw call — scrollbars, text-editor carets, the menu's own
        background id. Call after the theme reloads. */
    void refreshColours();

    //== Type =================================================================
    juce::Font getTextButtonFont (juce::TextButton&, int buttonHeight) override;
    juce::Font getLabelFont (juce::Label&) override;
    juce::Font getComboBoxFont (juce::ComboBox&) override;
    juce::Font getPopupMenuFont() override;

    //== Buttons ==============================================================
    void drawButtonBackground (juce::Graphics&, juce::Button&,
                               const juce::Colour& backgroundColour,
                               bool shouldDrawButtonAsHighlighted,
                               bool shouldDrawButtonAsDown) override;

    void drawButtonText (juce::Graphics&, juce::TextButton&,
                         bool shouldDrawButtonAsHighlighted,
                         bool shouldDrawButtonAsDown) override;

    void drawToggleButton (juce::Graphics&, juce::ToggleButton&,
                           bool shouldDrawButtonAsHighlighted,
                           bool shouldDrawButtonAsDown) override;

    //== Combo boxes ==========================================================
    void drawComboBox (juce::Graphics&, int width, int height, bool isButtonDown,
                       int buttonX, int buttonY, int buttonW, int buttonH,
                       juce::ComboBox&) override;

    void positionComboBoxText (juce::ComboBox&, juce::Label&) override;

    //== Sliders ==============================================================
    void drawLinearSlider (juce::Graphics&, int x, int y, int width, int height,
                           float sliderPos, float minSliderPos, float maxSliderPos,
                           juce::Slider::SliderStyle, juce::Slider&) override;

    int getSliderThumbRadius (juce::Slider&) override;

    //== Popup menus ==========================================================
    void drawPopupMenuBackground (juce::Graphics&, int width, int height) override;

    void drawPopupMenuItem (juce::Graphics&, const juce::Rectangle<int>& area,
                            bool isSeparator, bool isActive, bool isHighlighted,
                            bool isTicked, bool hasSubMenu,
                            const juce::String& text,
                            const juce::String& shortcutKeyText,
                            const juce::Drawable* icon,
                            const juce::Colour* textColour) override;

    void drawPopupMenuSectionHeader (juce::Graphics&, const juce::Rectangle<int>&,
                                     const juce::String&) override;

    void getIdealPopupMenuItemSize (const juce::String& text, bool isSeparator,
                                    int standardMenuItemHeight,
                                    int& idealWidth, int& idealHeight) override;

    //== Call-outs ============================================================
    void drawCallOutBoxBackground (juce::CallOutBox&, juce::Graphics&,
                                   const juce::Path&, juce::Image&) override;

private:
    /** Fill of a control at rest — `panel`, nudged towards the text colour so a
        button is visible against a panel-coloured toolbar it sits ON. */
    juce::Colour controlFill (bool isOver, bool isDown, bool isOn) const;

    /** The fill a TextButton is ACTUALLY painted with.

        Shared by drawButtonBackground and drawButtonText so the two cannot
        disagree about what the text has to read against. They can: a caller
        that sets buttonOnColourId to something of its own (Loop does, to the
        loop region's colour) gets that fill, while text derived from the accent
        instead would be picking its contrast against a colour that is not on
        screen. They coincide in Midnight by luck — loopRegion and
        targetBarActive are the same blue — and diverge in any theme that
        separates them. */
    juce::Colour buttonFill (juce::Button&, bool isOver, bool isDown) const;

    /** The accent. One colour, the same one the active note bar uses, because
        "this is the thing that is on" should look the same everywhere. */
    juce::Colour accent() const;

    const Theme& theme;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PracticeRoomLookAndFeel)
};

} // namespace pr
