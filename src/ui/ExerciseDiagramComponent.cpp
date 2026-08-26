#include "ExerciseDiagramComponent.h"

#include "NoteNaming.h"

namespace pr
{

namespace
{
    constexpr int   kStripHeight      = 46;
    constexpr int   kFretboardHeight  = 118;
    constexpr int   kKeyboardHeight   = 84;
    constexpr int   kContourHeight    = 96;
    constexpr float kGapPx            = 10.0f;

    /** Black keys, by pitch class. */
    bool isBlackKey (int midi) noexcept
    {
        switch (((midi % 12) + 12) % 12)
        {
            case 1: case 3: case 6: case 8: case 10: return true;
            default: return false;
        }
    }

    /** NoteNaming's, not juce::MidiMessage's. This app calls MIDI 60 "C3"
        (Yamaha/DAW convention, NoteNaming.h) and a diagram that disagreed with
        the highway two inches above it would be its own bug report. */
    juce::String noteName (int midi, bool withOctave = true)
    {
        return midiNoteName (midi, withOctave);
    }
}

//==============================================================================
ExerciseDiagramComponent::ExerciseDiagramComponent (Theme& t)
    : theme (t)
{
    setInterceptsMouseClicks (false, false);
}

void ExerciseDiagramComponent::setDiagram (ExerciseDiagram d)
{
    diagram = std::move (d);
    repaint();
}

int ExerciseDiagramComponent::pictureHeight() const
{
    switch (diagram.kind)
    {
        case DiagramKind::fretboard: return kFretboardHeight;
        case DiagramKind::keyboard:  return kKeyboardHeight;
        case DiagramKind::contour:   return kContourHeight;
        case DiagramKind::none:      return 0;
    }

    return 0;
}

int ExerciseDiagramComponent::preferredHeight (int) const
{
    if (diagram.isEmpty())
        return 0;

    const auto picture = pictureHeight();

    return picture + (picture > 0 ? (int) kGapPx : 0) + kStripHeight;
}

//==============================================================================
void ExerciseDiagramComponent::paint (juce::Graphics& g)
{
    if (diagram.isEmpty())
        return;

    auto area = getLocalBounds().toFloat();

    if (const auto picture = (float) pictureHeight(); picture > 0.0f)
    {
        auto top = area.removeFromTop (picture);
        area.removeFromTop (kGapPx);

        switch (diagram.kind)
        {
            case DiagramKind::fretboard: paintFretboard (g, top); break;
            case DiagramKind::keyboard:  paintKeyboard  (g, top); break;
            case DiagramKind::contour:   paintContour   (g, top); break;
            case DiagramKind::none:      break;
        }
    }

    paintStrip (g, area);
}

//==============================================================================
void ExerciseDiagramComponent::paintFretboard (juce::Graphics& g, juce::Rectangle<float> area)
{
    const auto& v = theme.get();

    const auto strings = (int) diagram.openStrings.size();

    if (strings < 2)
        return;

    // Room at the left for the string names, and under the board for the fret
    // numbers — a box run at the 5th fret is a different exercise from the same
    // shape at the 12th, and the number is the only thing that says which.
    const auto labelW = 22.0f;
    const auto numberH = 14.0f;

    auto board = area.withTrimmedLeft (labelW).withTrimmedBottom (numberH);

    const auto frets = juce::jmax (1, diagram.fretSpan);
    const auto fretW = board.getWidth() / (float) frets;
    const auto stringGap = board.getHeight() / (float) (strings - 1);

    // STRINGS ARE DRAWN HIGHEST AT THE TOP, which is how a chord box is printed
    // and the opposite of how the tuning array is ordered. Getting this backwards
    // produces a diagram that is a mirror of the instrument and is worse than
    // none at all.
    const auto yForString = [&] (int index)
    {
        return board.getBottom() - stringGap * (float) index;
    };

    //-------------------------------------------------------------- the board
    g.setColour (v.gridLine);

    for (int f = 0; f <= frets; ++f)
    {
        const auto x = board.getX() + fretW * (float) f;

        // The NUT is a thick bar, and only when fret 0 is actually in view.
        const bool nut = diagram.firstFret == 0 && f == 0;

        g.setColour (nut ? v.text : v.gridLine);
        g.fillRect (x - (nut ? 1.5f : 0.5f), board.getY(),
                    nut ? 3.0f : 1.0f, board.getHeight());
    }

    g.setColour (v.gridLine);

    for (int s = 0; s < strings; ++s)
    {
        const auto y = yForString (s);

        // Thicker for the lower strings, as they are.
        const auto thickness = 1.8f - 0.9f * (float) s / (float) juce::jmax (1, strings - 1);
        g.fillRect (board.getX(), y - thickness * 0.5f, board.getWidth(), thickness);
    }

    //------------------------------------------------------------ string names
    g.setColour (v.textDim);
    g.setFont (juce::Font { juce::FontOptions (v.uiSmallFontPx) });

    for (int s = 0; s < strings; ++s)
    {
        const auto name = noteName (diagram.openStrings[(size_t) s], false);

        g.drawText (name,
                    juce::Rectangle<float> (area.getX(), yForString (s) - 8.0f,
                                            labelW - 5.0f, 16.0f),
                    juce::Justification::centredRight, false);
    }

    //-------------------------------------------------------------- fret marks
    // Inlay dots where the instrument has them. Nothing depends on these; they
    // are how a player finds 5, 7 and 12 without counting, and their absence is
    // exactly why an unmarked diagram feels hard to place.
    g.setColour (v.gridLine);

    for (int f = 0; f < frets; ++f)
    {
        const auto absolute = diagram.firstFret + f;

        const bool single = absolute == 3 || absolute == 5 || absolute == 7
                              || absolute == 9 || absolute == 15 || absolute == 17
                              || absolute == 19 || absolute == 21;
        const bool doubled = absolute == 12;

        if (! single && ! doubled)
            continue;

        const auto cx = board.getX() + fretW * ((float) f + 0.5f);

        if (doubled)
        {
            g.fillEllipse (cx - 3.0f, board.getY() + board.getHeight() * 0.28f - 3.0f, 6.0f, 6.0f);
            g.fillEllipse (cx - 3.0f, board.getY() + board.getHeight() * 0.72f - 3.0f, 6.0f, 6.0f);
        }
        else
        {
            g.fillEllipse (cx - 3.5f, board.getCentreY() - 3.5f, 7.0f, 7.0f);
        }
    }

    //------------------------------------------------------------- fret numbers
    g.setColour (v.textDim);
    g.setFont (juce::Font { juce::FontOptions (v.uiSmallFontPx) });

    for (int f = 0; f < frets; ++f)
    {
        g.drawText (juce::String (diagram.firstFret + f),
                    juce::Rectangle<float> (board.getX() + fretW * (float) f,
                                            board.getBottom(), fretW, numberH),
                    juce::Justification::centred, false);
    }

    //-------------------------------------------------------------- the notes
    const auto dot = juce::jmin (stringGap * 0.72f, fretW * 0.55f, 20.0f);

    for (const auto& p : diagram.frets)
    {
        if (p.stringIndex < 0 || p.stringIndex >= strings)
            continue;

        const auto y = yForString (p.stringIndex);

        if (p.fret == 0)
        {
            // An open string is an O at the nut, outside the board — the
            // notation everyone already reads.
            const auto cx = board.getX() - 9.0f;

            g.setColour (v.targetBarActive);
            g.drawEllipse (cx - dot * 0.3f, y - dot * 0.3f, dot * 0.6f, dot * 0.6f, 1.8f);
            continue;
        }

        const auto index = p.fret - diagram.firstFret;

        if (index < 0 || index >= frets)
            continue;

        const auto cx = board.getX() + fretW * ((float) index + 0.5f);

        g.setColour (v.targetBarActive);
        g.fillEllipse (cx - dot * 0.5f, y - dot * 0.5f, dot, dot);

        // The finger goes IN the dot, where a method book prints it. Beyond the
        // four frets a hand covers there is no finger to name, so the dot stays
        // blank rather than claiming a fifth finger.
        if (p.finger > 0 && dot >= 13.0f)
        {
            g.setColour (readableOn (v.targetBarActive));
            g.setFont (juce::Font { juce::FontOptions (dot * 0.62f) });
            g.drawText (juce::String (p.finger),
                        juce::Rectangle<float> (cx - dot * 0.5f, y - dot * 0.5f, dot, dot),
                        juce::Justification::centred, false);
        }
    }
}

//==============================================================================
void ExerciseDiagramComponent::paintKeyboard (juce::Graphics& g, juce::Rectangle<float> area)
{
    const auto& v = theme.get();

    const auto lowest  = diagram.lowestKeyMidi;
    const auto highest = diagram.highestKeyMidi;

    if (highest <= lowest)
        return;

    // A REAL keyboard's geometry here, unlike the piano-roll reference beside
    // the highway: this diagram is not lined up with anything, and a pianist
    // reading "which keys" needs the shape their hands actually meet.
    int whiteCount = 0;

    for (int m = lowest; m <= highest; ++m)
        if (! isBlackKey (m))
            ++whiteCount;

    if (whiteCount == 0)
        return;

    const auto whiteW = area.getWidth() / (float) whiteCount;
    const auto blackW = whiteW * 0.62f;
    const auto blackH = area.getHeight() * 0.62f;

    const auto isLit = [this] (int midi)
    {
        return std::find (diagram.litKeys.begin(), diagram.litKeys.end(), midi)
                 != diagram.litKeys.end();
    };

    //--------------------------------------------------------- white keys first
    int whiteIndex = 0;

    for (int m = lowest; m <= highest; ++m)
    {
        if (isBlackKey (m))
            continue;

        const juce::Rectangle<float> key (area.getX() + whiteW * (float) whiteIndex,
                                          area.getY(), whiteW - 1.0f, area.getHeight());
        ++whiteIndex;

        const bool lit = isLit (m);

        g.setColour (lit ? v.targetBarActive : v.pianoWhiteKey);
        g.fillRect (key);

        g.setColour (v.pianoKeyBorder);
        g.drawRect (key, 1.0f);

        // Every C is named, and every lit key is named. The C is how you find
        // your place; the lit ones are the answer to the question.
        const bool isC = (((m % 12) + 12) % 12) == 0;

        if ((lit || isC) && whiteW >= 13.0f)
        {
            g.setColour (lit ? readableOn (v.targetBarActive) : v.pianoLabel);
            g.setFont (juce::Font { juce::FontOptions (juce::jmin (v.uiSmallFontPx,
                                                                   whiteW * 0.72f)) });
            g.drawText (noteName (m, isC),
                        key.withTrimmedBottom (3.0f),
                        juce::Justification::centredBottom, false);
        }
    }

    //--------------------------------------------------- black keys on top
    whiteIndex = 0;

    for (int m = lowest; m <= highest; ++m)
    {
        if (! isBlackKey (m))
        {
            ++whiteIndex;
            continue;
        }

        // A black key sits between the white key before it and the one after,
        // so it hangs off the right edge of the white key just counted.
        const auto cx = area.getX() + whiteW * (float) whiteIndex;

        const juce::Rectangle<float> key (cx - blackW * 0.5f, area.getY(), blackW, blackH);

        const bool lit = isLit (m);

        g.setColour (lit ? v.targetBarActive : v.pianoBlackKey);
        g.fillRect (key);

        g.setColour (v.pianoKeyBorder);
        g.drawRect (key, 1.0f);

        if (lit && blackW >= 11.0f)
        {
            g.setColour (readableOn (v.targetBarActive));
            g.setFont (juce::Font { juce::FontOptions (juce::jmin (v.uiSmallFontPx - 1.0f,
                                                                   blackW * 0.7f)) });
            g.drawText (noteName (m, false),
                        key.withTrimmedBottom (2.0f),
                        juce::Justification::centredBottom, false);
        }
    }
}

//==============================================================================
void ExerciseDiagramComponent::paintContour (juce::Graphics& g, juce::Rectangle<float> area)
{
    const auto& v = theme.get();

    // A VOICE HAS NO POSITIONS, so there is nothing to draw a picture OF —
    // except the shape of the line itself, which is the thing a warm-up
    // actually is. Steps rather than a curve: these are discrete pitches and
    // sliding between them is the exact habit the leap drills exist to break.
    const auto span = juce::jmax (2, diagram.highestMidi - diagram.lowestMidi);

    int played = 0;

    for (const auto& s : diagram.steps)
        if (! s.rest)
            ++played;

    if (played == 0)
        return;

    const auto cellW = area.getWidth() / (float) played;
    const auto barH  = juce::jmax (6.0f, juce::jmin (14.0f, area.getHeight() / (float) span * 0.8f));

    const auto yFor = [&] (int midi)
    {
        const auto t = (float) (midi - diagram.lowestMidi) / (float) span;
        return area.getBottom() - barH * 0.5f
                 - t * (area.getHeight() - barH);
    };

    // Faint rows for the pitches in play, so the leaps are measurable rather
    // than merely visible.
    g.setColour (v.gridLine);

    for (int m = diagram.lowestMidi; m <= diagram.highestMidi; ++m)
    {
        if (((m % 12) + 12) % 12 != 0 && m != diagram.lowestMidi && m != diagram.highestMidi)
            continue;

        const auto y = yFor (m);
        g.fillRect (area.getX(), y, area.getWidth(), 1.0f);
    }

    int index = 0;
    float previousX = 0.0f, previousY = 0.0f;

    for (const auto& s : diagram.steps)
    {
        if (s.rest)
            continue;

        const auto x = area.getX() + cellW * ((float) index + 0.5f);
        const auto y = yFor (s.midi);

        // A hairline joining consecutive notes: it is what makes an arpeggio
        // read as leaps and a scale read as steps at a glance.
        if (index > 0)
        {
            g.setColour (v.gridLineOctave);
            g.drawLine (previousX, previousY, x, y, 1.0f);
        }

        g.setColour (v.targetBarActive);
        g.fillRoundedRectangle (x - cellW * 0.34f, y - barH * 0.5f,
                                cellW * 0.68f, barH, 3.0f);

        previousX = x;
        previousY = y;
        ++index;
    }
}

//==============================================================================
void ExerciseDiagramComponent::paintStrip (juce::Graphics& g, juce::Rectangle<float> area)
{
    const auto& v = theme.get();

    // WIDTH IS PROPORTIONAL TO DURATION. A paradiddle is eight even eighths and
    // a long-tone drill is one note held for eight beats, and a strip of equal
    // cells would draw those two identically. The strip is a picture of TIME.
    double totalBeats = 0.0;

    for (const auto& s : diagram.steps)
        totalBeats += s.beats;

    if (totalBeats <= 0.0)
        return;

    const auto pxPerBeat = area.getWidth() / (float) totalBeats;

    float x = area.getX();

    for (const auto& s : diagram.steps)
    {
        const auto w = pxPerBeat * (float) s.beats;
        const juce::Rectangle<float> cell (x, area.getY(), juce::jmax (2.0f, w - 3.0f),
                                           area.getHeight());
        x += w;

        if (s.rest)
        {
            // A rest is drawn as a gap with a rule through it rather than as an
            // empty cell: an empty cell reads as "nothing happens here", and
            // what actually happens is that you breathe.
            g.setColour (v.gridLine);
            g.fillRect (cell.getX(), cell.getCentreY() - 1.0f, cell.getWidth(), 2.0f);
            continue;
        }

        g.setColour (s.accent ? v.targetBarActive
                              : v.targetBarActive.withAlpha (v.upcomingBarAlpha));
        g.fillRoundedRectangle (cell, v.uiCornerRadiusPx);

        if (s.accent)
        {
            g.setColour (v.goldenNote);
            g.fillRect (cell.getX(), cell.getY(), cell.getWidth(), 2.5f);
        }

        const auto label = s.label.isNotEmpty() ? s.label
                         : s.midi >= 0          ? noteName (s.midi)
                                                : juce::String();

        if (label.isEmpty() || cell.getWidth() < 12.0f)
            continue;

        g.setColour (s.accent ? readableOn (v.targetBarActive)
                              : readableOn (v.background.overlaidWith (
                                    v.targetBarActive.withAlpha (v.upcomingBarAlpha))));

        g.setFont (juce::Font { juce::FontOptions (
            juce::jmin (v.uiFontPx, cell.getWidth() * 0.6f, area.getHeight() * 0.5f)) });

        g.drawText (label, cell, juce::Justification::centred, false);
    }
}

} // namespace pr
