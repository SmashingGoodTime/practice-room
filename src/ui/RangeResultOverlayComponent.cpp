#include "RangeResultOverlayComponent.h"

#include "NoteNaming.h"

#include <algorithm>
#include <cmath>

namespace pr
{

namespace
{
    constexpr int kPad        = 18;
    constexpr int kSectionGap = 10;
    constexpr int kButtonRow  = 30;

    /** Body text size, shared by the closing lines and by the measurement that
        decides how tall each of them is. ONE constant, because a measurement
        taken at a different size than the drawing is not a measurement. */
    constexpr float kBodyFontPx = 12.0f;

    /** How tall `text` renders at kBodyFontPx in `width` pixels.

        Measured with a TextLayout rather than guessed from a character count:
        the closing lines are one line at a wide window and two or three at a
        narrow one, and a fixed row height is how the last of them — which is
        the CAVEAT, the one line on this screen that must never be missing —
        ended up falling off the bottom. */
    int measuredHeight (const juce::String& text, int width)
    {
        juce::AttributedString a;
        a.setText (text);
        a.setFont (juce::Font (juce::FontOptions (kBodyFontPx)));
        a.setJustification (juce::Justification::topLeft);

        juce::TextLayout layout;
        layout.createLayout (a, (float) juce::jmax (40, width));

        return (int) std::ceil (layout.getHeight()) + 2;
    }

    /** Height of one voice-type row in the chart, and the gap between two. Six
        rows have to fit in whatever is left after the headline, so these are
        deliberately small — the row is a bar, not a control. */
    constexpr int kChartRow = 15;
    constexpr int kChartGap = 3;

    /** Left gutter of the chart, for the type names. Wide enough for
        "Mezzo-soprano" at 12 px with room to spare. */
    constexpr int kChartLabelWidth = 108;

    /** Margin the axis keeps beyond the widest thing on it, in semitones, so a
        bar never runs flush into the edge of its own plot. */
    constexpr int kAxisMargin = 2;

