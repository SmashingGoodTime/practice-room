#include "PracticeRoomLookAndFeel.h"

namespace pr
{

namespace
{
    /** Nudge `c` towards `towards` by `amount`. Used for hover and for lifting a
        control off the panel it sits on, in whichever direction that panel's own
        brightness makes visible — which is why it takes a target rather than
        calling brighter(): brighter() on Sheet Music's cream panel runs out of
        headroom and the hover state simply stops existing. */
    juce::Colour nudge (juce::Colour c, juce::Colour towards, float amount) noexcept
    {
        return c.interpolatedWith (towards, juce::jlimit (0.0f, 1.0f, amount));
    }
}

//==============================================================================
PracticeRoomLookAndFeel::PracticeRoomLookAndFeel (const Theme& t)
    : theme (t)
{
    refreshColours();
}

void PracticeRoomLookAndFeel::refreshColours()
{
    const auto& v = theme.get();

    // Only the ids that are read OUTSIDE a draw call this class overrides.
    // Anything drawn by a method below takes its colour there instead, so the
    // two cannot disagree.
    setColour (juce::PopupMenu::backgroundColourId,        v.panel);
    setColour (juce::PopupMenu::textColourId,              v.text);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, accent());
    setColour (juce::PopupMenu::highlightedTextColourId,   readableOn (accent()));
    setColour (juce::PopupMenu::headerTextColourId,        v.textDim);

    setColour (juce::TextEditor::backgroundColourId,       v.background);
    setColour (juce::TextEditor::textColourId,             v.text);
    setColour (juce::TextEditor::outlineColourId,          v.gridLine);
    setColour (juce::TextEditor::focusedOutlineColourId,   accent());
    setColour (juce::TextEditor::highlightColourId,        accent().withAlpha (0.35f));
    setColour (juce::TextEditor::highlightedTextColourId,  v.text);
    setColour (juce::CaretComponent::caretColourId,        accent());

    setColour (juce::Label::textColourId,                  v.text);
    setColour (juce::ScrollBar::thumbColourId,             v.textDim);
    setColour (juce::ScrollBar::trackColourId,             v.gridLine);

    setColour (juce::Slider::textBoxTextColourId,          v.text);
    setColour (juce::Slider::textBoxBackgroundColourId,    juce::Colours::transparentBlack);
    setColour (juce::Slider::textBoxOutlineColourId,       juce::Colours::transparentBlack);

    setColour (juce::TooltipWindow::backgroundColourId,    v.panel);
    setColour (juce::TooltipWindow::textColourId,          v.text);
    setColour (juce::TooltipWindow::outlineColourId,       v.gridLine);
}

//==============================================================================
juce::Colour PracticeRoomLookAndFeel::accent() const
{
    return theme.get().targetBarActive;
}

juce::Colour PracticeRoomLookAndFeel::controlFill (bool isOver, bool isDown, bool isOn) const
{
    const auto& v = theme.get();

    if (isOn || isDown)
        return isDown ? accent().darker (0.15f) : accent();

    // A button sits ON the panel, so `panel` alone would make it invisible. Lift
    // it towards the text colour — up on a dark theme, down on a light one,
    // without anything here having to know which it is looking at.
    const auto rest = nudge (v.panel, v.text, 0.14f);

    return isOver ? nudge (rest, v.text, 0.11f) : rest;
}

//==============================================================================
juce::Font PracticeRoomLookAndFeel::getTextButtonFont (juce::TextButton&, int)
{
    return juce::Font { juce::FontOptions (theme.get().uiFontPx) };
}

juce::Font PracticeRoomLookAndFeel::getLabelFont (juce::Label& label)
{
    // A label that has been given an explicit font keeps it — the footer and the
    // title set their own, and the range prompt is deliberately larger.
    if (label.getProperties().contains ("prFontPx"))
        return juce::Font { juce::FontOptions ((float) label.getProperties()["prFontPx"]) };

    return juce::Font { juce::FontOptions (theme.get().uiFontPx) };
}

juce::Font PracticeRoomLookAndFeel::getComboBoxFont (juce::ComboBox&)
{
    return juce::Font { juce::FontOptions (theme.get().uiFontPx) };
}

juce::Font PracticeRoomLookAndFeel::getPopupMenuFont()
{
    return juce::Font { juce::FontOptions (theme.get().uiFontPx) };
}