    juce::String spanText (int semitones)
    {
        const auto octaves = semitones / 12;
        const auto rest    = semitones % 12;

        juce::String s;

        if (octaves > 0)
            s << octaves << (octaves == 1 ? " octave" : " octaves");

        if (rest > 0)
        {
            if (s.isNotEmpty())
                s << " and ";

            s << rest << (rest == 1 ? " semitone" : " semitones");
        }

        return s.isNotEmpty() ? s : juce::String ("nothing at all");
    }
}

//==============================================================================
RangeResultOverlayComponent::RangeResultOverlayComponent (Theme& t)
    : theme (t)
{
    closeButton.onClick = [this] { if (onClose != nullptr) onClose(); };
    addAndMakeVisible (closeButton);

    againButton.onClick = [this] { if (onMeasureAgain != nullptr) onMeasureAgain(); };
    addAndMakeVisible (againButton);

    // Swallows clicks so nothing underneath can be operated while it is up; its
    // own children still receive them.
    setInterceptsMouseClicks (true, true);
    setOpaque (false);
}

void RangeResultOverlayComponent::applyTheme()
{
    const auto& v = theme.get();

    for (auto* b : { &closeButton, &againButton })
    {
        b->setColour (juce::TextButton::buttonColourId, v.panel);
        b->setColour (juce::TextButton::textColourOffId, v.text);
    }

    repaint();
}

//==============================================================================
void RangeResultOverlayComponent::show (int newLow, int newHigh,
                                        const juce::String& newStudentName)
{
    lowMidi     = newLow;
    highMidi    = newHigh;
    studentName = newStudentName;
    match       = VoiceTypes::classify (newLow, newHigh);

    setVisible (true);
    toFront (false);
    resized();
    repaint();
}

//==============================================================================
void RangeResultOverlayComponent::resized()
{
    auto bounds = getLocalBounds().reduced (kPad);

    auto buttonRow = bounds.removeFromBottom (kButtonRow);

    closeButton.setBounds (buttonRow.removeFromRight (110));
    buttonRow.removeFromRight (8);
    againButton.setBounds (buttonRow.removeFromRight (130));
}

void RangeResultOverlayComponent::axisRange (int& lowest, int& highest) const
{
    const auto* types = VoiceTypes::all();

    lowest  = types[0].lowMidi;
    highest = types[0].highMidi;

    for (int i = 1; i < VoiceTypes::kCount; ++i)
    {
        lowest  = juce::jmin (lowest,  types[i].lowMidi);
        highest = juce::jmax (highest, types[i].highMidi);
    }

    // The singer's own notes are never allowed off the end of their own chart.
    if (match.valid)
    {
        lowest  = juce::jmin (lowest,  lowMidi);
        highest = juce::jmax (highest, highMidi);
    }

    lowest  -= kAxisMargin;
    highest += kAxisMargin;
}

//==============================================================================
void RangeResultOverlayComponent::paint (juce::Graphics& g)
{
    const auto& v = theme.get();

    // Same near-opaque wash the take review uses: what is behind stays faintly
    // visible, so this reads as a layer over the app rather than a screen the
    // singer has to find their way back from.
    g.fillAll (v.background.withAlpha (0.96f));

    auto bounds = getLocalBounds().reduced (kPad);
    bounds.removeFromBottom (kButtonRow + kSectionGap);

    //---------------------------------------------------------------- title
    g.setColour (v.textDim);
    g.setFont (juce::FontOptions (13.0f));
    g.drawText (studentName.isNotEmpty() ? studentName + "'s singing range"
                                         : juce::String ("Your singing range"),
                bounds.removeFromTop (18), juce::Justification::centredLeft, true);

    bounds.removeFromTop (6);

    if (! match.valid)
    {
        g.setColour (v.text);
        g.setFont (juce::FontOptions (16.0f));
        g.drawFittedText ("That measurement did not come out. Sing the lowest and "
                          "the highest note you are comfortable on, and hold each "
                          "one until the prompt moves on.",
                          bounds.reduced (0, 20), juce::Justification::centredTop, 4);
        return;
    }

    paintNotes (g, bounds.removeFromTop (58));
    bounds.removeFromTop (kSectionGap);

    paintVoiceType (g, bounds.removeFromTop (54));
    bounds.removeFromTop (kSectionGap);

    // The chart takes what it needs and no more; whatever is left goes to the
    // closing lines, which are the part that can be cut if the window is short.
    const auto chartHeight = juce::jmin (bounds.getHeight(),
                                         18 + VoiceTypes::kCount * (kChartRow + kChartGap)
                                            - kChartGap);

    paintChart (g, bounds.removeFromTop (chartHeight));
    bounds.removeFromTop (kSectionGap);

    paintHeadline (g, bounds);
}

//==============================================================================
void RangeResultOverlayComponent::paintNotes (juce::Graphics& g, juce::Rectangle<int> area)
{
    const auto& v = theme.get();

    struct Stat { juce::String value; juce::String label; juce::Colour colour; };

    const Stat stats[] =
    {
        { midiNoteName (lowMidi),  "lowest comfortable",  v.text },
        { midiNoteName (highMidi), "highest comfortable", v.text },
        { spanText (match.spanSemitones), "of range",
          match.spanIsThin ? v.textDim : v.noteScoredGood }
    };

    const auto columnWidth = area.getWidth() / 3;

    for (const auto& s : stats)
    {
        auto cell = area.removeFromLeft (columnWidth);

        g.setColour (s.colour);
        g.setFont (juce::FontOptions (30.0f, juce::Font::bold));
        g.drawFittedText (s.value, cell.removeFromTop (34),
                          juce::Justification::centredLeft, 1, 0.7f);

        g.setColour (v.textDim);
        g.setFont (juce::FontOptions (11.0f));
        g.drawText (s.label, cell, juce::Justification::topLeft, false);
    }
}

//==============================================================================
void RangeResultOverlayComponent::paintVoiceType (juce::Graphics& g, juce::Rectangle<int> area)
{
    const auto& v = theme.get();

    g.setColour (v.textDim);
    g.setFont (juce::FontOptions (11.0f));
    g.drawText (match.spanIsThin ? "Closest voice type - but see below"
                                 : "The voice type your range most resembles",
                area.removeFromTop (16), juce::Justification::topLeft, false);

    g.setColour (v.targetBarActive);
    g.setFont (juce::FontOptions (22.0f, juce::Font::bold));
    g.drawText (VoiceTypes::describe (match), area.removeFromTop (26),
                juce::Justification::centredLeft, true);

    g.setColour (v.text);
    g.setFont (juce::FontOptions (12.0f));
    g.drawText (VoiceTypes::get (match.best).summary, area,
                juce::Justification::topLeft, true);
}

//==============================================================================
void RangeResultOverlayComponent::paintChart (juce::Graphics& g, juce::Rectangle<int> area)
{
    const auto& v = theme.get();

    if (area.getHeight() < 40)
        return;

    g.setColour (v.textDim);
    g.setFont (juce::FontOptions (11.0f));
    g.drawText ("Where you sit against the six", area.removeFromTop (16),
                juce::Justification::topLeft, false);

    area.removeFromTop (2);

    int axisLow = 0, axisHigh = 0;
    axisRange (axisLow, axisHigh);

    // The rows block is measured BEFORE anything is drawn, because the singer's
    // own span is a band across all six and has to know how tall they are
    // between them.
    const auto rowsHeight = juce::jmin (area.getHeight(),
                                        VoiceTypes::kCount * (kChartRow + kChartGap) - kChartGap);
    const auto rowsBlock = area.removeFromTop (rowsHeight);

    auto plot = rowsBlock.toFloat().withTrimmedLeft ((float) kChartLabelWidth);

    const auto span = (float) juce::jmax (1, axisHigh - axisLow);

    const auto xFor = [&plot, axisLow, span] (float midi)
    {
        return plot.getX() + plot.getWidth() * ((midi - (float) axisLow) / span);
    };

    const juce::Rectangle<float> band (xFor ((float) lowMidi), plot.getY(),
                                       juce::jmax (2.0f, xFor ((float) highMidi)
                                                           - xFor ((float) lowMidi)),
                                       plot.getHeight());

    //--------------------------------------------------- the singer's span, under
    // BEHIND the rows, not over them. Over them it tinted five reference bars
    // the colour of the answer, which is the one thing this picture must not do:
    // the rows are the question and the band is where the singer falls on it.
    g.setColour (v.goldenNote.withAlpha (0.11f));
    g.fillRect (band);

    //--------------------------------------------------------- the six rows
    const auto* types = VoiceTypes::all();

    auto rows = rowsBlock;

    // Highest voice at the TOP, which is where a musician expects a higher
    // pitch to be and is also where it is on every other view in this app. The
    // table itself is ordered lowest-first because that is how it is taught.
    for (int i = VoiceTypes::kCount - 1; i >= 0; --i)
    {
        if (rows.getHeight() < kChartRow)
            break;

        const auto& info = types[i];
        const bool  isMatch = match.valid && info.id == match.best;

        auto row = rows.removeFromTop (kChartRow);
        rows.removeFromTop (kChartGap);

        g.setColour (isMatch ? v.text : v.textDim);
        g.setFont (juce::FontOptions (12.0f, isMatch ? juce::Font::bold : juce::Font::plain));
        g.drawText (info.name, row.removeFromLeft (kChartLabelWidth).withTrimmedRight (8),
                    juce::Justification::centredRight, true);

        const juce::Rectangle<float> bar (xFor ((float) info.lowMidi),
                                          (float) row.getY() + 2.0f,
                                          xFor ((float) info.highMidi) - xFor ((float) info.lowMidi),
                                          (float) row.getHeight() - 4.0f);

        // The matched type is the only one drawn in a colour. Five reference
        // bars in five colours would be a legend to learn; five in one grey and
        // the answer in blue is a picture you read in one glance.
        g.setColour (isMatch ? v.targetBarActive : v.gridLine);
        g.fillRoundedRectangle (bar, 3.0f);
    }

    //-------------------------------------------------- and its edges, on top
    // The two lines ARE the measurement, so they are the one thing here allowed
    // to cross a reference bar: where the range stops is the whole answer.
    g.setColour (v.goldenNote);
    g.fillRect (band.getX() - 1.0f, band.getY(), 2.0f, band.getHeight());
    g.fillRect (band.getRight() - 1.0f, band.getY(), 2.0f, band.getHeight());
}

//==============================================================================
void RangeResultOverlayComponent::paintHeadline (juce::Graphics& g, juce::Rectangle<int> area)
{
    const auto& v = theme.get();

    if (area.getHeight() < 16)
        return;

    const auto bulletFor = [] (const juce::String& text)
    {
        return juce::String::fromUTF8 ("\xe2\x80\xa2  ") + text;
    };

    // Range is the one input a machine can measure and the smallest of the four
    // a teacher actually uses. Written first and RESERVED first, off the bottom
    // of the area: on a short window it was the line that fell off, which left a
    // screen naming a fifteen-year-old's voice type and saying nothing about how
    // provisional that is. Of everything here it is the one line that must never
    // be the one that does not fit.
    const auto caveat = bulletFor (
        "Range is only part of it - tessitura, timbre and where your register break "
        "sits matter more. A starting point, not a label, and it will move: measure "
        "again in a few months.");

    juce::Rectangle<int> caveatArea;

    if (const auto h = measuredHeight (caveat, area.getWidth()); area.getHeight() > h + 20)
    {
        caveatArea = area.removeFromBottom (h);
        area.removeFromBottom (6);
    }

    juce::StringArray lines;

    // What it CHANGED comes first: it is the only line here that describes the
    // app's behaviour rather than the singer's voice.
    lines.add ("Warm-ups are transposed to fit this range from here on, and the "
               "starting-note menu is trimmed to what you can sing.");

    if (match.spanIsThin)
        lines.add ("Under an octave is a short measurement, not a small voice - try it "
                   "again warmed up, holding each note until the prompt moves on.");

    if (match.borderline)
        lines.add (juce::String ("Sitting between two types is common and is not a problem "
                                 "to solve. Sing the ")
                     + juce::String (VoiceTypes::get (match.best).name).toLowerCase()
                     + " parts and the "
                     + juce::String (VoiceTypes::get (match.neighbour).name).toLowerCase()
                     + " parts, and see which still feels easy after an hour.");

    g.setFont (juce::FontOptions (kBodyFontPx));

    for (const auto& line : lines)
    {
        const auto text = bulletFor (line);
        const auto h    = measuredHeight (text, area.getWidth());

        if (area.getHeight() < h)
            break;

        g.setColour (v.text);
        g.drawFittedText (text, area.removeFromTop (h), juce::Justification::topLeft, 4, 1.0f);
        area.removeFromTop (6);
    }

    if (! caveatArea.isEmpty())
    {
        g.setColour (v.textDim);
        g.setFont (juce::FontOptions (kBodyFontPx));
        g.drawFittedText (caveat, caveatArea, juce::Justification::topLeft, 4, 1.0f);
    }
}

} // namespace pr