//==============================================================================
juce::Colour PracticeRoomLookAndFeel::buttonFill (juce::Button& button,
                                                  bool isOver, bool isDown) const
{
    const auto& v = theme.get();
    const bool isOn = button.getToggleState();

    // Re-derived from the colour ids rather than taken from the parameter, so
    // drawButtonText can call this too — it is handed no backgroundColour, and
    // guessing one there is exactly how the two got out of step.
    const auto declared = button.findColour (isOn ? juce::TextButton::buttonOnColourId
                                                  : juce::TextButton::buttonColourId);

    // A caller that set the colour to something OTHER than the panel meant it —
    // the Record button's red and the Loop button's on-state are colour
    // decisions made where the semantics are. Respect those, and only synthesise
    // a fill when the colour it was handed is the panel default.
    if (declared.withAlpha (1.0f).getARGB() != v.panel.withAlpha (1.0f).getARGB())
        return isDown ? declared.darker (0.15f)
                      : isOver ? declared.brighter (0.10f)
                               : declared;

    return controlFill (isOver, isDown, isOn);
}

void PracticeRoomLookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& button,
                                                    const juce::Colour& backgroundColour,
                                                    bool isOver, bool isDown)
{
    juce::ignoreUnused (backgroundColour);   // see buttonFill

    const auto& v = theme.get();
    const auto bounds = button.getLocalBounds().toFloat().reduced (0.5f);
    const auto radius = v.uiCornerRadiusPx;

    const bool isOn = button.getToggleState();

    auto fill = buttonFill (button, isOver, isDown);

    if (! button.isEnabled())
        fill = fill.withMultipliedAlpha (0.45f);

    g.setColour (fill);
    g.fillRoundedRectangle (bounds, radius);

    // FLAT, WITH ONE HAIRLINE. No gradient and no drop shadow: the highway below
    // is entirely flat, and a toolbar with depth over a view without it is the
    // exact mismatch this class exists to remove.
    if (v.uiBorderPx > 0.0f)
    {
        g.setColour ((isOn || isDown) ? accent().darker (0.35f)
                                      : nudge (v.gridLine, v.text, isOver ? 0.35f : 0.16f));
        g.drawRoundedRectangle (bounds, radius, v.uiBorderPx);
    }

    // Keyboard focus, in the app's accent rather than JUCE's blue.
    if (button.hasKeyboardFocus (false))
    {
        g.setColour (accent().withAlpha (0.75f));
        g.drawRoundedRectangle (bounds.reduced (1.5f), juce::jmax (0.0f, radius - 1.5f), 1.4f);
    }
}

void PracticeRoomLookAndFeel::drawButtonText (juce::Graphics& g, juce::TextButton& button,
                                              bool isOver, bool isDown)
{
    const auto& v = theme.get();
    const bool on = button.getToggleState();

    // The text has to read against the fill that was ACTUALLY drawn — which on
    // an on or pressed button is a filled accent, not the panel the off-state
    // colour was chosen against.
    auto colour = button.findColour (on ? juce::TextButton::textColourOnId
                                        : juce::TextButton::textColourOffId);

    if (on || isDown)
        colour = readableOn (buttonFill (button, isOver, isDown));

    g.setColour (colour.withMultipliedAlpha (button.isEnabled() ? 1.0f : 0.5f));
    g.setFont (juce::Font { juce::FontOptions (v.uiFontPx) });

    // Room for the border on both sides, and never less than 2 px so a 30 px
    // transport button still has somewhere to put "|<".
    const auto inset = juce::jmax (2, v.uiSpacingPx / 2);

    g.drawFittedText (button.getButtonText(),
                      button.getLocalBounds().reduced (inset, 0),
                      juce::Justification::centred, 1, 1.0f);
}

void PracticeRoomLookAndFeel::drawToggleButton (juce::Graphics& g, juce::ToggleButton& button,
                                                bool isOver, bool isDown)
{
    // A tick box has no pressed state distinct from its on state: the click
    // toggles, and the toggle IS the feedback.
    juce::ignoreUnused (isDown);

    const auto& v = theme.get();
    const bool on = button.getToggleState();

    const auto bounds = button.getLocalBounds().toFloat();
    const auto boxSize = juce::jmin (bounds.getHeight() - 4.0f, v.uiFontPx + 3.0f);

    auto box = juce::Rectangle<float> (bounds.getX() + 1.0f,
                                       bounds.getCentreY() - boxSize * 0.5f,
                                       boxSize, boxSize);

    const auto radius = juce::jmin (v.uiCornerRadiusPx, boxSize * 0.3f);

    g.setColour (on ? accent() : nudge (v.panel, v.text, isOver ? 0.16f : 0.07f));
    g.fillRoundedRectangle (box, radius);

    g.setColour (on ? accent().darker (0.35f) : nudge (v.gridLine, v.text, isOver ? 0.25f : 0.0f));
    g.drawRoundedRectangle (box.reduced (0.5f), radius, v.uiBorderPx);

    if (on)
    {
        // A drawn tick rather than getTickShape(): the V4 shape is sized for a
        // much larger box and comes out as a blob at 17 px.
        const auto t = box.reduced (boxSize * 0.28f);
        juce::Path tick;
        tick.startNewSubPath (t.getX(), t.getCentreY() + t.getHeight() * 0.05f);
        tick.lineTo (t.getCentreX() - t.getWidth() * 0.10f, t.getBottom());
        tick.lineTo (t.getRight(), t.getY());

        g.setColour (readableOn (accent()));
        g.strokePath (tick, juce::PathStrokeType (juce::jmax (1.6f, boxSize * 0.14f),
                                                  juce::PathStrokeType::curved,
                                                  juce::PathStrokeType::rounded));
    }

    g.setColour (button.findColour (juce::ToggleButton::textColourId)
                       .withMultipliedAlpha (button.isEnabled() ? 1.0f : 0.5f));
    g.setFont (juce::Font { juce::FontOptions (v.uiFontPx) });

    g.drawFittedText (button.getButtonText(),
                      button.getLocalBounds()
                            .withTrimmedLeft (juce::roundToInt (boxSize) + v.uiSpacingPx / 2 + 2),
                      juce::Justification::centredLeft, 1, 1.0f);

    if (button.hasKeyboardFocus (false))
    {
        g.setColour (accent().withAlpha (0.75f));
        g.drawRoundedRectangle (box.expanded (2.0f), radius + 2.0f, 1.4f);
    }
}

//==============================================================================
void PracticeRoomLookAndFeel::drawComboBox (juce::Graphics& g, int width, int height,
                                            bool isButtonDown, int, int, int, int,
                                            juce::ComboBox& box)
{
    const auto& v = theme.get();
    const auto bounds = juce::Rectangle<float> (0.0f, 0.0f, (float) width, (float) height)
                            .reduced (0.5f);

    const bool isOver = box.isMouseOver (true);

    g.setColour (controlFill (isOver, isButtonDown, false));
    g.fillRoundedRectangle (bounds, v.uiCornerRadiusPx);

    g.setColour (box.hasKeyboardFocus (false)
                   ? accent()
                   : nudge (v.gridLine, v.text, isOver ? 0.20f : 0.0f));
    g.drawRoundedRectangle (bounds, v.uiCornerRadiusPx, v.uiBorderPx);

    // A chevron in the same weight as everything else, not V4's filled triangle.
    const auto cx = (float) width - (float) v.uiSpacingPx - 3.0f;
    const auto cy = (float) height * 0.5f;
    const auto w  = juce::jmin (5.0f, (float) height * 0.16f);

    juce::Path chevron;
    chevron.startNewSubPath (cx - w, cy - w * 0.5f);
    chevron.lineTo (cx,     cy + w * 0.55f);
    chevron.lineTo (cx + w, cy - w * 0.5f);

    g.setColour (v.textDim.withMultipliedAlpha (box.isEnabled() ? 1.0f : 0.5f));
    g.strokePath (chevron, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved,
                                                 juce::PathStrokeType::rounded));
}

void PracticeRoomLookAndFeel::positionComboBoxText (juce::ComboBox& box, juce::Label& label)
{
    const auto& v = theme.get();

    // Leave the chevron its own room rather than V4's fixed 30 px, which at this
    // type size leaves a visible gap on an 86 px selector.
    label.setBounds (v.uiSpacingPx, 1,
                     box.getWidth() - v.uiSpacingPx * 2 - 10,
                     box.getHeight() - 2);

    label.setFont (getComboBoxFont (box));
}

//==============================================================================
int PracticeRoomLookAndFeel::getSliderThumbRadius (juce::Slider&)
{
    return juce::roundToInt (theme.get().uiFontPx * 0.55f);
}

void PracticeRoomLookAndFeel::drawLinearSlider (juce::Graphics& g, int x, int y,
                                                int width, int height,
                                                float sliderPos, float, float,
                                                juce::Slider::SliderStyle style,
                                                juce::Slider& slider)
{
    if (style != juce::Slider::LinearHorizontal)
    {
        LookAndFeel_V4::drawLinearSlider (g, x, y, width, height, sliderPos,
                                          0.0f, 0.0f, style, slider);
        return;
    }

    const auto& v = theme.get();

    const auto cy        = (float) y + (float) height * 0.5f;
    const auto trackH    = juce::jmax (3.0f, v.uiFontPx * 0.28f);
    const auto thumbR    = (float) getSliderThumbRadius (slider);

    const juce::Rectangle<float> track ((float) x, cy - trackH * 0.5f,
                                        (float) width, trackH);

    g.setColour (nudge (v.panel, v.text, 0.06f));
    g.fillRoundedRectangle (track, trackH * 0.5f);

    // The filled part reads the level at a glance without touching the readout.
    auto filled = track.withRight (juce::jlimit (track.getX(), track.getRight(), sliderPos));
    g.setColour (accent().withMultipliedAlpha (slider.isEnabled() ? 0.85f : 0.4f));
    g.fillRoundedRectangle (filled, trackH * 0.5f);

    const juce::Point<float> thumb (juce::jlimit (track.getX() + thumbR,
                                                  track.getRight() - thumbR, sliderPos), cy);

    g.setColour (slider.isEnabled() ? v.text : v.textDim);
    g.fillEllipse (juce::Rectangle<float> (thumbR * 2.0f, thumbR * 2.0f).withCentre (thumb));

    g.setColour (v.background.withAlpha (0.55f));
    g.drawEllipse (juce::Rectangle<float> (thumbR * 2.0f, thumbR * 2.0f).withCentre (thumb), 1.0f);
}

//==============================================================================
void PracticeRoomLookAndFeel::drawPopupMenuBackground (juce::Graphics& g, int width, int height)
{
    const auto& v = theme.get();
    const auto bounds = juce::Rectangle<float> (0.0f, 0.0f, (float) width, (float) height);

    // Menus are where the exercise library lives, so this is a primary surface,
    // not a system pop-up. `panel` over `background` gives it the same footing
    // as the toolbar it drops out of.
    g.setColour (v.panel);
    g.fillRoundedRectangle (bounds.reduced (0.5f), v.uiCornerRadiusPx);

    g.setColour (nudge (v.gridLine, v.text, 0.15f));
    g.drawRoundedRectangle (bounds.reduced (0.5f), v.uiCornerRadiusPx, v.uiBorderPx);
}

void PracticeRoomLookAndFeel::drawPopupMenuItem (juce::Graphics& g,
                                                 const juce::Rectangle<int>& area,
                                                 bool isSeparator, bool isActive,
                                                 bool isHighlighted, bool isTicked,
                                                 bool hasSubMenu,
                                                 const juce::String& text,
                                                 const juce::String& shortcutKeyText,
                                                 const juce::Drawable* icon,
                                                 const juce::Colour* textColour)
{
    juce::ignoreUnused (icon);

    const auto& v = theme.get();
    const auto pad = v.uiSpacingPx;

    if (isSeparator)
    {
        auto line = area.toFloat().reduced ((float) pad, 0.0f)
                        .withHeight (1.0f)
                        .withY ((float) area.getCentreY());
        g.setColour (v.gridLine);
        g.fillRect (line);
        return;
    }

    auto row = area.reduced (2, 1);

    if (isHighlighted && isActive)
    {
        g.setColour (accent());
        g.fillRoundedRectangle (row.toFloat(), v.uiCornerRadiusPx - 1.0f);
    }

    auto colour = textColour != nullptr ? *textColour : v.text;

    if (isHighlighted && isActive)
        colour = readableOn (accent());

    if (! isActive)
        colour = colour.withMultipliedAlpha (0.45f);

    g.setColour (colour);
    g.setFont (juce::Font { juce::FontOptions (v.uiFontPx) });

    // The tick gutter is reserved on EVERY row, ticked or not, so the exercise
    // names in a menu do not shuffle left and right as the selection moves.
    const auto tickWidth = juce::roundToInt (v.uiFontPx * 1.2f);
    auto textArea = row.withTrimmedLeft (pad + tickWidth).withTrimmedRight (pad);

    if (isTicked)
    {
        const auto box = row.withWidth (tickWidth).withTrimmedLeft (pad / 2)
                            .toFloat().reduced (0.0f, row.getHeight() * 0.28f);

        juce::Path tick;
        tick.startNewSubPath (box.getX(), box.getCentreY() + box.getHeight() * 0.05f);
        tick.lineTo (box.getCentreX() - box.getWidth() * 0.10f, box.getBottom());
        tick.lineTo (box.getRight(), box.getY());

        g.strokePath (tick, juce::PathStrokeType (1.8f, juce::PathStrokeType::curved,
                                                  juce::PathStrokeType::rounded));
    }

    if (hasSubMenu)
    {
        const auto h  = (float) row.getHeight();
        const auto cx = (float) row.getRight() - (float) pad;
        const auto cy = (float) row.getCentreY();
        const auto w  = juce::jmin (4.0f, h * 0.16f);

        juce::Path chevron;
        chevron.startNewSubPath (cx - w * 0.6f, cy - w);
        chevron.lineTo (cx + w * 0.5f, cy);
        chevron.lineTo (cx - w * 0.6f, cy + w);

        g.strokePath (chevron, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved,
                                                     juce::PathStrokeType::rounded));

        textArea = textArea.withTrimmedRight (juce::roundToInt (w * 2.0f) + pad);
    }

    if (shortcutKeyText.isNotEmpty())
    {
        g.setFont (juce::Font { juce::FontOptions (v.uiSmallFontPx) });
        g.drawText (shortcutKeyText, textArea, juce::Justification::centredRight, true);
        textArea = textArea.withTrimmedRight (
            juce::roundToInt (juce::GlyphArrangement::getStringWidth (
                juce::Font { juce::FontOptions (v.uiSmallFontPx) }, shortcutKeyText)) + pad);
        g.setFont (juce::Font { juce::FontOptions (v.uiFontPx) });
    }

    g.drawFittedText (text, textArea, juce::Justification::centredLeft, 1, 1.0f);
}

void PracticeRoomLookAndFeel::drawPopupMenuSectionHeader (juce::Graphics& g,
                                                          const juce::Rectangle<int>& area,
                                                          const juce::String& sectionName)
{
    const auto& v = theme.get();

    g.setColour (v.textDim);
    g.setFont (juce::Font { juce::FontOptions (v.uiSmallFontPx) });

    // Small caps by hand. The exercise menu stacks four headers ("Instrument",
    // the instrument's own name, then the summary line) and at body size they
    // compete with the items they are labelling.
    g.drawFittedText (sectionName.toUpperCase(),
                      area.reduced (v.uiSpacingPx, 0).withTrimmedTop (2),
                      juce::Justification::bottomLeft, 1, 1.0f);

    g.setColour (v.gridLine);
    g.fillRect (area.getX() + v.uiSpacingPx, area.getBottom() - 1,
                area.getWidth() - v.uiSpacingPx * 2, 1);
}

void PracticeRoomLookAndFeel::getIdealPopupMenuItemSize (const juce::String& text,
                                                         bool isSeparator,
                                                         int standardMenuItemHeight,
                                                         int& idealWidth, int& idealHeight)
{
    const auto& v = theme.get();

    if (isSeparator)
    {
        idealWidth  = 50;
        idealHeight = v.uiSpacingPx + 1;
        return;
    }

    const juce::Font font { juce::FontOptions (v.uiFontPx) };

    idealHeight = standardMenuItemHeight > 0
                    ? standardMenuItemHeight
                    : juce::roundToInt (v.uiFontPx * 1.9f);

    // Tick gutter + text + submenu chevron + both paddings.
    idealWidth = juce::roundToInt (juce::GlyphArrangement::getStringWidth (font, text))
                   + juce::roundToInt (v.uiFontPx * 1.2f)
                   + v.uiSpacingPx * 4;
}

//==============================================================================
void PracticeRoomLookAndFeel::drawCallOutBoxBackground (juce::CallOutBox&, juce::Graphics& g,
                                                        const juce::Path& path, juce::Image&)
{
    const auto& v = theme.get();

    // Drawn straight rather than through V4's cached drop-shadow image: the
    // shadow is the one piece of depth in the whole app and it reads as a
    // different material next to a flat highway.
    g.setColour (v.panel);
    g.fillPath (path);

    g.setColour (nudge (v.gridLine, v.text, 0.15f));
    g.strokePath (path, juce::PathStrokeType (juce::jmax (1.0f, v.uiBorderPx)));
}

} // namespace pr
