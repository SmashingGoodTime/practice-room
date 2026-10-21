/*
  ==============================================================================

    MainComponent.cpp
    Practice Room — M1

  ==============================================================================
*/

#include "MainComponent.h"

#include "chart/ChartWriter.h"
#include "exercise/ExerciseAudio.h"

#include <juce_audio_basics/juce_audio_basics.h>   // juce::MidiMessage::getMidiNoteName

// Used ONLY to defuse JUCE's "Mute audio input" checkbox — see the constructor.
//
// A HARD include, deliberately. This was once behind __has_include, and the
// guard evaluated false SILENTLY because juce_add_plugin puts
// juce_audio_plugin_client on the format targets but not on the shared-code
// target that compiles this file — the build stayed green and the fix simply
// was not there. If the JUCE/modules entry ever leaves this target's
// target_include_directories, the correct outcome is a compile error, not a
// working build with a checkbox that kills the pitch display.
#include <juce_audio_plugin_client/Standalone/juce_StandaloneFilterWindow.h>

#include <algorithm>
#include <cmath>

namespace pr
{

namespace
{
    constexpr int kLowestSelectableNote  = 36;   // must match the APVTS range
    constexpr int kHighestSelectableNote = 84;

    /** The footer is prose, and prose flickering at 60 Hz is unreadable. It also
        builds juce::Strings, which allocate; keeping that off the paint path is
        the point of the throttle. */
    constexpr juce::uint32 kFooterIntervalMs = 80;   // ~12 Hz

    /** Run-up given when jumping to a phrase to retry it. Dropping the playhead
        exactly on the first note gives the singer no chance to hear where they
        are, and they miss the entry every time. */
    constexpr double kRetryLeadInSeconds = 1.25;

    /** How long one end of the range finder listens before deciding. Long
        enough to ride out a cracked attack, short enough that holding a note
        does not become an endurance event. */
    constexpr double kRangeCaptureSeconds = 2.5;

    /** How far the rewind button jumps back. Long enough to clear a phrase and
        get a run-up at it, short enough that pressing it twice is a normal
        thing to do rather than a mistake. */
    constexpr double kRewindSeconds = 5.0;

    /** Loop window used when the Loop button is armed on a chart with no
        phrases in it — a generated exercise, or a song whose importer produced
        none. Centred on the playhead rather than starting there: you press Loop
        because of something you have just sung, and it is behind you. */
    constexpr double kLoopFallbackBefore = 4.0;
    constexpr double kLoopFallbackAfter  = 4.0;

    /** Run-up put in front of an AUTO-CHOSEN loop section.

        Not decoration: dropping the playhead on the first note of a phrase
        gives the singer no time to hear where they are, and they miss the entry
        on every single repetition — which is the one thing a drill loop must
        not teach.

        Applied when the region is CHOSEN, not when it is played, so what the
        transport strip draws is exactly what you hear. A hand-drawn region is
        left alone: the user drew where they wanted it. */
    constexpr double kLoopLeadInSeconds = 0.5;

    //== Exercise menu item ids ================================================
    // Disjoint ranges rather than one counter, so adding an exercise cannot
    // silently renumber the tempo items.
    constexpr int kExerciseIdBase   = 1;
    constexpr int kRootIdBase       = 1000;
    constexpr int kTempoIdBase      = 2000;
    constexpr int kLengthIdBase     = 3000;
    constexpr int kInstrumentIdBase = 4000;

    const int kTempos[] = { 50, 60, 72, 84, 96, 112, 132 };

    struct LengthPreset { const char* name; int seconds; };

    const LengthPreset kLengths[] =
    {
        { "Short",  ExerciseLibrary::kShortSeconds  },
        { "Medium", ExerciseLibrary::kMediumSeconds },
        { "Long",   ExerciseLibrary::kLongSeconds   }
    };

    /** Below this the transport does not fit beside the library buttons, so the
        controls split onto two rows. Sized from what is actually placed on the
        row — 721 px of controls plus margins, counting the rewind and Loop
        buttons — with enough slack that a button never lands hard against the
        window edge.

        RECOUNT THIS WHEN A BUTTON IS ADDED. It was 700 for a 618 px row; two
        more buttons made the row wider than the threshold that was supposed to
        protect it, and the failure mode is a control clipped off the right-hand
        edge that the singer only finds out about when they reach for it. */
    constexpr int kSingleRowMinWidth = 790;

    /** One row of the Levels call-out: a toggle beside its slider. Shared by
        the sizing and the layout, which have to agree about the tick box. */
    constexpr int kLevelsRowHeight = 26;
}

//==============================================================================
MainComponent::MainComponent (AudioEngine& p)
    : juce::AudioProcessorEditor (&p),
      engine (p)
{
    // FIRST, before a single child exists. Children inherit the editor's
    // LookAndFeel, and so does every CallOutBox and PopupMenu launched with
    // this component as their target — which is how the exercise menu and the
    // how-to panel end up themed without either of them asking.
    setLookAndFeel (&lookAndFeel);

    addAndMakeVisible (lane);

    // Both views exist at all times; only one is visible. Swapping visibility is
    // cheaper and less error-prone than building/tearing down a component, and it
    // keeps the highway's ring buffer alive across a chart reload.
    addChildComponent (highway);
    addChildComponent (lyricStrip);
    addChildComponent (editPanel);

    // BEFORE the overlays, deliberately. JUCE paints children in the order they
    // were added, so anything added after importOverlay/reviewOverlay would be
    // drawn ON TOP of them — a keyboard punched through the middle of the review
    // screen, and a transport strip you could scrub while a chart was building.
    addChildComponent (keyboard);
    addChildComponent (transportBar);

    highway.setScorer (&scorer);

    highway.onNoteClicked = [this] (int noteId)
    {
        // A click on empty space keeps the current selection rather than clearing
        // it. Clearing would mean a slightly-off click silently disarmed every
        // button in the edit panel, and the next nudge would appear to do nothing.
        if (noteId < 0)
            return;

        editPanel.setSelectedNoteId (noteId);
        highway.setSelectedNoteId (noteId);
    };

    loadChartButton.setTooltip ("Load a chart to practise. Any instrument can play "
                                "any chart: pitched instruments score pitch and "
                                "timing, drums score timing only.");
    loadChartButton.onClick = [this] { openChartChooser(); };
    addAndMakeVisible (loadChartButton);

    exerciseButton.setTooltip ("Scales, arpeggios, rudiments and interval drills for the "
                               "selected instrument, generated on the spot. They score "
                               "exactly like a song, so the review can tell you what to "
                               "practise next.");
    exerciseButton.onClick = [this] { showExerciseMenu(); };
    addAndMakeVisible (exerciseButton);

    // The tools you use between takes rather than during one. "Add song..." is
    // minutes of GPU work, which is why it lives behind the overflow menu and
    // runs out-of-process: preparing songs is a before-you-play activity.
    overflowButton.setTooltip ("Add a song, edit the chart, open the theme file");
    overflowButton.onClick = [this] { showOverflowMenu(); };
    addAndMakeVisible (overflowButton);

    levelsButton.setTooltip ("Monitor and guide levels");
    levelsButton.onClick = [this] { showLevelsPanel(); };
    // Always meaningful: the monitor control exists unconditionally, so unlike
    // the transport buttons this one never has nothing behind it.
    addAndMakeVisible (levelsButton);

    // levelsPanel is deliberately NOT a child of the editor: the CallOutBox
    // adopts it while it is open and hands nothing back when it closes, and a
    // panel that lived here as well would be a second, invisible copy of the
    // same four controls sitting behind the highway.

    importOverlay.onCancel   = [this] { importer.cancel(); };
    importOverlay.onDismiss  = [this] { importOverlay.setVisible (false); };
    addChildComponent (importOverlay);

    //-------------------------------------------------------------- review
    reviewOverlay.onClose = [this] { hideReview(); };

    reviewOverlay.onListenBack = [this]
    {
        hideReview();
        setListeningBack (true);
    };

    reviewOverlay.onRetryPhrase = [this] (double startSeconds)
    {
        // One click from "this phrase went worst" to singing it again, with
        // enough run-up to hear where the entry is.
        hideReview();
        seekSong (juce::jmax (0.0, startSeconds - kRetryLeadInSeconds));
        setSongPlaying (true);
    };

    addChildComponent (reviewOverlay);

    //--------------------------------------------------------- range result
    rangeResult.onClose = [this] { hideRangeResult(); };

    rangeResult.onMeasureAgain = [this]
    {
        hideRangeResult();
        beginRangeFinder();
    };

    addChildComponent (rangeResult);

    //---------------------------------------------------------- chart editing
    editPanel.onChartEdited     = [this] { chartEdited(); };
    editPanel.onSelectionChanged = [this] (int noteId) { highway.setSelectedNoteId (noteId); };
    editPanel.onSeekTo          = [this] (double t) { seekSong (t); };
    editPanel.onSave            = [this] { saveChart(); };

    practiceAudio.onFinished = [this] (auto result) { finishPracticePreparation (std::move (result)); };

    importer.onProgress = [this] (const SongImporter::Progress& p)
    {
        importOverlay.setProgress (p.percent, p.message);
    };

    importer.onFinished = [this] (const SongImporter::Result& r)
    {
        if (r.ok)
        {
            importOverlay.setVisible (false);

            // Load it immediately. The user asked for a song, not for a file on
            // disk — making them hunt for it in a chooser afterwards would be
            // a strange way to end a five-minute wait.
            if (inChartMode())
                unloadChart();

            loadChart (r.chartFile);

            if (r.warnings > 0)
                footerLabel.setText (footerLabel.getText()
                                       + "   |   " + juce::String (r.warnings)
                                       + " import warning(s)",
                                     juce::dontSendNotification);
        }
        else if (r.cancelled)
        {
            importOverlay.setVisible (false);
            footerLabel.setText ("Import cancelled.", juce::dontSendNotification);
        }
        else
        {
            importOverlay.showFailure (r.message, r.detail);
        }
    };

    playButton.onClick = [this] { setSongPlaying (! songPlaying); };
    playButton.setEnabled (false);
    addChildComponent (playButton);

    monitorToggle.setTooltip ("Hear your own microphone through this app, at the level "
                              "beside it. Off by default: the Apollo Console already "
                              "monitors at near-zero latency, so this would only add a "
                              "delayed duplicate of your own sound. Turning it off never "
                              "affects the pitch display.");
    monitorToggle.setToggleState (settings->getMonitorEnabled(), juce::dontSendNotification);
    monitorToggle.onClick = [this] { pushMonitorLevel(); };

    // A LEVEL, not just on/off — how much of your own voice you want against the
    // backing track depends on your headphones and your interface gain.
    //
    // The top of the range is +6 dB, not +24: this is a live path from a
    // microphone to a speaker, and a monitor control with a lot of makeup gain
    // is a feedback machine with a friendly label.
    monitorLevel.setRange (AudioEngine::kMonitorMinDb,
                           AudioEngine::kMonitorMaxDb, 0.5);
    monitorLevel.setSkewFactor (1.6);
    monitorLevel.setTextValueSuffix (" dB");
    monitorLevel.setNumDecimalPlacesToDisplay (1);
    monitorLevel.setValue (settings->getMonitorGainDb(), juce::dontSendNotification);
    monitorLevel.setTooltip ("How loud your own voice is in the output. Remembered "
                             "between sessions. Watch for feedback if you are on "
                             "speakers rather than headphones.");
    monitorLevel.onValueChange = [this] { pushMonitorLevel(); };

    levelsPanel.addAndMakeVisible (monitorToggle);
    levelsPanel.addAndMakeVisible (monitorLevel);

    //------------------------------------------------------- exercise how-to
    // A read-only multiline editor styled as a label. juce::Label is
    // single-line by contract; instructions are not one line.
    //
    // WORD WRAP ON. setMultiLine's second argument is shouldWordWrap and it was
    // false, so the instructions were laid out as one enormous line per
    // sentence and everything past the 430 px panel was simply not on screen.
    // Between that and the ASCII decode in ExerciseLibrary, what the panel
    // actually showed of a five-line instruction was its first half-sentence.
    howToText.setMultiLine (true, true);
    howToText.setReadOnly (true);
    howToText.setInterceptsMouseClicks (false, false);
    howToText.setScrollbarsShown (false);
    howToText.setCaretVisible (false);
    howToText.setBorder ({ 0, 0, 0, 0 });
    howToText.setColour (juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
    howToText.setColour (juce::TextEditor::backgroundColourId, juce::Colours::transparentBlack);

    howToTitle.setJustificationType (juce::Justification::centredLeft);

    howToPanel.addAndMakeVisible (howToTitle);
    howToPanel.addAndMakeVisible (howToDiagram);
    howToPanel.addAndMakeVisible (howToText);

    // Push the remembered level in before anything can be heard.
    pushMonitorLevel();

    // DEFUSE JUCE'S "Mute audio input".
    //
    // That checkbox does not mute the output — it substitutes an EMPTY BUFFER
    // for the microphone before the engine runs, to break feedback loops in
    // ordinary effect processors. For an ANALYSER that is fatal: the pitch
    // display goes dead along with the sound, which is exactly what the user hit.
    //
    // We do not need it, because monitoring is off by default and is an
    // output-side decision here, so there is no feedback loop to break.
    // Clearing processorHasPotentialFeedbackLoop removes the checkbox from
    // Audio Settings entirely, so it cannot silently kill the display again.
    if (auto* holder = juce::StandalonePluginHolder::getInstance())
    {
        holder->getMuteInputValue().setValue (false);
        holder->processorHasPotentialFeedbackLoop = false;
    }

    guideVocalToggle.setTooltip ("Hear the reference singer. Off by default: a guide vocal "
                                 "you cannot silence teaches you to follow it rather than to "
                                 "pitch it.");
    guideVocalToggle.onClick = [this] { pushGuideVocalGain(); };
    levelsPanel.addChildComponent (guideVocalToggle);

    // A LEVEL, not just on/off. How loud the reference should sit under your own
    // voice is a per-song, per-singer judgement — you cannot pick it for someone
    // else, and unity is far too loud in practice.
    guideVocalLevel.setRange (-40.0, 0.0, 0.5);
    guideVocalLevel.setSkewFactor (1.6);          // finer control near the top
    guideVocalLevel.setTextValueSuffix (" dB");
    guideVocalLevel.setNumDecimalPlacesToDisplay (1);
    guideVocalLevel.setTooltip ("Guide vocal level relative to the backing track. "
                                "Default comes from guideVocalDb in theme.json.");
    guideVocalLevel.onValueChange = [this] { pushGuideVocalGain(); };
    levelsPanel.addChildComponent (guideVocalLevel);

    //--------------------------------------------------- latency compensation
    outputLatencyCaption.setText ("Output", juce::dontSendNotification);
    outputLatencyCaption.setJustificationType (juce::Justification::centredLeft);
    latencyPanel.addAndMakeVisible (outputLatencyCaption);

    outputLatency.setRange (0.0, (double) AppSettings::kMaxLatencyMs, 1.0);
    outputLatency.setTextValueSuffix (" ms");
    outputLatency.setNumDecimalPlacesToDisplay (0);
    outputLatency.setValue ((double) settings->getOutputLatencyMs(),
                            juce::dontSendNotification);
    outputLatency.setTooltip ("How late the backing track reaches your ears. Raise it "
                              "until the note you HEAR arrives exactly as the note "
                              "crosses the now-line. Bluetooth headphones need "
                              "150-250 ms; a wired interface needs 0.");
    outputLatency.onValueChange = [this] { pushLatencyOffsets(); };
    latencyPanel.addAndMakeVisible (outputLatency);

    inputLatencyCaption.setText ("Input", juce::dontSendNotification);
    inputLatencyCaption.setJustificationType (juce::Justification::centredLeft);
    latencyPanel.addAndMakeVisible (inputLatencyCaption);

    inputLatency.setRange (0.0, (double) AppSettings::kMaxLatencyMs, 1.0);
    inputLatency.setTextValueSuffix (" ms");
    inputLatency.setNumDecimalPlacesToDisplay (0);
    inputLatency.setValue ((double) settings->getInputLatencyMs(),
                           juce::dontSendNotification);
    inputLatency.setTooltip ("How late your sound reaches this app. Affects the mic trace "
                             "and your score, never the highway. Raise it if you are "
                             "scored late even after Output is right.");
    inputLatency.onValueChange = [this] { pushLatencyOffsets(); };
    latencyPanel.addAndMakeVisible (inputLatency);

    latencyDriverButton.setTooltip ("Fill both in from what the audio driver reports. A "
                                    "starting point only: the driver knows its own "
                                    "buffering and nothing about a Bluetooth link, which "
                                    "is where nearly all of the delay actually is.");
    latencyDriverButton.onClick = [this] { fillLatencyFromDriver(); };
    latencyPanel.addAndMakeVisible (latencyDriverButton);

    // Said on the panel rather than only in a tooltip, because it is the thing
    // that decides whether calibrating is worth the trouble at all.
    latencyHint.setText ("Bluetooth delay drifts: a fixed offset corrects the "
                         "average, not the wobble.",
                         juce::dontSendNotification);
    latencyHint.setJustificationType (juce::Justification::topLeft);
    latencyHint.setMinimumHorizontalScale (1.0f);
    latencyPanel.addAndMakeVisible (latencyHint);

    // Cache the persisted values into seconds before the first vblank can read
    // them. Nothing is written back that was not already in the file.
    pushLatencyOffsets();

    //--------------------------------------------------- recording / review
    recordButton.setTooltip ("Record what you play to a WAV in the song's takes/ folder, "
                             "and start the song. Listening back is the one form of "
                             "feedback that cannot be wrong.");
    recordButton.onClick = [this] { toggleRecording(); };
    addChildComponent (recordButton);

    listenButton.setTooltip ("Play the last take back against the backing track.");
    listenButton.setEnabled (false);
    listenButton.onClick = [this] { setListeningBack (! listeningBack); };
    addChildComponent (listenButton);

    reviewButton.setTooltip ("How the take went: where you were flat or sharp, which "
                             "phrases went worst, and which interval to practise.");
    reviewButton.setEnabled (false);
    reviewButton.onClick = [this] { endTake (false); };
    addChildComponent (reviewButton);

    restartButton.setTooltip ("Back to the start of the chart");
    restartButton.onClick = [this] { seekSong (0.0); };
    addChildComponent (restartButton);

    rewindButton.setTooltip ("Back " + juce::String (kRewindSeconds, 0)
                               + " seconds. Stops at the loop start while a loop is armed.");
    rewindButton.onClick = [this] { rewind(); };
    addChildComponent (rewindButton);

    loopButton.setTooltip ("Loop a section over and over. With no section marked yet this "
                           "loops the phrase you are in; drag the thin lane along the top "
                           "of the transport strip to mark a different one.");
    loopButton.setClickingTogglesState (true);
    loopButton.onClick = [this] { toggleLoop(); };
    addChildComponent (loopButton);

    //-------------------------------------------------------- transport strip
    transportBar.onSeek = [this] (double seconds)
    {
        // Scrubbing does NOT stop playback. Dropping into the middle of a
        // chorus and hearing it immediately is the entire point; making the
        // singer press play again after every seek would make the strip
        // something you use between takes rather than during one.
        seekSong (seconds);
    };

    transportBar.onLoopChanged = [this] (double start, double end)
    {
        setLoop (start, end, end > start);
    };

    //------------------------------------------------------- piano keyboard
    keyboard.onKeyPressed = [this] (int midi)
    {
        engine.getReferenceTone().strike (midi);

        // AND PIN A BAR THERE. Hearing the note is half the question; the other
        // half — "was that it?" — needed the singer to leave free play and hunt
        // the same note down in the Target box, which is three deliberate acts
        // to answer a question they had while their mouth was already open.
        //
        // Clicking the pinned key again clears it, so the gesture that puts the
        // bar up is the gesture that takes it down and there is no third
        // control to find.
        lane.setFreeSingTarget (lane.getFreeSingTarget() == midi ? -1 : midi);

        // The Target box follows, where the key is inside its range. The two
        // controls name the same thing and there is no reading of "the bar is
        // on C3 and the Target box says A2" that is not a bug — and it makes
        // "click the key, then turn Free Play off" leave the bar where it was
        // instead of throwing it somewhere the singer did not put it.
        if (midi >= kLowestSelectableNote && midi <= kHighestSelectableNote)
            if (auto* targetParam = engine.apvts.getParameter (AudioEngine::pidTargetNote))
                targetParam->setValueNotifyingHost (targetParam->convertTo0to1 ((float) midi));
    };

    // The keyboard shows the range the LANE is displaying (see the vblank), so a
    // scroll has to move the lane and let the keyboard follow. Moving the
    // keyboard on its own would put a key and the row it names on different
    // pixels, which is the one thing this pair exists not to do.
    keyboard.onScroll = [this] (int semitones)
    {
        lane.scrollView (semitones);
    };

    titleLabel.setText ("Free play", juce::dontSendNotification);
    titleLabel.setJustificationType (juce::Justification::centredLeft);
    addAndMakeVisible (titleLabel);

    headerStatus.setJustificationType (juce::Justification::centredRight);
    addAndMakeVisible (headerStatus);

    noteCaption.setText ("Target", juce::dontSendNotification);
    noteCaption.setJustificationType (juce::Justification::centredRight);
    addAndMakeVisible (noteCaption);

    // Populate BEFORE attaching: ComboBoxParameterAttachment maps the parameter
    // range linearly onto the item indices, so the item count must be final.
    for (int m = kLowestSelectableNote; m <= kHighestSelectableNote; ++m)
        noteSelector.addItem (juce::MidiMessage::getMidiNoteName (m, true, true, kOctaveNumberForMiddleC),
                              m - kLowestSelectableNote + 1);

    addAndMakeVisible (noteSelector);
    addAndMakeVisible (freeSingToggle);

    footerLabel.setJustificationType (juce::Justification::centredLeft);
    addAndMakeVisible (footerLabel);

    noteAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (
        engine.apvts, AudioEngine::pidTargetNote, noteSelector);

    freeSingAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (
        engine.apvts, AudioEngine::pidFreeSing, freeSingToggle);

    //------------------------------------------------------- student profiles
    // Configured and added LAST of the children so it paints over every
    // overlay: while the picker is up, nothing underneath is this student's
    // business yet.
    rangePrompt.setJustificationType (juce::Justification::centred);
    rangePrompt.setMinimumHorizontalScale (1.0f);
    rangePanel.addAndMakeVisible (rangePrompt);

    studentPicker.onStudentChosen = [this] (const juce::String& name)
    {
        studentPicker.setVisible (false);
        chooseStudent (name);
    };

    studentPicker.onSkip = [this]
    {
        studentPicker.setVisible (false);
        footerLabel.setText ("No student selected - settings will not be "
                               "remembered for anyone.",
                             juce::dontSendNotification);
    };

    addChildComponent (studentPicker);

    theme->addChangeListener (this);
    applyTheme();
    suppressToleranceSync = false;   // from here on, a theme.json save is a deliberate act

    // AFTER applyTheme() deliberately: the restored instrument decides the
    // analysis mode and the detector's search range, and neither the theme nor
    // the saved session should be allowed to leave the worker in voice mode
    // under a bassist.
    applyInstrument (settings->getInstrument());
    updateHeaderStatus();      // applyInstrument bails on an unknown stored name

    syncParametersToLane();

    applyNamingMode();

    engine.setGuiActive (true);

    setResizable (true, true);

    if (auto* c = getConstrainer())
        c->setMinimumSize (640, 360);

    setSize (960, 540);

    // Who is singing? Asked BEFORE the first vblank so every value the profile
    // carries lands before anything can be scored against stale numbers. A
    // returning student is applied straight away; a fresh install meets the
    // picker.
    if (settings->getStudentName().isNotEmpty())
        chooseStudent (settings->getStudentName());
    else
        showStudentPicker (true);

    // Constructed last, on purpose: everything it touches must already exist.
    vblank = juce::VBlankAttachment (this, [this] { onVBlank(); });
}

MainComponent::~MainComponent()
{
    vblank = {};                       // stop callbacks before anything is torn down
    preserveDraft();
    practiceAudio.onFinished = nullptr;
    practiceAudio.cancel();

    // Hand the window back its title bar and its old size. Kiosk mode belongs
    // to the Desktop, not to this editor, so leaving it set on the way out
    // would outlive the thing that offered a way back out of it.
    setFullScreen (false);

    if (auto* old = keyTarget.getComponent())
        old->removeKeyListener (this);

    keyTarget = nullptr;

    // Released here, not left to member order: every child holds a pointer to it
    // and Component's destructor dereferences that pointer.
    setLookAndFeel (nullptr);

    // The call-out does not own the panel it is showing, and the panel is about
    // to be destroyed. Closing it here rather than leaving it to member order
    // also cancels its modal state, which would otherwise outlive the window.
    levelsCallout.reset();
    howToCallout.reset();
    rangeCallout.reset();
    rangeStage = RangeStage::off;

    // The profile is the student's, and this is the last natural boundary at
    // which to write it.
    persistStudent();

    // Stop the import worker HERE rather than leaving it to member destruction
    // order. Its callbacks touch importOverlay and footerLabel, which are
    // declared after it and would therefore be destroyed first.
    importer.onProgress = nullptr;
    importer.onFinished = nullptr;
    importer.cancel();

    // A recording is owned by the PROCESSOR and would happily outlive this
    // window, which for a file being written is the wrong answer: closing the
    // editor is the user's way of saying they have finished.
    stopRecording();

    engine.getBackingPlayer().unload();
    practiceRender.reset();

    // The highway holds a pointer to the scorer, and both die with this object;
    // clear it anyway so a future reordering of members cannot leave the
    // renderer reading a destroyed scorer for one frame.
    highway.setScorer (nullptr);

    engine.setGuiActive (false);
    theme->removeChangeListener (this);

    settings->save();
}

//==============================================================================
void MainComponent::changeListenerCallback (juce::ChangeBroadcaster*)
{
    applyTheme();
}

void MainComponent::applyTheme()
{
    const auto& t = theme->get();

    lane.applyTheme();

    // Estimates arrive exactly one analysis hop apart (16000 / 128 = 125 Hz).
    // That rate is a property of the DSP, NOT of when the GUI happens to drain
    // the FIFO — deriving it from wall-clock deltas would make the filter's
    // cutoff jitter with frame timing.
    smoother.prepare (kAnalysisRate / (double) kChunkSize,
                      t.oneEuroMinCutoffHz,
                      t.oneEuroBeta,
                      t.oneEuroDerivCutoffHz);

    // The worker thread must not touch the Theme, so bridge the one value it
    // needs through an atomic on the engine.
    engine.setClarityThreshold (t.clarityThreshold);

    // The scoring median is a theme value too, and the same rule applies: the
    // scorer must never see an instantaneous pitch. See TakeScorer.h.
    scorer.setMedianMs (t.colourMedianMs);

    // theme.json is the live tuning surface for the tolerances, but the APVTS is
    // what gets saved with the session. Pushing on RELOAD only means: opening the
    // editor respects the saved session; saving theme.json deliberately retunes.
    if (! suppressToleranceSync)
    {
        if (auto* pf = engine.apvts.getParameter (AudioEngine::pidTFullCents))
            pf->setValueNotifyingHost (pf->convertTo0to1 (t.tFullCents));

        if (auto* pz = engine.apvts.getParameter (AudioEngine::pidTZeroCents))
            pz->setValueNotifyingHost (pz->convertTo0to1 (t.tZeroCents));
    }

    // The chrome's own colours are DERIVED from this palette at paint time, so
    // the only thing a reload has to do is refresh the handful of JUCE colour
    // ids that are read outside a draw call.
    lookAndFeel.refreshColours();

    const auto textColour = t.text;
    const auto dimColour  = t.textDim;

    titleLabel.setColour  (juce::Label::textColourId, textColour);
    headerStatus.setColour (juce::Label::textColourId, dimColour);
    noteCaption.setColour (juce::Label::textColourId, dimColour);
    footerLabel.setColour (juce::Label::textColourId, dimColour);

    // The latency call-out's captions. Without these they render in the default
    // LookAndFeel colour, which against this app's dark panel is close enough to
    // invisible that the two sliders would be unlabelled.
    outputLatencyCaption.setColour (juce::Label::textColourId, textColour);
    inputLatencyCaption.setColour (juce::Label::textColourId, textColour);
    latencyHint.setColour          (juce::Label::textColourId, dimColour);
    howToText.setColour (juce::TextEditor::textColourId, textColour);

    // FROM THE TYPE SCALE. A TextEditor takes its font from the LookAndFeel and
    // ours does not override getTextEditorFont, so this was rendering at JUCE's
    // default while every other word in the window scaled with the theme — and
    // the call-out sized itself off getTextHeight(), so the mismatch showed up
    // as a panel with a hand's width of empty space under the text.
    howToText.setFont (juce::Font (juce::FontOptions (t.uiFontPx)));
    howToText.applyFontToAllText (juce::Font (juce::FontOptions (t.uiFontPx)));

    howToTitle.setColour (juce::Label::textColourId, textColour);
    howToTitle.setFont (juce::Font (juce::FontOptions (t.uiTitleFontPx)));
    howToDiagram.repaint();
    latencyDriverButton.setColour  (juce::TextButton::textColourOffId, dimColour);

    freeSingToggle.setColour (juce::ToggleButton::textColourId, textColour);
    freeSingToggle.setColour (juce::ToggleButton::tickColourId, t.targetBarActive);

    for (auto* toggle : { &monitorToggle, &guideVocalToggle })
    {
        toggle->setColour (juce::ToggleButton::textColourId, textColour);
        toggle->setColour (juce::ToggleButton::tickColourId, t.targetBarActive);
    }

    noteSelector.setColour (juce::ComboBox::backgroundColourId, t.panel);
    noteSelector.setColour (juce::ComboBox::textColourId, textColour);
    noteSelector.setColour (juce::ComboBox::outlineColourId, t.gridLine);

    // EVERY button, not just the ones with something special to say. Any button
    // left out fell through to LookAndFeel_V4's own colour scheme — a grey the
    // palette does not contain and no preset can move, which is why the library
    // buttons sat at a different weight from the transport beside them.
    for (auto* button : { &loadChartButton, &exerciseButton, &playButton,
                          &restartButton, &rewindButton, &loopButton,
                          &levelsButton, &recordButton, &listenButton,
                          &reviewButton, &overflowButton, &latencyDriverButton })
    {
        button->setColour (juce::TextButton::buttonColourId, t.panel);
        button->setColour (juce::TextButton::textColourOffId, textColour);
        button->setColour (juce::TextButton::textColourOnId, readableOn (t.targetBarActive));
    }

    // RECEDING, NOT DISABLED. These four are chrome — you reach for them between
    // takes, not during one — so they sit back from the library buttons. Full
    // textDim is too far back now that every button also has a border: dim text
    // inside a drawn outline is the same picture as the 45% wash this class
    // paints a DISABLED control with, and "Levels" read as unavailable.
    const auto mutedColour = textColour.interpolatedWith (dimColour, 0.6f);

    for (auto* button : { &levelsButton, &overflowButton,
                          &restartButton, &rewindButton })
        button->setColour (juce::TextButton::textColourOffId, mutedColour);

    // Record is the only control here that writes a file while you are not
    // looking, so it is the only one that gets a colour of its own.
    recordButton.setColour (juce::TextButton::textColourOffId, t.traceOutOfTune);

    // Lit while a section is armed, so the one control that silently changes
    // what the transport does is never ambiguous about whether it is on.
    loopButton.setColour (juce::TextButton::buttonOnColourId, t.loopRegion);
    loopButton.setColour (juce::TextButton::textColourOnId, readableOn (t.loopRegion));

    importOverlay.applyTheme();
    reviewOverlay.applyTheme();
    rangeResult.applyTheme();
    editPanel.applyTheme();
    keyboard.applyTheme();
    transportBar.applyTheme();
    highway.applyTheme();
    lyricStrip.applyTheme();
    studentPicker.applyTheme();

    rangePrompt.setColour (juce::Label::textColourId, textColour);

    // FROM THE TYPE SCALE, NOT FROM THE BAND HEIGHT. Deriving the title's size
    // by subtracting 14 from the header height meant the type changed size
    // whenever the LAYOUT was nudged, which is backwards: the band exists to
    // hold the type, so the type is the number that gets chosen.
    titleLabel.setFont  (juce::Font (juce::FontOptions (t.uiTitleFontPx)));
    headerStatus.setFont (juce::Font (juce::FontOptions (t.uiFontPx)));
    footerLabel.setFont (juce::Font (juce::FontOptions (t.uiSmallFontPx)));
    noteCaption.setFont (juce::Font (juce::FontOptions (t.uiFontPx)));

    resized();
    repaint();
}

//==============================================================================
void MainComponent::paint (juce::Graphics& g)
{
    const auto& t = theme->get();

    g.fillAll (t.background);

    auto bounds = getLocalBounds();

    const auto controlsBand = controlsBandHeight();

    g.setColour (t.panel);
    g.fillRect (bounds.removeFromTop (controlsBand));
    g.fillRect (bounds.removeFromBottom (t.footerHeight));

    g.setColour (t.gridLine);
    g.fillRect (0, controlsBand, getWidth(), 1);
    g.fillRect (0, getHeight() - t.footerHeight - 1, getWidth(), 1);
}

bool MainComponent::usesTwoRows() const noexcept
{
    // One row is the normal case. The split only happens on a window too narrow
    // to hold the transport beside the library buttons — a clipped button is
    // unusable, and the singer would not find out until they reached for it.
    //
    // SCALED BY THE TYPE, because the row's contents are. 790 was measured at
    // 14 px; at Projection's 19 px the same controls need a third more width,
    // and a fixed threshold would keep them on one row until they overlapped.
    const auto& t = theme->get();
    const auto minWidth = juce::roundToInt ((float) kSingleRowMinWidth
                                              * juce::jmax (1.0f, t.uiFontPx / 14.0f));

    return inChartMode() && getWidth() < minWidth;
}

int MainComponent::controlsBandHeight() const noexcept
{
    const auto& t = theme->get();

    return t.headerHeight + t.controlsHeight + (usesTwoRows() ? t.controlsRow2Height : 0);
}

void MainComponent::resized()
{
    const auto& t = theme->get();

    auto bounds = getLocalBounds();

    // ONE SPACING UNIT, USED THROUGHOUT. `gap` separates two controls that
    // belong together, `group` separates two that do not, and `edge` is the
    // inset from the window. Before this they were 3, 4, 6, 8, 10 and 12 chosen
    // one at a time, which is why nothing on the bar lined up with anything
    // else on it.
    const int gap   = t.uiSpacingPx;
    const int group = t.uiSpacingPx * 3 / 2;
    const int edge  = t.uiSpacingPx * 5 / 4;

    // WIDTHS ARE MEASURED, NOT TABULATED.
    //
    // Every button here used to be a hand-picked pixel count that happened to
    // fit its label at 14 px type. The moment the type scale moved — Projection
    // is 19 px, High Contrast 16 — "Load chart..." became "Load cha..." and
    // "Free Play" became "Free P...", silently, in the two presets that exist
    // precisely because somebody could not read the small one.
    //
    // The tabulated number survives as a MINIMUM, which is what it was really
    // for: "|<" measures 12 px and needs 30 so it can be hit.
    const juce::Font uiFont { juce::FontOptions (t.uiFontPx) };

    const auto widthFor = [&] (const juce::Button& b, int minimum)
    {
        return juce::jmax (minimum,
                           juce::roundToInt (juce::GlyphArrangement::getStringWidth (
                               uiFont, b.getButtonText())) + gap * 2);
    };

    // A toggle also has to pay for its tick box and the gap after it — the same
    // geometry drawToggleButton lays out with.
    const auto toggleWidthFor = [&] (const juce::Button& b, int minimum)
    {
        return juce::jmax (minimum,
                           juce::roundToInt (juce::GlyphArrangement::getStringWidth (
                               uiFont, b.getButtonText()))
                             + juce::roundToInt (t.uiFontPx) + gap + gap / 2 + 6);
    };

    auto header = bounds.removeFromTop (t.headerHeight).reduced (edge, 2);

    // The status takes only what it needs, so a long song title keeps the rest
    // of the band instead of being ellipsised against a fixed split.
    const auto statusWidth = juce::jlimit (
        0, juce::jmax (0, header.getWidth() / 2),
        juce::roundToInt (juce::GlyphArrangement::getStringWidth (
            headerStatus.getFont(), headerStatus.getText())) + gap);

    headerStatus.setBounds (header.removeFromRight (statusWidth));
    titleLabel.setBounds (header.withTrimmedRight (gap));

    //-------------------------------------------------------------- row 1
    // Library at the left, overflow at the right, and — on a wide enough window
    // — everything else in between. What is NOT here is as deliberate as what
    // is: the free-sing controls are hidden in chart mode rather than greyed,
    // because a permanently disabled control is a permanent question ("what am I
    // doing wrong?") about something that is not available at all.
    auto row1 = bounds.removeFromTop (t.controlsHeight).reduced (edge, 3);

    auto row2 = usesTwoRows() ? bounds.removeFromTop (t.controlsRow2Height).reduced (edge, 3)
                              : juce::Rectangle<int>();

    loadChartButton.setBounds (row1.removeFromLeft (widthFor (loadChartButton, 98)));
    row1.removeFromLeft (gap);
    exerciseButton.setBounds (row1.removeFromLeft (widthFor (exerciseButton, 98)));

    overflowButton.setBounds (row1.removeFromRight (widthFor (overflowButton, 34)));
    row1.removeFromRight (gap);

    if (inChartMode())
    {
        // Transport, levels, recording and review. The row they land on is the
        // only difference between the wide and narrow layouts.
        auto& row = usesTwoRows() ? row2 : row1;

        if (! usesTwoRows())
            row.removeFromLeft (group);

        // The transport is ONE object made of four buttons, so its members sit
        // half a unit apart and the whole cluster is a unit from its neighbours.
        const int tight = juce::jmax (2, gap / 2);

        restartButton.setBounds (row.removeFromLeft (widthFor (restartButton, 30)));
        row.removeFromLeft (tight);

        // 40, not the 30 that fits "|<". JUCE indents button text by ~7 px each
        // side, and "<<" is wider than "|<" — at 30 px it silently ellipsised to
        // "...", which is the same glyph as the overflow menu two feet away.
        rewindButton.setBounds (row.removeFromLeft (widthFor (rewindButton, 40)));
        row.removeFromLeft (tight);
        playButton.setBounds (row.removeFromLeft (widthFor (playButton, 62)));
        row.removeFromLeft (gap);
        loopButton.setBounds (row.removeFromLeft (widthFor (loopButton, 56)));

        if (levelsButton.isVisible())
        {
            row.removeFromLeft (group);
            levelsButton.setBounds (row.removeFromLeft (widthFor (levelsButton, 64)));
        }

        // Take controls hug the right, so they stay in the same place whether or
        // not the Levels button is there.
        reviewButton.setBounds (row.removeFromRight (widthFor (reviewButton, 62)));
        row.removeFromRight (tight);
        listenButton.setBounds (row.removeFromRight (widthFor (listenButton, 58)));
        row.removeFromRight (tight);
        recordButton.setBounds (row.removeFromRight (widthFor (recordButton, 44)));
    }
    else
    {
        freeSingToggle.setBounds (row1.removeFromRight (toggleWidthFor (freeSingToggle, 100)));
        row1.removeFromRight (gap);
        noteSelector.setBounds (row1.removeFromRight (juce::jmax (86, juce::roundToInt (t.uiFontPx * 6.0f))));
        noteCaption.setBounds (row1.removeFromRight (
            juce::roundToInt (juce::GlyphArrangement::getStringWidth (uiFont, noteCaption.getText())) + gap));

        if (levelsButton.isVisible())
        {
            row1.removeFromLeft (group);
            levelsButton.setBounds (row1.removeFromLeft (widthFor (levelsButton, 64)));
        }
    }

    footerLabel.setBounds (bounds.removeFromBottom (t.footerHeight).reduced (edge, 2));

    // The chart editor sits at the very bottom, below the lyrics: it is a tool
    // panel, and putting it between the highway and the words would separate the
    // two things being sung from each other.
    if (inChartMode() && editMode)
    {
        const auto panelHeight = juce::jlimit (56, 76, bounds.getHeight() / 4);
        editPanel.setBounds (bounds.removeFromBottom (panelHeight));
    }
    else
    {
        editPanel.setBounds ({});
    }

    // The transport strip goes under the words rather than over them: it is
    // where you look BETWEEN attempts, and the lyrics are what you read DURING
    // one, so the thing being read while singing stays nearest the notes.
    if (inChartMode() && t.showTransportBar)
    {
        transportBar.setBounds (bounds.removeFromBottom (t.transportBarHeight));
        transportBar.setVisible (true);
    }
    else
    {
        transportBar.setBounds ({});
        transportBar.setVisible (false);
    }

    // The lyric strip sits BELOW the highway, in its own band. Taller than it
    // used to be on purpose: the words are read WHILE singing, and the highway
    // now carries per-note syllables too, so this strip is line-level CONTEXT —
    // big enough to take in without leaning in, not a footnote.
    if (inChartMode() && lyricStrip.hasAnyLyrics())
    {
        const auto stripHeight = juce::jlimit (36, 72, bounds.getHeight() / 7);
        lyricStrip.setBounds (bounds.removeFromBottom (stripHeight));
    }
    else
    {
        lyricStrip.setBounds ({});
    }

    // The keyboard comes off the LEFT of whatever the pitch view was going to
    // get, so the two end up with the same top and the same height — which is
    // what makes their identical yForMidi() land a key and its row on the same
    // pixels. Dropped entirely on a window too narrow to spare the width: a
    // 68 px reference against 120 px of highway is not a trade worth making.
    //
    // FREE SING ONLY. In free sing there is nothing on screen naming the pitch
    // you are on, so a keyboard is the reference. The moment a chart or an
    // exercise is loaded there is a bar to aim at, the bar carries its own note
    // name, and the gutter names every row — the keyboard is then a third copy
    // of the same information, charging 68 px of the scrolling view for it.
    if (! inChartMode() && t.showPianoKeyboard && bounds.getWidth() > t.pianoWidthPx * 4)
    {
        keyboard.setBounds (bounds.removeFromLeft (t.pianoWidthPx));
        keyboard.setVisible (true);
    }
    else
    {
        keyboard.setBounds ({});
        keyboard.setVisible (false);
    }

    // Belt and braces: the gutter names every row, and beside a keyboard that
    // would be a second column of note names an inch from the first. The
    // keyboard no longer appears in chart mode, so this is always on there.
    //
    // BOTH VIEWS, not just the highway. Free play is the only mode that shows
    // the keyboard, and free play is drawn by the LANE — so the one place the
    // duplication could actually happen was the one place that was not asking.
    highway.setGutterLabelsVisible (! keyboard.isVisible());
    lane.setGutterLabelsVisible (! keyboard.isVisible());

    lane.setBounds (bounds);
    highway.setBounds (bounds);

    // Over the whole playing area, including the lyric strip: nothing under it
    // is usable while a chart is being built.
    const auto overlayArea = getLocalBounds()
                               .withTrimmedTop (controlsBandHeight())
                               .withTrimmedBottom (t.footerHeight);

    importOverlay.setBounds (overlayArea);
    reviewOverlay.setBounds (overlayArea);
    rangeResult.setBounds (overlayArea);
    studentPicker.setBounds (getLocalBounds());
}

//==============================================================================
void MainComponent::syncParametersToLane()
{
    const auto readParam = [this] (const char* id, float fallback)
    {
        if (auto* raw = engine.apvts.getRawParameterValue (id))
            return raw->load (std::memory_order_relaxed);

        return fallback;
    };

    const auto tFull = readParam (AudioEngine::pidTFullCents, 25.0f);
    const auto tZero = readParam (AudioEngine::pidTZeroCents, 100.0f);

    lane.setTargetNote (juce::roundToInt (readParam (AudioEngine::pidTargetNote, 60.0f)));
    lane.setFreeSing   (readParam (AudioEngine::pidFreeSing, 1.0f) > 0.5f);
    lane.setTolerances (tFull, tZero);

    // The same two numbers the target bar's drawn height comes from. If these
    // ever diverged, "inside the bar" would stop meaning "full credit" — which
    // DESIGN.md section 7 calls the highest-value visual decision in the design.
    highway.setTolerances (tFull, tZero);
    scorer.setTolerances (tFull, tZero);
}

//==============================================================================
void MainComponent::onVBlank()
{
    // Cheap atomic loads; the lane setters early-out when nothing changed, so
    // polling here avoids an APVTS listener and its thread-affinity questions.
    syncParametersToLane();

    const double hostRate = engine.getHostSampleRate() > 0.0 ? engine.getHostSampleRate()
                                                                : 48000.0;

    const int n = engine.drainPitchEstimates (drainBuffer.data(), kDrainCapacity);

    for (int i = 0; i < n; ++i)
    {
        const auto& e = drainBuffer[(size_t) i];

        PitchLaneComponent::Sample s;
        s.timeSeconds = (double) e.hostSampleAtWindowCentre / hostRate;
        s.rawMidi     = e.fracMidi;
        s.clarity     = e.clarity;
        s.rmsDb       = e.rmsDb;

        //------------------------------------------------------------------
        // WHY THE 1-EURO FILTER RUNS HERE AND NOT ON THE WORKER THREAD.
        //
        // The shared PitchEstimate contract carries exactly one fracMidi field,
        // and DESIGN.md §6 requires BOTH signals downstream: the raw 125 Hz value
        // for the honest wobbling trail, and the smoothed value for the dot. The
        // published field therefore has to be the raw (post-median) value.
        //
        // Because we drain every estimate in order, and consecutive estimates are
        // always exactly one hop apart, the filter sees exactly the sequence it
        // would have seen on the worker thread. The output is identical; only the
        // thread it is computed on differs.
        //
        // Smoothing is done in the LOG domain (fractional MIDI), never in Hz —
        // smoothing in Hz makes high notes look jumpier than low notes for the
        // same cents error.
        //------------------------------------------------------------------
        if (std::isnan (e.fracMidi))
        {
            smoother.reset();
            s.smoothedMidi = e.fracMidi;
        }
        else
        {
            s.smoothedMidi = smoother.process (e.fracMidi);
        }

        lane.pushSample (s);

        if (inChartMode())
        {
            NoteHighwayComponent::Sample hs;
            // STREAM time, deliberately NOT converted to chart time here. The
            // highway maps it per frame via setClock(), so the mic trace stays
            // correct whether the chart clock is running, paused, seeked, or
            // driven by the backing track.
            hs.timeSeconds  = s.timeSeconds;
            hs.rawMidi      = s.rawMidi;
            hs.smoothedMidi = s.smoothedMidi;
            hs.clarity      = s.clarity;
            hs.rmsDb        = s.rmsDb;
            highway.pushSample (hs);
        }

        lastEstimateTime = s.timeSeconds;
        haveLastEstimate = true;
        newestSmoothedMidi = s.smoothedMidi;

        updateRangeFinder (s.smoothedMidi, s.clarity, s.timeSeconds);
    }

    // The keyboard's marker is the TRUE pitch, straight off the newest estimate,
    // not the lane's octave-folded readout. The lane folds because a bass
    // singing the melody an octave down must still see the trace on the bar; the
    // keyboard's whole question is "which key am I on", and folding it would
    // point at a key the singer is demonstrably not singing.
    //
    // Only ever visible beside the free-sing lane (see resized()), so the lane
    // is the only view it has to agree with.
    if (keyboard.isVisible())
    {
        if (n > 0)
            keyboard.setSungMidi (newestSmoothedMidi);

        keyboard.setViewRange (lane.getViewLowMidi(), lane.getViewHighMidi());
        keyboard.setTargetMidi (lane.getTargetNote());
    }

    if (inChartMode())
    {
        // Animation is stepped off the STREAM clock too, so a stalled audio
        // device freezes the highway rather than letting it slide away from the
        // pitch data.
        const auto dt = juce::jlimit (0.0, 0.25, lastEstimateTime - lastAnimationStream);
        lastAnimationStream = lastEstimateTime;

        // Re-anchor before mapping samples on the first frame after count-in.
        const bool countNow = engine.getBackingPlayer().isCountingIn();
        if (countingIn && ! countNow)
            songAnchorStream = lastEstimateTime - pausedChartTime / practiceSpeed;
        countingIn = countNow;

        // Tie the two clocks together for this frame.
        //
        // The newest estimate describes the CENTRE of its analysis window, so
        // the audio it summarises is already ~32 ms old (1024/2 samples at
        // 16 kHz). Treating "now" as that centre would pin the trace's leading
        // edge exactly on the now-line and erase the deliberate trailing tail
        // that makes the analysis lag read as natural rather than as lag.
        constexpr double kWindowCentreLag = (double) (kAnalysisWindow / 2) / kAnalysisRate;

        // LATENCY COMPENSATION, and the two halves do different jobs.
        //
        // The mapping this sets up is
        //     chartTime = chartNow + (sampleStreamTime - streamNow) * practiceSpeed
        //
        // OUTPUT latency comes off chartNow, so the whole timeline — the
        // now-line the singer watches AND every mic sample mapped through it —
        // slides back to what is actually in the headphones.
        //
        // INPUT latency goes ONTO streamNow, which moves the mic samples
        // without moving the now-line. Raising streamNow maps a sample earlier
        // in chart time, which is correct: a sample stamped at time s was sung
        // before that, by however long the capture path took. It is the same
        // lever kWindowCentreLag already pulls, for the same reason.
        //
        // Together the microphone shifts by the full ROUND TRIP while the
        // highway shifts by the output leg alone — which is the honest answer,
        // because a sung note is late by both legs: the cue that prompted it
        // arrived late, and the reply took time to come back.
        highway.setClock (lastEstimateTime + kWindowCentreLag + inputLatencySeconds,
                          perceivedChartTime(), practiceSpeed);
        highway.tickAnimation (dt);

        //------------------------------------------------------------------
        // Scoring. Fed AFTER setClock, because the stream -> chart mapping for
        // this frame is what turns a microphone timestamp into a position in the
        // song. Only while actually playing, and never during listen-back: the
        // mic is then hearing a room with a recording in it, and crediting that
        // to the singer would report a performance nobody gave.
        //------------------------------------------------------------------
        if (songPlaying && ! listeningBack && ! countNow)
        {
            for (int i = 0; i < n; ++i)
            {
                const auto streamTime = (double) drainBuffer[(size_t) i].hostSampleAtWindowCentre
                                          / hostRate;

                scorer.feed (highway.chartTimeFor (streamTime),
                             drainBuffer[(size_t) i].fracMidi);
            }

            if (n > 0)
                reviewButton.setEnabled (scorer.hasAnyData());
        }

        if (lyricStrip.hasAnyLyrics())
        {
            // Perceived, not raw: the words have to change when the singer HEARS
            // the line change, or they are reading ahead of the music.
            lyricStrip.setNowTime (perceivedChartTime());
            lyricStrip.repaint();
        }

        // Hand the detector the note to constrain its octave search around.
        const auto target = highway.getTargetMidi();
        engine.setChartTargetMidi (target >= 0 ? (float) target : -1.0f);

        if (n > 0 || songPlaying)
            highway.repaint();

        transportBar.setPosition (currentChartTime());

        //------------------------------------------------------------------
        // LOOPING, then END OF TAKE — in that order, and they are exclusive.
        //
        // A loop is an explicit "I am drilling this section", and a section
        // ending is not a performance ending: popping the review screen up in
        // the middle of the fourth pass at a bridge would interrupt exactly the
        // activity the loop was armed for. So while a loop is armed the song
        // never finishes by itself; the singer disarms it or presses Review.
        //------------------------------------------------------------------
        if (songPlaying && loopEnabled && loopEndSeconds > loopStartSeconds)
        {
            applyLoopWrap();
        }
        else if (songPlaying)
        {
            const auto& backing = engine.getBackingPlayer();

            if (backing.hasFinished())
            {
                endTake (true);
            }
            else if (! backing.ownsClock()
                     && currentChartTime() > chart->getDurationSeconds())
            {
                // An a cappella chart has no transport to run out, so the chart's
                // own duration is the end. Without this the song never finishes
                // and the review never appears.
                endTake (true);
            }
        }
    }
    else if (n > 0)
    {
        lane.setNowTime (lastEstimateTime);

        // Repaint the LANE ONLY. The header, controls and footer are separate
        // components and are left alone.
        lane.repaint();
    }

    const auto now = juce::Time::getMillisecondCounter();

    if (now - lastFooterUpdateMs >= kFooterIntervalMs)
    {
        lastFooterUpdateMs = now;
        updateFooter();
    }
}

//==============================================================================
void MainComponent::updateHeaderStatus()
{
    // Instrument first: it is the one that changes what the ANALYSIS does — the
    // detector's search range, pitch versus onset, the scoring tolerances — so
    // it is the one whose absence from the window was actually costing
    // something. The student is context for whose numbers these are.
    juce::String text = profile->name;

    if (haveStudent && student.name.isNotEmpty())
        text << "   \xc2\xb7   " << student.name;

    if (text == headerStatus.getText())
        return;

    headerStatus.setText (text, juce::dontSendNotification);
    resized();                 // the status sizes itself to its own text
}

void MainComponent::updateFooter()
{
    const auto r = lane.getReadout();

    juce::String text;

    if (r.voiced)
    {
        const int cents = juce::roundToInt (r.cents);
        text << (cents > 0 ? "+" : "") << cents << " cents";
    }
    else
    {
        text << "--- cents";
    }

    text << "   |   clarity " << juce::String (r.clarity, 2)
         << "   |   level "   << juce::String (juce::jmax (-99.0f, r.rmsDb), 1) << " dB";

    if (r.voiced && r.octaveOffset != 0)
        text << "   |   " << (r.octaveOffset > 0 ? "+" : "") << r.octaveOffset << " octave";

    // The pinned free-sing note, and how to get rid of it. Said HERE rather than
    // in a tooltip because it is the only line on screen that is always visible
    // in free play, and a bar the singer cannot explain is a bar they will
    // assume is broken.
    if (const auto pinned = lane.getFreeSingTarget(); ! inChartMode() && pinned >= 0)
        text << "   |   aiming at "
             << juce::MidiMessage::getMidiNoteName (pinned, true, true, kOctaveNumberForMiddleC)
             << " - click that key again to clear";

    // The backing track IS the transport — the same clock getBackingPlayer() and
    // currentChartTime() run off. Free sing has no transport at all, so say
    // nothing rather than invent one: this line once read "stopped @ 120.0 bpm"
    // permanently, right through actual playback, because it printed a snapshot
    // that was never filled in.
    if (const auto& backing = engine.getBackingPlayer(); backing.ownsClock())
    {
        const auto clock = [] (double seconds)
        {
            const auto total = juce::jmax (0, juce::roundToInt (seconds));
            return juce::String (total / 60) + ":"
                     + juce::String (total % 60).paddedLeft ('0', 2);
        };

        text << "   |   " << (backing.isPlaying() ? "playing" : "stopped")
             << " " << clock (backing.getPositionSeconds())
             << " / " << clock (juce::jmax (backing.getLengthSeconds(),
                                            inChartMode() ? chart->getDurationSeconds()
                                                          : 0.0));
    }

    //---------------------------------------------------------- take state
    // Recording and listen-back both change what the numbers on screen MEAN, so
    // neither may be silent.
    if (const auto& recorder = engine.getTakeRecorder(); recorder.isRecording())
    {
        text << "   |   RECORDING " << juce::String (recorder.getRecordedSeconds(), 1) << " s";

        if (recorder.hadDropout())
            text << " (dropped samples - disk too slow)";
    }
    else if (listeningBack)
    {
        text << "   |   listening back: " << engine.getBackingPlayer().getTakeName()
             << " (not scoring)";
    }

    if (practiceAudio.isBusy())
        text << "   |   Preparing practice audio...";
    else if (inChartMode())
    {
        text << "   |   " << juce::roundToInt (practiceSpeed * 100.0) << "% speed";
        if (chart->getPracticeTransposition() != 0)
            text << "   |   transpose " << chart->getPracticeTransposition() << " semitones";
        if (engine.getBackingPlayer().isCountingIn())
            text << "   |   Count in: " << engine.getBackingPlayer().getCountInBeatsRemaining();
    }

    if (inChartMode() && chart->isModified())
        text << "   |   chart edited, not saved";

    if (theme->hasParseError())
        text << "   |   theme.json: parse error, using last good values";

    // The way out, for as long as there is no title bar to close. Cheap to say
    // and impossible to have needed and not found.
    if (isFullScreen())
        text << "   |   full screen - F11 or Esc to leave";

    if (text != footerLabel.getText())
        footerLabel.setText (text, juce::dontSendNotification);
}

//==============================================================================
// M3 — chart mode
//==============================================================================

void MainComponent::pushGuideVocalGain()
{
    const auto db = (float) guideVocalLevel.getValue();
    const auto gain = guideVocalToggle.getToggleState()
                        ? juce::Decibels::decibelsToGain (db, -40.0f)
                        : 0.0f;

    engine.getBackingPlayer().setReferenceGain (gain);
}

void MainComponent::pushMonitorLevel()
{
    const auto on = monitorToggle.getToggleState();

    engine.setMonitorMic (on);
    engine.setMonitorGainDb ((float) monitorLevel.getValue());

    // Persisted because it depends on the singer's headphones and interface
    // gain, not on the song — so it is the same next time they open the app.
    settings->setMonitorEnabled (on);
    settings->setMonitorGainDb ((float) monitorLevel.getValue());

    // The slider stays live whether or not monitoring is on, so the level can be
    // set to something safe BEFORE unmuting a microphone into headphones.
}

double MainComponent::currentChartTime() const noexcept
{
    // When a transport is loaded it IS the clock, because the singer syncs to
    // what they HEAR. Running the highway off a different clock than the audio
    // would let the two drift apart, which is exactly the failure the whole
    // timestamping design exists to prevent.
    auto& backing = engine.getBackingPlayer();

    if (backing.ownsClock())
        return backing.getPositionSeconds();

    // No transport: fall back to the audio-stream clock.
    return songPlaying && ! backing.isCountingIn()
        ? (lastEstimateTime - songAnchorStream) * practiceSpeed : pausedChartTime;
}

double MainComponent::perceivedChartTime() const noexcept
{
    // Not clamped at zero. A negative value early in a song is CORRECT — with a
    // 200 ms offset the first 200 ms of the file has been written to the device
    // but not yet heard, and clamping would park the now-line while the audio
    // ran on, putting the highway ahead of the music at exactly the moment the
    // singer is trying to find the first entry.
    return currentChartTime() - outputLatencySeconds * practiceSpeed;
}

void MainComponent::setSongPlaying (bool shouldPlay)
{
    if (shouldPlay == songPlaying || ! inChartMode() || (shouldPlay && practiceAudio.isBusy()))
        return;

    auto& backing = engine.getBackingPlayer();

    if (shouldPlay)
    {
        // Starting again after the song ran out is a NEW TAKE, not a resumption
        // of the old one. BackingPlayer::start() rewinds the audio in that case,
        // so without this the scores of the previous attempt would be carried
        // into a run that begins at zero.
        if (backing.hasFinished() || reviewShownForTake)
            seekSong (0.0);

        // Singing again is what discards the previous take's review — not
        // listening back to it, and not seeking around inside it.
        if (! listeningBack)
        {
            haveLastTakeSummary = false;
            summaryTakeFile = {};
            reviewButton.setEnabled (false);
        }

        // Re-anchor so the chart resumes exactly where it paused.
        songAnchorStream = lastEstimateTime - pausedChartTime / practiceSpeed;
        songPlaying = true;

        backing.start (listeningBack || engine.getTakeRecorder().isRecording() ? 0 : countInBeats,
                       countInBpm());
        countingIn = backing.isCountingIn();
    }
    else
    {
        stopRecording();
        pausedChartTime = currentChartTime();
        songPlaying = false;

        backing.stop();
    }

    playButton.setButtonText (songPlaying ? "Pause" : "Play");
}

void MainComponent::seekSong (double chartSeconds)
{
    if (! inChartMode() || practiceAudio.isBusy())
        return;

    // A WAV has one continuous timeline. Finish it before a seek or loop wrap.
    stopRecording();
    pausedChartTime  = juce::jmax (0.0, chartSeconds);
    songAnchorStream = lastEstimateTime - pausedChartTime / practiceSpeed;

    engine.getBackingPlayer().setPosition (pausedChartTime);

    // A seek starts a new take. A score stitched together from two different
    // attempts at the same song describes a performance that never happened, and
    // there is no honest way to merge them.
    //
    // The RETAINED summary of the finished take deliberately survives this: the
    // review of what you just sang must not disappear because you rewound to try
    // it again. It is discarded when the new take actually starts.
    scorer.reset();
    reviewShownForTake = false;
    reviewButton.setEnabled (haveLastTakeSummary);

    highway.clearHistory();

    // Perceived, to match what the next vblank's setClock will put here. Using
    // the raw seek target instead would show the offset as a visible jump the
    // instant playback started.
    highway.setNowTime (pausedChartTime - outputLatencySeconds * practiceSpeed);
    highway.repaint();
}

//==============================================================================
// Scrubbing and section looping
//==============================================================================
void MainComponent::setLoop (double startSeconds, double endSeconds, bool enabled)
{
    loopStartSeconds = juce::jmax (0.0, startSeconds);
    loopEndSeconds   = juce::jmax (0.0, endSeconds);
    loopEnabled      = enabled && loopEndSeconds > loopStartSeconds;

    transportBar.setLoop (loopStartSeconds, loopEndSeconds, loopEnabled);
    loopButton.setToggleState (loopEnabled, juce::dontSendNotification);
}

bool MainComponent::phraseRangeAt (double t, double& start, double& end) const
{
    if (! inChartMode())
        return false;

    const auto index = chart->phraseIndexAt (t);

    if (index >= 0)
    {
        const auto& phrase = chart->getPhrases()[(size_t) index];
        start = phrase.startSeconds - kLoopLeadInSeconds;
        end   = phrase.endSeconds;
    }
    else
    {
        // No phrases, or a gap between them. A fixed window round the playhead
        // is still a section, and refusing to loop because the importer found
        // no phrase boundary would make the button dead on every exercise.
        start = t - kLoopFallbackBefore;
        end   = t + kLoopFallbackAfter;
    }

    start = juce::jmax (0.0, start);
    end   = juce::jmin (end, juce::jmax (chart->getDurationSeconds(),
                                          engine.getBackingPlayer().getLengthSeconds()));

    return end > start;
}

void MainComponent::toggleLoop()
{
    if (! inChartMode())
    {
        loopButton.setToggleState (false, juce::dontSendNotification);
        return;
    }

    // The button's own toggle has already flipped by the time this runs.
    const bool wantOn = loopButton.getToggleState();

    if (! wantOn)
    {
        // Disable, but KEEP the region. Turning looping off to run the whole
        // song and then wanting the same section back again is the normal
        // rhythm of practising, and re-marking it every time is the sort of
        // small tax that stops a feature being used.
        setLoop (loopStartSeconds, loopEndSeconds, false);
        return;
    }

    if (loopEndSeconds > loopStartSeconds)
    {
        setLoop (loopStartSeconds, loopEndSeconds, true);
        return;
    }

    double start = 0.0, end = 0.0;

    if (! phraseRangeAt (currentChartTime(), start, end))
    {
        loopButton.setToggleState (false, juce::dontSendNotification);
        return;
    }

    setLoop (start, end, true);
}

bool MainComponent::applyLoopWrap()
{
    if (! loopEnabled || loopEndSeconds <= loopStartSeconds)
        return false;

    // hasFinished() as well as the time test, because a chart can be LONGER than
    // the audio behind it — the last note of an a cappella tail, an importer
    // that rounded up. A loop ending inside that gap would never be reached by
    // a transport that had already stopped, and the song would sit silently at
    // the end forever with Loop still lit.
    if (currentChartTime() < loopEndSeconds
        && ! engine.getBackingPlayer().hasFinished())
        return false;

    seekSong (loopStartSeconds);
    engine.getBackingPlayer().start (countInBeats, countInBpm());
    countingIn = engine.getBackingPlayer().isCountingIn();
    return true;
}

void MainComponent::rewind()
{
    if (! inChartMode())
        return;

    const auto floorSeconds = loopEnabled && loopEndSeconds > loopStartSeconds
                                ? loopStartSeconds : 0.0;

    seekSong (juce::jmax (floorSeconds, currentChartTime() - kRewindSeconds));
}

//==============================================================================
// Full screen
//==============================================================================
void MainComponent::parentHierarchyChanged()
{
    attachKeyListener();
}

void MainComponent::attachKeyListener()
{
    auto* top = getTopLevelComponent();

    if (top == keyTarget.getComponent())
        return;

    if (auto* old = keyTarget.getComponent())
        old->removeKeyListener (this);

    keyTarget = top != this ? top : nullptr;

    if (auto* now = keyTarget.getComponent())
        now->addKeyListener (this);
}

bool MainComponent::isFullScreen() const noexcept
{
    auto* kiosk = juce::Desktop::getInstance().getKioskModeComponent();

    return kiosk != nullptr && kiosk == getTopLevelComponent();
}

void MainComponent::setFullScreen (bool shouldBeFullScreen)
{
    auto& desktop = juce::Desktop::getInstance();
    auto* top  = getTopLevelComponent();
    auto* peer = top != nullptr ? juce::ComponentPeer::getPeerFor (top) : nullptr;

    // Only a component that already has a peer can go full screen, and the
    // editor itself never does — it is a child of the wrapper's window. A build
    // where that is not true (the offscreen render tests) must do nothing here
    // rather than assert its way out of a unit test.
    if (top == nullptr || top == this || peer == nullptr)
        return;

    if (shouldBeFullScreen)
    {
        if (isFullScreen())
            return;

        // Remembered before anything moves. Kiosk mode keeps its own copy of
        // this and restores it on the way out, but the restore is the half of
        // the round trip that historically did not survive contact with a
        // window manager, so the way back is not left to somebody else.
        windowedBounds = top->getBounds();

        // false == no menu bar and no dock. The one control that disappears
        // with them is the close button, which is why Escape and F11 both come
        // back out and why updateFooter() says so for as long as this lasts.
        desktop.setKioskModeComponent (top, false);

        // AND THEN TELL THE WINDOW MANAGER. Kiosk mode only resizes the window
        // (see NativeFullScreen.h); asking for the WM's own full-screen state
        // is what puts the app above a panel or a dock, and — because the
        // request is symmetrical — is what makes leaving possible at all.
        NativeFullScreen::setState (peer->getNativeHandle(), true);
        return;
    }

    if (! isFullScreen())
        return;

    // THE WINDOW MANAGER FIRST, and the order is the entire bug. While the
    // full-screen state is set the WM refuses every resize request, so clearing
    // kiosk mode before clearing that state leaves a window stuck at display
    // size with its title bar back — which is exactly what happened.
    NativeFullScreen::setState (peer->getNativeHandle(), false);

    desktop.setKioskModeComponent (nullptr);

    // Belt and braces: kiosk mode has already asked for the old bounds, and
    // asking again costs nothing and covers the case where its own snapshot was
    // taken after something else had already moved the window.
    if (! windowedBounds.isEmpty())
        top->setBounds (windowedBounds);
}

bool MainComponent::keyPressed (const juce::KeyPress& key, juce::Component* origin)
{
    if (editMode && key.getModifiers().isCommandDown())
    {
        bool editingText = false;
        for (auto* c = origin; c != nullptr; c = c->getParentComponent())
            editingText = editingText || dynamic_cast<juce::TextEditor*> (c) != nullptr;
        const auto code = key.getKeyCode();
        if (code == 'S') { saveChart(); return true; }
        if (! editingText && code == 'Z')
        {
            if (key.getModifiers().isShiftDown()) editPanel.redo();
            else editPanel.undo();
            return true;
        }
        if (! editingText && code == 'Y') { editPanel.redo(); return true; }
    }
    if (key == juce::KeyPress::F11Key)
    {
        toggleFullScreen();
        return true;
    }

    // Escape is only ours while there is something to escape FROM. Claiming it
    // unconditionally would take it away from every text field and call-out in
    // the window, all of which reach this listener first but none of which
    // would ever get it back if the answer here were always "used".
    if (key == juce::KeyPress::escapeKey && isFullScreen())
    {
        setFullScreen (false);
        return true;
    }

    return false;
}

//==============================================================================
// Controls that are not on the toolbar
//==============================================================================
void MainComponent::showOverflowMenu()
{
    juce::PopupMenu menu;
    // EXPLICITLY. A PopupMenu does NOT inherit the LookAndFeel of the component
    // it is anchored to: PopupMenu::MenuWindow asks findLookAndFeel(), which for
    // a top-level menu returns only what PopupMenu::setLookAndFeel() was given,
    // and falls back to the process default otherwise. Without this line every
    // menu in the app — including the whole exercise library — was drawn by a
    // stock LookAndFeel_V4 while the toolbar behind it was drawn by ours.
    // (Submenus inherit from their parent window, so the top level is enough.)
    menu.setLookAndFeel (&lookAndFeel);

    menu.addItem (1, "Add song...", ! importer.isBusy());
    menu.addItem (15, "Recover edited chart...", ! drafts.list().isEmpty());

    if (inChartMode())
        menu.addItem (2, "Edit chart", true, editMode);

    if (inChartMode())
    {
        juce::PopupMenu speeds, keys, count;
        const double rates[] = { 0.5, 0.75, 0.9, 1.0, 1.1, 1.25, 1.5 };
        for (int i = 0; i < 7; ++i)
            speeds.addItem (100 + i, juce::String (juce::roundToInt (rates[i] * 100.0)) + "%",
                            ! practiceAudio.isBusy(), practiceSpeed == rates[i]);
        for (int shift = -12; shift <= 12; ++shift)
            keys.addItem (200 + shift + 12, shift == 0 ? "Original key" :
                (shift > 0 ? "+" : "") + juce::String (shift) + " semitones",
                ! practiceAudio.isBusy(), chart->getPracticeTransposition() == shift);
        const int beats[] = { 0, 2, 4, 8 };
        for (int i = 0; i < 4; ++i)
            count.addItem (300 + i, beats[i] == 0 ? "Off" : juce::String (beats[i]) + " beats",
                           true, countInBeats == beats[i]);
        menu.addSubMenu ("Playback speed", speeds);
        menu.addSubMenu ("Transpose", keys);
        menu.addSubMenu ("Count in (" + juce::String (countInBpm(), 0) + " bpm)", count);
    }

    if (chartIsExercise)
        menu.addItem (6, "How to play this exercise");

    menu.addSeparator();
    menu.addItem (13, "Full screen   (F11)", true, isFullScreen());
    menu.addItem (3, "Latency...");
    menu.addItem (5, "Theme...");
    menu.addItem (4, "Edit theme file...");

    // Per-student tools. The range finder is free-play only: mid-song it would
    // be fighting a chart for the singer's attention and the detector's output.
    menu.addSeparator();
    menu.addItem (7, "Find my singing range...",
                  ! inChartMode() && profile->pitched,
                  rangeStage != RangeStage::off);

    // Only once there is one. An item that opens an empty screen is worse than
    // an item that is not there, because the empty screen has to be explained.
    if (haveStudent && student.rangeKnown)
        menu.addItem (14, "My singing range and voice type");

    juce::PopupMenu naming;
    naming.addItem (10, "Letter names  (C D E)",  true,
                    settings->getNoteNamingMode() == (int) NoteNamingMode::letters);
    naming.addItem (11, "Solfege  (do re mi)",   true,
                    settings->getNoteNamingMode() == (int) NoteNamingMode::solfege);
    naming.addItem (12, "Nashville numbers  (1 3 5)", true,
                    settings->getNoteNamingMode() == (int) NoteNamingMode::nashville);
    menu.addSubMenu ("Note names", naming);

    menu.addSeparator();
    menu.addItem (8, "Switch student...");
    menu.addItem (9, "Show my take history", haveStudent);

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (overflowButton),
                        [this] (int result)
                        {
                            if (result >= 100 && result <= 106 && chart != nullptr)
                            {
                                const double rates[] = { 0.5, 0.75, 0.9, 1.0, 1.1, 1.25, 1.5 };
                                changePracticeSettings (rates[result - 100], chart->getPracticeTransposition());
                            }
                            else if (result >= 200 && result <= 224)
                            {
                                setEditMode (false);
                                changePracticeSettings (practiceSpeed, result - 212);
                            }
                            else if (result >= 300 && result <= 303)
                            {
                                const int beats[] = { 0, 2, 4, 8 };
                                countInBeats = beats[result - 300];
                            }
                            else if (result == 15)
                            {
                                showDraftMenu();
                            }
                            else if (result == 1)
                            {
                                openAudioChooser();
                            }
                            else if (result == 2)
                            {
                                setEditMode (! editMode);
                            }
                            else if (result == 3)
                            {
                                showLatencyPanel();
                            }
                            else if (result == 4)
                            {
                                const auto f = Theme::getThemeFile();

                                if (f.existsAsFile())
                                    f.revealToUser();
                                else
                                    f.getParentDirectory().revealToUser();
                            }
                            else if (result == 5)
                            {
                                showThemeMenu();
                            }
                            else if (result == 6)
                            {
                                showExerciseHowTo();
                            }
                            else if (result == 7)
                            {
                                beginRangeFinder();
                            }
                            else if (result == 8)
                            {
                                showStudentPicker (false);
                            }
                            else if (result == 9)
                            {
                                StudentProfiles::directory().revealToUser();
                            }
                            else if (result == 13)
                            {
                                toggleFullScreen();
                            }
                            else if (result == 14)
                            {
                                showRangeResult();
                            }
                            else if (result >= 10 && result <= 12)
                            {
                                settings->setNoteNamingMode (result - 10);
                                applyNamingMode();

                                // The loaded exercise's syllables were baked at
                                // generation time in the previous vocabulary.
                                if (chartIsExercise
                                    && belongsToCurrentInstrument (exerciseSpec.kind))
                                    regenerateCurrentExercise();
                            }
                        });
}

void MainComponent::showThemeMenu()
{
    const auto names = Theme::getPresetNames();
    const auto active = theme->getPresetName();

    juce::PopupMenu menu;
    // EXPLICITLY. A PopupMenu does NOT inherit the LookAndFeel of the component
    // it is anchored to: PopupMenu::MenuWindow asks findLookAndFeel(), which for
    // a top-level menu returns only what PopupMenu::setLookAndFeel() was given,
    // and falls back to the process default otherwise. Without this line every
    // menu in the app — including the whole exercise library — was drawn by a
    // stock LookAndFeel_V4 while the toolbar behind it was drawn by ours.
    // (Submenus inherit from their parent window, so the top level is enough.)
    menu.setLookAndFeel (&lookAndFeel);

    for (int i = 0; i < names.size(); ++i)
        menu.addItem (i + 1, names[i], true, names[i] == active);

    menu.addSeparator();

    // Said out loud rather than discovered afterwards: theme.json is the live
    // tuning surface and a preset REPLACES it. Someone who has spent an evening
    // nudging colours in that file deserves to be told before, not after.
    menu.addSectionHeader ("Picking a theme rewrites theme.json");

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (overflowButton),
                        [this, names] (int result)
                        {
                            if (result <= 0 || result > names.size())
                                return;

                            const auto name = names[result - 1];

                            if (theme->applyPreset (name))
                                footerLabel.setText ("Theme: " + name,
                                                     juce::dontSendNotification);
                            else
                                footerLabel.setText ("Could not write "
                                                       + Theme::getThemeFile().getFullPathName(),
                                                     juce::dontSendNotification);
                        });
}

int MainComponent::levelsLabelColumnWidth() const
{
    //--------------------------------------------------------------------------
    // MEASURED, NOT TABULATED — the same lesson resized() already learned about
    // the toolbar, arrived at again one panel later.
    //
    // 74 px did not fit "Monitor" in ANY theme, including the 14 px default:
    // the tick box and its gap eat a third of the column before a letter is
    // drawn. drawToggleButton asks for one line with no horizontal squash, and
    // GlyphArrangement ELLIPSISES rather than shrinking when it is given both —
    // so the word came out as "Mo...", silently, on the panel whose whole job
    // is to say which of the two sliders is which.
    //
    // The bill is the tick box, the gap after it, and the widest of the labels —
    // both rows share one column so the two sliders start in the same place.
    //--------------------------------------------------------------------------
    const auto& t = theme->get();
    const juce::Font uiFont { juce::FontOptions (t.uiFontPx) };

    // The geometry drawToggleButton lays the tick box out with, for a row of
    // kLevelsRowHeight.
    const auto boxWidth = juce::jmin (kLevelsRowHeight - 4, juce::roundToInt (t.uiFontPx) + 3);
    const auto textLeft = 1 + boxWidth + t.uiSpacingPx / 2 + 2;

    auto widest = 0;

    for (auto* toggle : { &monitorToggle, &guideVocalToggle })
        widest = juce::jmax (widest,
                             juce::roundToInt (juce::GlyphArrangement::getStringWidth (
                                 uiFont, toggle->getButtonText())));

    return juce::jmax (74, textLeft + widest + t.uiSpacingPx);
}

void MainComponent::layoutLevelsPanel()
{
    constexpr int kGap = 6;

    const auto labelWidth = levelsLabelColumnWidth();

    auto area = levelsPanel.getLocalBounds().reduced (8);

    if (monitorToggle.isVisible())
    {
        auto row = area.removeFromTop (kLevelsRowHeight);
        monitorToggle.setBounds (row.removeFromLeft (labelWidth));
        monitorLevel.setBounds (row);
        area.removeFromTop (kGap);
    }

    if (guideVocalToggle.isVisible())
    {
        auto row = area.removeFromTop (kLevelsRowHeight);
        guideVocalToggle.setBounds (row.removeFromLeft (labelWidth));
        guideVocalLevel.setBounds (row);
    }
}

void MainComponent::showLevelsPanel()
{
    const auto rows = (monitorToggle.isVisible() ? 1 : 0)
                        + (guideVocalToggle.isVisible() ? 1 : 0);

    if (rows == 0)
        return;

    // The panel GROWS by whatever the words need, rather than the slider paying
    // for them: a slider is a thing you aim at, and 266 px is what it was aimed
    // at with.
    constexpr int kSliderWidth = 266;

    levelsPanel.setSize (16 + levelsLabelColumnWidth() + kSliderWidth,
                         16 + rows * kLevelsRowHeight + (rows > 1 ? 6 : 0));
    layoutLevelsPanel();

    showCallout (levelsPanel, levelsButton, levelsCallout);
}

void MainComponent::showCallout (juce::Component& panel, const juce::Component& anchor,
                                 std::unique_ptr<juce::CallOutBox>& slot)
{
    showCalloutAt (panel, anchor.getBounds(), slot);
}

void MainComponent::showCentredCallout (juce::Component& panel,
                                        std::unique_ptr<juce::CallOutBox>& slot)
{
    //--------------------------------------------------------------------------
    // A ZERO-SIZE TARGET AT THE MIDDLE, then the box MOVED onto it.
    //
    // There is no target rectangle that yields a centred call-out, because a
    // call-out is by definition beside its target: CallOutBox::updatePosition
    // walks the four edges of the target area and parks the box against
    // whichever one leaves it on screen. Aiming at the centre point gets the box
    // NEXT to the centre — half a panel low — so the last step is done here.
    //
    // Re-centring also buys the plain-panel look for free. Path::addBubble grows
    // an arrow only where the target point falls OUTSIDE the body; land it dead
    // centre and no arrow is drawn at all, which is what a panel that points at
    // nothing should look like.
    //--------------------------------------------------------------------------
    const auto centre = getLocalBounds().getCentre();

    showCalloutAt (panel, { centre.x, centre.y, 0, 0 }, slot);

    if (slot != nullptr)
        slot->setBounds (slot->getBounds().withCentre (centre));
}

void MainComponent::showCalloutAt (juce::Component& panel, juce::Rectangle<int> targetArea,
                                   std::unique_ptr<juce::CallOutBox>& slot)
{
    // A second click on the button closes it, which is what a button that opens
    // a panel is expected to do.
    if (slot != nullptr)
    {
        slot->dismiss();
        return;
    }

    slot = std::make_unique<juce::CallOutBox> (panel, targetArea, this);

    // Modal so that clicking anywhere else dismisses it — and NOT deleting
    // itself on dismissal, because the panel it displays is a member of this
    // editor and outlives any one call-out.
    //
    // `slotPtr` is a member of the editor the SafePointer guards, so proving the
    // editor is alive proves the slot is too. Capturing the reference itself
    // would give the lambda no way to make that check.
    juce::Component::SafePointer<MainComponent> safe (this);
    auto* slotPtr = &slot;

    slot->enterModalState (false,
                           juce::ModalCallbackFunction::create (
                               [safe, slotPtr] (int) mutable
                               {
                                   if (safe != nullptr)
                                       slotPtr->reset();
                               }),
                           false);
}

//==============================================================================
// Latency compensation
//==============================================================================
void MainComponent::layoutLatencyPanel()
{
    constexpr int kRowHeight  = 26;
    constexpr int kLabelWidth = 74;
    constexpr int kGap        = 6;
    // Two lines' worth. juce::Label derives its line count from the height it is
    // given, and the hint is set not to squash horizontally, so a box too short
    // truncates the sentence rather than wrapping it.
    constexpr int kHintHeight = 44;

    auto area = latencyPanel.getLocalBounds().reduced (8);

    auto row = area.removeFromTop (kRowHeight);
    outputLatencyCaption.setBounds (row.removeFromLeft (kLabelWidth));
    outputLatency.setBounds (row);
    area.removeFromTop (kGap);

    row = area.removeFromTop (kRowHeight);
    inputLatencyCaption.setBounds (row.removeFromLeft (kLabelWidth));
    inputLatency.setBounds (row);
    area.removeFromTop (kGap);

    row = area.removeFromTop (kRowHeight);
    latencyDriverButton.setBounds (row.removeFromLeft (110));
    area.removeFromTop (kGap);

    latencyHint.setBounds (area.removeFromTop (kHintHeight));
}

void MainComponent::showLatencyPanel()
{
    latencyPanel.setSize (356, 16 + 3 * 26 + 3 * 6 + 44);
    layoutLatencyPanel();

    showCallout (latencyPanel, overflowButton, latencyCallout);
}

void MainComponent::pushLatencyOffsets()
{
    const auto outMs = juce::roundToInt (outputLatency.getValue());
    const auto inMs  = juce::roundToInt (inputLatency.getValue());

    outputLatencySeconds = (double) outMs * 0.001;
    inputLatencySeconds  = (double) inMs  * 0.001;

    // Belongs to the INSTALL, not the song: it describes the headphones and the
    // interface, which do not change when you load a different chart.
    settings->setOutputLatencyMs (outMs);
    settings->setInputLatencyMs (inMs);

    // ...and to the STUDENT, because a class sharing one machine means the
    // next person's headphones are not these headphones.
    persistStudent();
}

void MainComponent::fillLatencyFromDriver()
{
    auto* holder = juce::StandalonePluginHolder::getInstance();

    if (holder == nullptr)
        return;

    auto* device = holder->deviceManager.getCurrentAudioDevice();

    if (device == nullptr)
        return;

    const auto rate = device->getCurrentSampleRate();

    if (rate <= 0.0)
        return;

    const auto toMs = [rate] (int samples)
    {
        return juce::jlimit (0, AppSettings::kMaxLatencyMs,
                             juce::roundToInt ((double) samples * 1000.0 / rate));
    };

    // sendNotification so the two onValueChange handlers persist the new values;
    // setting them silently would leave the file disagreeing with the sliders.
    outputLatency.setValue ((double) toMs (device->getOutputLatencyInSamples()),
                            juce::sendNotificationSync);
    inputLatency.setValue ((double) toMs (device->getInputLatencyInSamples()),
                           juce::sendNotificationSync);
}

//==============================================================================
// Exercises
//==============================================================================
void MainComponent::applyInstrument (const juce::String& name)
{
    const auto* newProfile = Instruments::findByName (name);

    if (newProfile == nullptr)
        return;

    profile = newProfile;
    settings->setInstrument (profile->name);

    // The one structural switch: unpitched instruments get onset analysis,
    // pitched ones keep the MPM detector. Everything else below is numbers.
    engine.setOnsetMode (! profile->pitched);
    engine.setDetectorRangeHz (profile->detectorMinHz, profile->detectorMaxHz);
    engine.setChartTargetMarginSemitones (profile->targetMarginSemitones);

    // Keep the remembered exercise root inside the instrument's menu range, so
    // the checkmark in the starting-note submenu always names a real item —
    // and so switching to bass does not offer C5 as a starting note for a
    // scale written an octave below it. The student's measured range narrows
    // this further (see effectiveRootBounds) once one has been taken.
    settings->setExerciseRootMidi (
        juce::jlimit (profile->lowestRootMidi, profile->highestRootMidi,
                      settings->getExerciseRootMidi()));

    updateHeaderStatus();
    persistStudent();
}

//==============================================================================
void MainComponent::showExerciseMenu()
{
    const auto& prof = currentProfile();

    // THE MENU IS BOUNDED BY THE PERSON, NOT JUST THE INSTRUMENT. Until the
    // student has run the range finder these are exactly the instrument's own
    // menu — an unmeasured range must never constrain anything.
    int menuLow = 0, menuHigh = 0;
    effectiveRootBounds (menuLow, menuHigh);

    const auto rootMidi = juce::jlimit (menuLow, menuHigh,
                                        settings->getExerciseRootMidi());
    const auto bpm      = settings->getExerciseBpm();
    const auto length   = settings->getExerciseLengthSeconds();

    juce::PopupMenu menu;
    // EXPLICITLY. A PopupMenu does NOT inherit the LookAndFeel of the component
    // it is anchored to: PopupMenu::MenuWindow asks findLookAndFeel(), which for
    // a top-level menu returns only what PopupMenu::setLookAndFeel() was given,
    // and falls back to the process default otherwise. Without this line every
    // menu in the app — including the whole exercise library — was drawn by a
    // stock LookAndFeel_V4 while the toolbar behind it was drawn by ours.
    // (Submenus inherit from their parent window, so the top level is enough.)
    menu.setLookAndFeel (&lookAndFeel);

    //-------------------------------------------------------------- instrument
    juce::PopupMenu instruments;

    for (int i = 0; i < Instruments::kNumInstruments; ++i)
    {
        const auto id = static_cast<InstrumentId> (i);
        instruments.addItem (kInstrumentIdBase + i, Instruments::nameOf (id),
                             true, id == prof.id);
    }

    // The submenu is labelled with the CURRENT instrument, not the word
    // "Instrument" a second time — the section header above already says what
    // the row is, so the row itself is free to say what it is set to.
    menu.addSectionHeader ("Instrument");
    menu.addSubMenu (prof.name, instruments);

    //--------------------------------------------------------------- exercises
    // Only this instrument's drills. A bassist scrolling past paradiddles is
    // not choice, it is noise.
    const auto all = ExerciseLibrary::getAll();

    int menuItem = 0;

    exerciseKinds.clear();
    menu.addSectionHeader (prof.name);

    for (size_t i = 0; i < all.size(); ++i)
    {
        if (all[i].instrument != prof.id)
            continue;

        menu.addItem (kExerciseIdBase + menuItem,
                       juce::String::fromUTF8 (all[i].name));
        exerciseKinds.push_back (all[i]);
        ++menuItem;
    }

    //------------------------------------------------------------ starting note
    // Unpitched instruments get no starting-note submenu: there is no pitch in
    // a rudiment to choose a root for.
    if (prof.pitched)
    {
        juce::PopupMenu roots;

        for (int m = menuLow; m <= menuHigh; ++m)
            roots.addItem (kRootIdBase + m,
                           juce::MidiMessage::getMidiNoteName (m, true, true, kOctaveNumberForMiddleC),
                           true, m == rootMidi);

        // Said where the choice is made, because the narrowing is otherwise
        // invisible: a soprano and a bass should not see the same menu, and
        // "why can I not pick C3" deserves an answer on the spot.
        if (student.rangeKnown && haveStudent)
            roots.addSectionHeader ("within your measured range");

        menu.addSubMenu ("Starting note", roots);
    }

    juce::PopupMenu tempos;

    for (const auto t : kTempos)
        tempos.addItem (kTempoIdBase + t, juce::String (t) + " bpm", true, t == bpm);

    menu.addSubMenu ("Tempo", tempos);

    //------------------------------------------------------------------ length
    juce::PopupMenu lengths;

    for (const auto& preset : kLengths)
        lengths.addItem (kLengthIdBase + preset.seconds,
                         juce::String (preset.name) + "  ("
                           + juce::String (preset.seconds / 60) + ":"
                           + juce::String (preset.seconds % 60).paddedLeft ('0', 2) + ")",
                         true, preset.seconds == length);

    menu.addSubMenu ("Length", lengths);

    menu.addSeparator();
    menu.addSectionHeader (juce::String (prof.name) + ", "
                             + (prof.pitched
                                  ? juce::MidiMessage::getMidiNoteName (rootMidi, true, true, kOctaveNumberForMiddleC)
                                  : juce::String())
                             + (prof.pitched ? ", " : "")
                             + juce::String (bpm) + " bpm, "
                             + juce::String (length / 60) + ":"
                             + juce::String (length % 60).paddedLeft ('0', 2));

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (exerciseButton),
                        [this] (int result)
                        {
                            if (result <= 0)
                                return;

                            // Every branch rebuilds from the SETTINGS rather than
                            // patching the current spec, because the repeat count
                            // is derived from all three: at 132 bpm a warm-up needs
                            // nearly twice the repetitions it needs at 72 to last
                            // the length that was asked for. Patching bpm alone
                            // would quietly halve the exercise.
                            const auto regenerate = [this] (ExerciseSpec::Kind kind)
                            {
                                loadExercise (ExerciseLibrary::makeDefaultSpec (
                                                  kind,
                                                  rootForGeneration (kind),
                                                  settings->getExerciseBpm(),
                                                  settings->getExerciseLengthSeconds()));
                            };

                            if (result >= kInstrumentIdBase)
                            {
                                const auto id = static_cast<InstrumentId> (result - kInstrumentIdBase);
                                applyInstrument (Instruments::nameOf (id));

                                // The profile's tolerance defaults belong to the
                                // instrument switch: a pianist handed the voice
                                // tolerances is being told piano-level sloppiness
                                // is fine. Startup does NOT do this — a returning
                                // user's tuned session wins over any default.
                                if (auto* pf = engine.apvts.getParameter (AudioEngine::pidTFullCents))
                                    pf->setValueNotifyingHost (pf->convertTo0to1 (profile->tFullCents));

                                if (auto* pz = engine.apvts.getParameter (AudioEngine::pidTZeroCents))
                                    pz->setValueNotifyingHost (pz->convertTo0to1 (profile->tZeroCents));

                                return;
                            }

                            if (result >= kLengthIdBase)
                            {
                                settings->setExerciseLengthSeconds (result - kLengthIdBase);

                                // Regenerate in place, so changing the length of the
                                // exercise you are doing does not mean finding it in
                                // the menu again.
                                if (chartIsExercise && belongsToCurrentInstrument (exerciseSpec.kind))
                                    regenerate (exerciseSpec.kind);

                                return;
                            }

                            if (result >= kTempoIdBase)
                            {
                                settings->setExerciseBpm (result - kTempoIdBase);
                                persistStudent();

                                if (chartIsExercise && belongsToCurrentInstrument (exerciseSpec.kind))
                                    regenerate (exerciseSpec.kind);

                                return;
                            }

                            if (result >= kRootIdBase)
                            {
                                settings->setExerciseRootMidi (result - kRootIdBase);
                                persistStudent();

                                if (chartIsExercise && belongsToCurrentInstrument (exerciseSpec.kind))
                                    regenerate (exerciseSpec.kind);

                                return;
                            }

                            const auto index = result - kExerciseIdBase;

                            if (index >= 0 && index < (int) exerciseKinds.size())
                                regenerate (exerciseKinds[(size_t) index].kind);
                        });
}

bool MainComponent::belongsToCurrentInstrument (ExerciseSpec::Kind kind) const
{
    return ExerciseLibrary::getDefinition (kind).instrument == profile->id;
}

//==============================================================================
void MainComponent::layoutHowToPanel()
{
    const auto& t = theme->get();
    const auto pad = t.uiSpacingPx * 2;

    auto area = howToPanel.getLocalBounds().reduced (pad);

    auto titleRow = area.removeFromTop (juce::roundToInt (t.uiTitleFontPx * 1.5f));

    howToTitle.setBounds (titleRow);
    area.removeFromTop (t.uiSpacingPx);

    if (const auto h = howToDiagram.preferredHeight (area.getWidth()); h > 0)
    {
        howToDiagram.setBounds (area.removeFromTop (h));
        area.removeFromTop (t.uiSpacingPx * 2);
    }
    else
    {
        howToDiagram.setBounds ({});
    }

    howToText.setBounds (area);
}

void MainComponent::showExerciseHowTo()
{
    if (! chartIsExercise)
        return;

    const auto name = ExerciseLibrary::getName (exerciseSpec.kind);
    const auto instrumentName = Instruments::nameOf (
        ExerciseLibrary::getDefinition (exerciseSpec.kind).instrument);

    howToTitle.setText (name + "   \xc2\xb7   " + instrumentName,
                        juce::dontSendNotification);

    // THE PICTURE COMES FROM THE CHART THAT IS LOADED, not from the spec alone.
    // They agree — installChart() built one from the other — and reading the
    // chart means the diagram shows the exercise as GENERATED, at the root and
    // tempo actually in force, rather than a re-derivation that could drift.
    howToDiagram.setDiagram (chart != nullptr ? Diagrams::build (*chart, exerciseSpec)
                                              : ExerciseDiagram {});

    const auto text = ExerciseLibrary::getHowTo (exerciseSpec.kind)
                        + "\n\nClick anywhere to close.";

    howToText.setText (text, juce::dontSendNotification);
    howToText.applyFontToAllText (juce::Font (juce::FontOptions (theme->get().uiFontPx)));
    howToLength = text.length();

    //--------------------------------------------------------------------------
    // SIZED FROM THE TEXT, MEASURED INDEPENDENTLY OF THE PANEL.
    //
    // Two wrong ways were tried first, and both are worth naming because both
    // look right until you check them:
    //
    //   1. A character count — 96 px of chrome plus 21 px per 50 characters.
    //      A paragraph of short words wraps differently from one of long ones,
    //      and with word wrap accidentally OFF (the other half of that bug) the
    //      guess was never tested against anything at all.
    //
    //   2. TextEditor::getTextHeight(), which is CIRCULAR here. It returns
    //      `textHolder->getHeight()`, and updateTextHolderSize sets that to
    //      `max(textBottom, viewport->getHeight())` — never less than the box it
    //      is in. Sizing the box from it means the box keeps whatever provisional
    //      height it was given, which is exactly what a short instruction did:
    //      the paradiddle's four lines sat in a panel with a hand's width of
    //      nothing under them.
    //
    // TextLayout measures the same font and the same width with no component
    // involved, so it cannot agree with itself by accident.
    //--------------------------------------------------------------------------
    const auto& t = theme->get();
    const int panelWidth = 470;
    const int pad = t.uiSpacingPx * 2;

    const auto titleH   = juce::roundToInt (t.uiTitleFontPx * 1.5f) + t.uiSpacingPx;
    const auto diagramH = howToDiagram.preferredHeight (panelWidth - pad * 2);

    juce::AttributedString measured;
    measured.setText (text);
    measured.setFont (juce::Font (juce::FontOptions (t.uiFontPx)));
    measured.setJustification (juce::Justification::topLeft);

    juce::TextLayout layout;
    layout.createLayout (measured, (float) (panelWidth - pad * 2));

    const auto textH = juce::jmax (juce::roundToInt (t.uiFontPx * 3.0f),
                                   (int) std::ceil (layout.getHeight()) + 6);

    const auto total = pad * 2 + titleH
                         + (diagramH > 0 ? diagramH + t.uiSpacingPx * 2 : 0)
                         + textH;

    // Bounded by the WINDOW as well as by the 620 px that is as much text as
    // anyone reads standing up. Centred, a box taller than the window would hang
    // off both ends at once; anchored to the toolbar it only ever ran off the
    // bottom, which is why this did not matter before.
    const auto tallest = juce::jmin (620, juce::jmax (160, getHeight() - t.uiSpacingPx * 8));

    howToPanel.setSize (panelWidth, juce::jlimit (160, tallest, total));

    layoutHowToPanel();
    showCentredCallout (howToPanel, howToCallout);
}

void MainComponent::loadExercise (const ExerciseSpec& passedSpec)
{
    if (! preserveDraft()) return;
    // The exercise is sung in the CLASS'S vocabulary, whatever the app default:
    // Theory Foundations reads numbers first, so a Nashville-named warm-up and
    // a Nashville-labelled highway must agree.
    ExerciseSpec spec = passedSpec;

    switch ((NoteNamingMode) settings->getNoteNamingMode())
    {
        case NoteNamingMode::nashville: spec.lyricNaming = ExerciseSpec::LyricNaming::nashville; break;
        case NoteNamingMode::solfege:   spec.lyricNaming = ExerciseSpec::LyricNaming::solfege;   break;
        case NoteNamingMode::letters:   spec.lyricNaming = ExerciseSpec::LyricNaming::letters;   break;
    }

    juce::String error;
    auto generated = ExerciseLibrary::buildChart (spec, error);

    if (generated == nullptr)
    {
        footerLabel.setText ("Could not build that exercise: " + error,
                            juce::dontSendNotification);
        return;
    }

    if (songPlaying)
        setSongPlaying (false);

    exerciseSpec = spec;
    chartIsExercise = true;

    auto summary = installChart (std::move (generated));

    //-------------------------------------------------------------------------
    // The two generated tracks. See ExerciseAudio.h for why they are separate:
    // the click owns the clock and ends the take, the tone is the pitch
    // reference and must be silenceable through the existing Guide control.
    //-------------------------------------------------------------------------
    auto& backing = engine.getBackingPlayer();

    const auto rate = backing.getPreparedSampleRate() > 0.0 ? backing.getPreparedSampleRate()
                                                            : 48000.0;

    practiceBacking.samples = std::make_shared<juce::AudioBuffer<float>> (
        ExerciseAudio::renderClickTrack (*chart, spec, rate));
    practiceReference.samples = std::make_shared<juce::AudioBuffer<float>> (
        ExerciseAudio::renderGuideTone (*chart, spec, rate));
    practiceBacking.sampleRate = practiceReference.sampleRate = rate;
    backing.loadFromBuffer (*practiceBacking.samples, rate, "metronome");
    backing.loadReferenceFromBuffer (*practiceReference.samples, rate, "pitch guide");

    // ON by default for an exercise, and only for an exercise. A scale with
    // no reference pitch is not an exercise, it is a guessing game — but the
    // singer can still silence it the moment they want to test their own ear,
    // which is the whole reason it is on the reference deck.
    guideVocalToggle.setVisible (true);
    guideVocalToggle.setEnabled (true);
    guideVocalToggle.setToggleState (true, juce::dontSendNotification);
    guideVocalLevel.setVisible (true);
    guideVocalLevel.setEnabled (true);
    guideVocalLevel.setValue (theme->get().guideVocalDb, juce::dontSendNotification);
    pushGuideVocalGain();

    summary << "   |   " << juce::String (spec.bpm) << " bpm, "
            << ExerciseLibrary::getName (spec.kind).toLowerCase() << " x "
            << juce::String (spec.repeats);

    if (spec.referenceBeats > 0 && ! chart->getNotes().empty())
        summary << "   |   starts on "
                << juce::MidiMessage::getMidiNoteName (chart->getNotes().front().midi,
                                                       true, true, kOctaveNumberForMiddleC)
                << ", then " << juce::String (juce::jmax (0, spec.countInBeats))
                << " counts";

    summary << "   |   " << ExerciseLibrary::getPurpose (spec.kind);

    footerLabel.setText (summary, juce::dontSendNotification);
    resized();
    repaint();

    //-------------------------------------------------------------------------
    // The instructions, ONCE per exercise kind. A tempo change regenerates the
    // exercise, and re-popping the panel every time would train the user to
    // dismiss it without reading — so only a DIFFERENT exercise opens it, and
    // the overflow menu can always bring it back.
    //-------------------------------------------------------------------------
    if ((int) spec.kind != lastHowToKind)
    {
        lastHowToKind = (int) spec.kind;
        showExerciseHowTo();
    }
}

//==============================================================================
// Students
//==============================================================================
void MainComponent::showStudentPicker (bool atLaunch)
{
    studentPicker.refresh();
    studentPicker.select (haveStudent ? student.name
                                      : settings->getStudentName());

    studentPicker.setTitle (atLaunch ? "Who's practising?"
                                     : "Switch student");

    studentPicker.setVisible (true);
    studentPicker.toFront (false);
    resized();
}

void MainComponent::chooseStudent (const juce::String& name)
{
    if (! StudentProfiles::isValidName (name))
        return;

    // A NEW student starts from whatever the install currently holds, which is
    // the least surprising default; an EXISTING profile replaces it.
    const bool existed = StudentProfiles::load (name, student);

    if (! existed)
        student = StudentProfile();

    student.name  = name;
    haveStudent   = true;

    settings->setStudentName (name);

    applyStudentProfile();
    persistStudent();
    updateHeaderStatus();

    footerLabel.setText (
        existed ? juce::String ("Welcome back, ") + name
                : juce::String ("New student: ") + name
                    + " - use Overflow > Find my singing range to store your range",
        juce::dontSendNotification);
}

void MainComponent::applyStudentProfile()
{
    if (! haveStudent)
        return;

    if (student.instrumentName.isNotEmpty())
        applyInstrument (student.instrumentName);

    // Zero / negative means "not stored" for every field below: a half-filled
    // profile must apply what it knows and leave the rest alone.
    if (student.rootMidi > 0)
    {
        int lo = 0, hi = 0;
        effectiveRootBounds (lo, hi);
        settings->setExerciseRootMidi (juce::jlimit (lo, hi, student.rootMidi));
    }

    if (student.bpm > 0)
        settings->setExerciseBpm (student.bpm);

    if (student.tFullCents > 0.0f && student.tZeroCents > student.tFullCents)
    {
        if (auto* pf = engine.apvts.getParameter (AudioEngine::pidTFullCents))
            pf->setValueNotifyingHost (pf->convertTo0to1 (student.tFullCents));

        if (auto* pz = engine.apvts.getParameter (AudioEngine::pidTZeroCents))
            pz->setValueNotifyingHost (pz->convertTo0to1 (student.tZeroCents));
    }

    if (student.outputLatencyMs >= 0 && student.inputLatencyMs >= 0)
    {
        outputLatency.setValue ((double) student.outputLatencyMs,
                                juce::dontSendNotification);
        inputLatency.setValue ((double) student.inputLatencyMs,
                               juce::dontSendNotification);
        pushLatencyOffsets();
    }
}

void MainComponent::persistStudent()
{
    if (! haveStudent)
        return;

    student.instrumentName = settings->getInstrument();

    int lo = 0, hi = 0;
    effectiveRootBounds (lo, hi);
    student.rootMidi = juce::jlimit (lo, hi, settings->getExerciseRootMidi());
    student.bpm      = settings->getExerciseBpm();

    const auto readParam = [this] (const char* id, float fallback)
    {
        if (auto* raw = engine.apvts.getRawParameterValue (id))
            return raw->load (std::memory_order_relaxed);
        return fallback;
    };

    student.tFullCents = readParam (AudioEngine::pidTFullCents, student.tFullCents);
    student.tZeroCents = readParam (AudioEngine::pidTZeroCents, student.tZeroCents);

    student.outputLatencyMs = settings->getOutputLatencyMs();
    student.inputLatencyMs  = settings->getInputLatencyMs();

    StudentProfiles::save (student);
}

void MainComponent::effectiveRootBounds (int& lowest, int& highest) const
{
    lowest  = profile->lowestRootMidi;
    highest = profile->highestRootMidi;

    if (haveStudent && student.rangeKnown && profile->pitched)
    {
        lowest  = juce::jmax (lowest,  student.rangeLowMidi);
        highest = juce::jmin (highest, student.rangeHighMidi);

        // A measured range narrower than the instrument menu floor would invert
        // the bounds; fall back to the instrument rather than to nonsense.
        if (highest < lowest)
        {
            lowest  = profile->lowestRootMidi;
            highest = profile->highestRootMidi;
        }
    }
}

int MainComponent::rootForGeneration (ExerciseSpec::Kind kind) const
{
    int lo = 0, hi = 0;
    effectiveRootBounds (lo, hi);

    auto root = juce::jlimit (lo, hi, settings->getExerciseRootMidi());

    if (! (haveStudent && student.rangeKnown && profile->pitched))
        return root;

    //----------------------------------------------------- AUTO-TRANSPOSITION
    // The remembered root is where the singer LAST started. Their measured
    // range is the constraint that outranks it: shift the whole exercise (the
    // generator moves everything relative to the root, never clipping single
    // notes) until it fits inside low..high.
    //
    // The top end wins any conflict: strain lives at the top of a voice, and
    // an exercise that fits at the bottom but clips at the top teaches
    // pushing. Bounded iterations so an impossibly narrow range cannot spin.
    constexpr int kMaxShifts = 30;

    for (int attempt = 0; attempt < kMaxShifts; ++attempt)
    {
        auto spec = ExerciseLibrary::makeDefaultSpec (
                        kind, root,
                        settings->getExerciseBpm(),
                        settings->getExerciseLengthSeconds());

        spec.rootMidi = root;

        int low = 0, high = 0;
        ExerciseLibrary::getMidiRange (spec, low, high);

        if (high > student.rangeHighMidi) { --root; continue; }
        if (low  < student.rangeLowMidi)  { break; }   // fitting high already won

        return root;
    }

    return juce::jlimit (profile->lowestRootMidi, profile->highestRootMidi, root);
}

void MainComponent::applyNamingMode()
{
    // Degrees need something to be degree-OF. An exercise answers to its own
    // root; a loaded song answers to the key its chart declares (C when it
    // does not say — see Chart::getKeyRootPitchClass).
    const auto keyPc = chartIsExercise
                         ? ((exerciseSpec.rootMidi % 12) + 12) % 12
                         : (inChartMode() ? chart->getKeyRootPitchClass() : 0);

    highway.setNamingMode ((NoteNamingMode) settings->getNoteNamingMode(), keyPc);
}

void MainComponent::regenerateCurrentExercise()
{
    if (! chartIsExercise || ! belongsToCurrentInstrument (exerciseSpec.kind))
        return;

    loadExercise (ExerciseLibrary::makeDefaultSpec (
                      exerciseSpec.kind,
                      rootForGeneration (exerciseSpec.kind),
                      settings->getExerciseBpm(),
                      settings->getExerciseLengthSeconds()));
}

//==============================================================================
// Range finder
//==============================================================================
void MainComponent::beginRangeFinder()
{
    if (inChartMode() || ! profile->pitched)
        return;

    // Asked up FRONT, not after ten seconds of singing into a void: the range
    // is stored with a student's profile, and discovering that at the end of
    // the flow throws away everything the singer just did.
    if (! haveStudent)
    {
        footerLabel.setText (juce::String::fromUTF8 (
                                 "Pick a student first (Overflow > Switch student) — "
                                 "the range is stored with their profile."),
                             juce::dontSendNotification);
        return;
    }

    rangeSamples.clear();
    rangeStage = RangeStage::waitingLow;
    rangeCaptureStart = 0.0;
    lastRangePromptStep = -1;

    // Widen the clarity gate for the duration (see rangeClarityFloor). The
    // finder is the one place a sub-threshold frame is still information:
    // the median over the whole capture exists precisely to outvote it.
    rangeClarityFloor = std::max (0.55f, theme->get().clarityThreshold - 0.25f);
    engine.setClarityThreshold (rangeClarityFloor);

    rangePrompt.setText ("Sing your LOWEST comfortable note and hold it for "
                         "about three seconds...",
                         juce::dontSendNotification);

    rangePanel.setSize (340, 84);
    layoutRangePanel();

    showCallout (rangePanel, overflowButton, rangeCallout);
}

void MainComponent::cancelRangeFinder()
{
    const bool wasActive = rangeStage != RangeStage::off;

    rangeStage = RangeStage::off;
    rangeSamples.clear();

    // Put the gate back exactly as the theme set it. Runs even when the stage
    // already read off (idempotent), so every exit path — dismissal, cancel,
    // completion — converges on the same restored state.
    if (wasActive)
        engine.setClarityThreshold (theme->get().clarityThreshold);

    if (rangeCallout != nullptr)
        rangeCallout->dismiss();
}

void MainComponent::layoutRangePanel()
{
    rangePrompt.setBounds (rangePanel.getLocalBounds().reduced (10));
}

void MainComponent::showRangeResult()
{
    if (! haveStudent || ! student.rangeKnown)
        return;

    // The call-out is the finder, and the finder is over. Leaving it up behind
    // the result would mean two live descriptions of the same measurement, one
    // of which is still asking for a note.
    cancelRangeFinder();

    rangeResult.show (student.rangeLowMidi, student.rangeHighMidi, student.name);

    // NOTHING IS WRITTEN TO THE FOOTER HERE, and the line that used to be is
    // the reason this screen exists. updateFooter() rebuilds that strip at
    // 12 Hz off the live readout, so "Range saved: ..." was on screen for
    // roughly one frame — long enough to be technically reported and far too
    // short to be read. The result is reachable again from the overflow menu
    // instead, which is a place that keeps things.
}

void MainComponent::hideRangeResult()
{
    rangeResult.setVisible (false);
}

int MainComponent::capturedMedianMidi() const
{
    if (rangeSamples.empty())
        return -1;

    auto sorted = rangeSamples;
    std::sort (sorted.begin(), sorted.end());

    // Median, not mean: one cracked note in the middle of a held tone is noise
    // to be discarded, not data to be averaged into the answer.
    const auto n = sorted.size();
    return juce::roundToInt (n % 2 == 1 ? sorted[n / 2]
                                        : (sorted[n / 2 - 1] + sorted[n / 2]) * 0.5f);
}

void MainComponent::updateRangeFinder (float smoothedMidi, float clarity,
                                       double streamTime)
{
    if (rangeStage == RangeStage::off)
        return;

    // The call-out IS the flow: closing it cancels the capture.
    if (rangeCallout == nullptr)
    {
        cancelRangeFinder();
        return;
    }

    // The gate decides what is pitch; while the finder is up it has been
    // deliberately widened (see beginRangeFinder), so test against ITS floor,
    // not the theme's. Below even that, the estimate is not pitch, it is rumour.
    if (std::isnan (smoothedMidi) || clarity < rangeClarityFloor)
        return;

    switch (rangeStage)
    {
        case RangeStage::off:
        case RangeStage::waitingLow:
        case RangeStage::waitingHigh:
        {
            rangeSamples.clear();
            rangeCaptureStart = streamTime;
            rangeSamples.push_back (smoothedMidi);
            lastRangePromptStep = -1;
            rangeStage = rangeStage == RangeStage::waitingLow
                               ? RangeStage::capturingLow
                               : RangeStage::capturingHigh;

            // Say so IMMEDIATELY. Silence between "sing your lowest" and the
            // prompt flipping to the high note reads exactly like a finder
            // that is not listening at all.
            rangePrompt.setText ("Listening... hold it there",
                                 juce::dontSendNotification);
            break;
        }

        case RangeStage::capturingLow:
        case RangeStage::capturingHigh:
        {
            rangeSamples.push_back (smoothedMidi);

            if (streamTime - rangeCaptureStart < kRangeCaptureSeconds)
            {
                // Countdown at half-second granularity — string building at
                // the 125 Hz estimate rate would be allocation churn for no
                // extra information.
                const auto remaining =
                    kRangeCaptureSeconds - (streamTime - rangeCaptureStart);
                const auto step = (int) std::ceil (remaining * 2.0);

                if (step > 0 && step != lastRangePromptStep)
                {
                    lastRangePromptStep = step;

                    rangePrompt.setText (
                        juce::String (rangeStage == RangeStage::capturingLow
                                          ? juce::String::fromUTF8 ("Low note — hold it... ")
                                          : juce::String::fromUTF8 ("High note — hold it... "))
                          + juce::String (step * 0.5, 1) + "s",
                        juce::dontSendNotification);
                }

                break;
            }

            const auto captured = capturedMedianMidi();
            rangeSamples.clear();

            if (rangeStage == RangeStage::capturingLow)
            {
                if (haveStudent)
                    student.rangeLowMidi = captured;

                rangeStage = RangeStage::waitingHigh;
                rangePrompt.setText ("Now your HIGHEST comfortable note...",
                                     juce::dontSendNotification);

                // Strike what was heard back once: instant confirmation that
                // the app caught the note the singer thinks they sang.
                engine.getReferenceTone().strike (captured);
            }
            else
            {
                if (! haveStudent)
                {
                    cancelRangeFinder();
                    footerLabel.setText ("Pick a student first (Overflow > "
                                           "Switch student).",
                                         juce::dontSendNotification);
                    break;
                }

                student.rangeHighMidi = captured;

                if (student.rangeHighMidi < student.rangeLowMidi + 3)
                {
                    // A "range" of two semitones is a measurement failure, not
                    // a discovery about the singer. Start over rather than
                    // storing it.
                    student.rangeKnown = false;
                    persistStudent();

                    rangeStage = RangeStage::waitingLow;
                    rangePrompt.setText ("That was too quick to measure. Sing "
                                           "your LOWEST note and hold...",
                                         juce::dontSendNotification);
                    break;
                }

                student.rangeKnown = true;
                persistStudent();

                // The new bounds take effect immediately: pull the remembered
                // root inside them and rebuild the current exercise if there
                // is one, so the very next warm-up is already transposed.
                {
                    int lo = 0, hi = 0;
                    effectiveRootBounds (lo, hi);
                    settings->setExerciseRootMidi (
                        juce::jlimit (lo, hi, settings->getExerciseRootMidi()));
                }

                regenerateCurrentExercise();

                cancelRangeFinder();
                showRangeResult();
            }

            break;
        }
    }
}

//==============================================================================
// Loading
//==============================================================================
void MainComponent::openAudioChooser()
{
    if (importer.isBusy())
        return;

    chooser = std::make_unique<juce::FileChooser> (
        "Pick a song to turn into a chart",
        settings->getLastAudioDirectory(),
        SongImporter::getAudioFilePatterns());

    chooser->launchAsync (juce::FileBrowserComponent::openMode
                            | juce::FileBrowserComponent::canSelectFiles,
                          [this] (const juce::FileChooser& fc)
                          {
                              const auto f = fc.getResult();

                              if (f.existsAsFile())
                              {
                                  settings->setLastAudioDirectory (f.getParentDirectory());
                                  beginImport (f);
                              }
                          });
}

void MainComponent::beginImport (const juce::File& audioFile)
{
    juce::String error;

    // The chart to build follows the SELECTED INSTRUMENT: a bassist adding a
    // song gets the bass line, not the vocal melody.
    //
    // GUITAR AND PIANO NOW HAVE PARTS TOO. They did not when this was written,
    // because torchaudio's bundled HDemucs is the four-source model and neither
    // instrument comes out of it — they are both inside "other". The six-source
    // checkpoint htdemucs_6s does separate them, and it is in the registry of
    // the audio-separator already installed in .venv-separate, so the pipeline
    // reaches it with no new dependency. See practicechart.separate.
    //
    // What they get is a SINGLE LINE, not chords: the chart format has no
    // simultaneous notes. The chart carries a MONOPHONIC_REDUCTION warning
    // saying so, and the app surfaces it like any other chart warning.
    //
    // juce::String, NOT auto: the ternary would deduce const char*, and the
    // "voice" test below would then compare POINTERS rather than text. It
    // happens to work while the compiler pools identical literals, which is
    // exactly the kind of accident that survives every test and breaks later.
    const juce::String part = profile->id == InstrumentId::bass   ? "bass"
                            : profile->id == InstrumentId::guitar ? "guitar"
                            : profile->id == InstrumentId::piano  ? "piano"
                            : profile->id == InstrumentId::drums  ? "drums"
                                                                  : "voice";

    // Playing while a separation runs would fight it for the GPU and for the
    // user's attention, and the chart is about to be replaced anyway.
    if (songPlaying)
        setSongPlaying (false);

    importOverlay.beginImport ((part == "voice" ? juce::String()
                                                : juce::String ("[") + part + "] ")
                                 + audioFile.getFileName());
    resized();

    if (! importer.start (audioFile, part, error))
    {
        importOverlay.showFailure (error, {});
        return;
    }

    // Nothing to disable: "Add song..." lives in the overflow menu now, and the
    // menu greys it while importer.isBusy() — one source of truth rather than a
    // button whose enabled state has to be restored down every exit path.
    footerLabel.setText ("Preparing " + audioFile.getFileName() + "...",
                         juce::dontSendNotification);
}

void MainComponent::openChartChooser()
{
    if (inChartMode())
    {
        unloadChart();
        return;
    }

    //-------------------------------------------------------------------------
    // WHERE THIS OPENS, and why there is no path in this file.
    //
    // AppSettings resolves it: the folder a chart was last loaded from, else the
    // song library root, which is itself found by looking for the repo's songs/
    // directory next to the executable before falling back to
    // %APPDATA%/PracticeRoom/songs. That mirrors _default_library() in the
    // Python CLI, so the tool that WRITES a song and the app that READS it agree
    // on where songs live without either of them naming a path.
    //
    // DESIGN.md section 3 is explicit that this belongs in a PropertiesFile and
    // not in plugin state: an absolute path serialised into an .als breaks
    // permanently the day the library moves.
    //-------------------------------------------------------------------------
    chooser = std::make_unique<juce::FileChooser> ("Load a chart.json",
                                                   settings->getLastChartDirectory(),
                                                   "*.json");

    // launchAsync ONLY. JUCE_MODAL_LOOPS_PERMITTED is 0 in plugin builds, so the
    // blocking browseForFileToOpen() is not even declared. And the chooser must
    // outlive this call, which is why it is a member.
    chooser->launchAsync (juce::FileBrowserComponent::openMode
                            | juce::FileBrowserComponent::canSelectFiles,
                          [this] (const juce::FileChooser& fc)
                          {
                              const auto f = fc.getResult();

                              if (f.existsAsFile())
                                  loadChart (f);
                          });
}

void MainComponent::loadChart (const juce::File& file)
{
    if (! preserveDraft()) return;
    juce::String error;

    // Parsed synchronously: a chart.json is tens of KB and this is a deliberate
    // user action on the message thread, not a hot path. If charts ever grow to
    // where this is visible, move it to a background thread and swap the result
    // in — do NOT parse inside setStateInformation, which can run on any thread.
    auto loaded = Chart::loadFrom (file, error);

    if (loaded == nullptr)
    {
        // Full teardown, not just the highway. The scorer, lyric strip and edit
        // panel all hold non-owning pointers into the current chart; clearing
        // `chart` while any of them still points at it is a use-after-free on
        // the next vblank. unloadChart() nulls every consumer in one place.
        if (inChartMode())
            unloadChart();

        footerLabel.setText ("Could not load chart: " + error, juce::dontSendNotification);
        return;
    }

    settings->setLastChartDirectory (file.getParentDirectory());
    if (drafts.matchesSource (*loaded))
        if (auto recovered = drafts.load (drafts.fileFor (*loaded), error))
            loaded = std::move (recovered);
    loadChartData (std::move (loaded));
}

void MainComponent::loadChartData (std::unique_ptr<Chart> loaded)
{
    if (! preserveDraft()) return;
    chartIsExercise = false;

    const bool recovered = loaded->isModified();
    auto summary = installChart (std::move (loaded));
    if (recovered) summary << "   |   Recovered unsaved edits";

    //-------------------------------------------------------- backing track
    auto& backing = engine.getBackingPlayer();

    const auto audioFile = chart->resolveBackingAudio();

    if (audioFile != juce::File() && audioFile.existsAsFile())
    {
        juce::String audioError;

        if (backing.load (audioFile, audioError))
        {
            practiceBacking.file = audioFile;
            summary << "   |   backing: " << backing.getLoadedName();
        }
        else
            summary << "   |   " << audioError;
    }
    else
    {
        // Not an error — plenty of charts are practised a cappella. Say so
        // plainly rather than leaving the user wondering why it is silent.
        summary << "   |   no backing audio (silent practice)";
    }

    // The reference vocal is the chart's own analysis source, so it is
    // guaranteed to be time-aligned with the notes on screen.
    const auto refRelative = chart->getReferenceAudioRelative();
    const auto refFile = (refRelative.isNotEmpty() && chart->getBaseDirectory() != juce::File())
                           ? chart->getBaseDirectory().getChildFile (refRelative)
                           : juce::File();

    juce::String refError;
    const auto haveReference = refFile != juce::File()
                                 && backing.loadReference (refFile, refError);

    if (haveReference) practiceReference.file = refFile;
    guideVocalToggle.setVisible (haveReference);
    guideVocalToggle.setEnabled (haveReference);
    guideVocalToggle.setToggleState (false, juce::dontSendNotification);
    guideVocalLevel.setVisible (haveReference);
    guideVocalLevel.setEnabled (haveReference);
    guideVocalLevel.setValue (theme->get().guideVocalDb, juce::dontSendNotification);
    backing.setReferenceGain (0.0f);

    if (haveReference)
        summary << "   |   guide vocal available";
    else if (refError.isNotEmpty())
        summary << "   |   " << refError;

    // THE MESSAGE, NOT THE CODE. Every warning carries prose written to be read
    // — "This is a RHYTHM chart built from the drum stem: every note is a HIT
    // on one lane" — and the footer was showing RHYTHM_ONLY_CHART instead, which
    // tells a drummer nothing they could act on. The code stays in the file for
    // anything matching on it; the person gets the sentence.
    //
    // First sentence only: the footer is one line, and these messages run to a
    // paragraph. The rest is in the chart if it is ever wanted.
    if (! chart->getWarnings().empty())
    {
        const auto& first = chart->getWarnings().front();

        auto text = first.message.isNotEmpty() ? first.message : first.code;

        if (const auto stop = text.indexOfChar ('.'); stop > 0 && stop + 1 < text.length())
            text = text.substring (0, stop + 1);

        summary << "   |   " << text;

        if (chart->getWarnings().size() > 1)
            summary << " (+" << (int) chart->getWarnings().size() - 1 << " more)";
    }

    // The strip spans whichever is LONGER. A backing track that outruns the last
    // note is normal — outros exist — and a strip that stopped at the chart's
    // duration would leave the end of the audio unreachable by scrubbing.
    transportBar.setDurationSeconds (juce::jmax (chart->getDurationSeconds(),
                                                 backing.getLengthSeconds()));

    footerLabel.setText (summary, juce::dontSendNotification);

    // Repaint, not just relayout: entering or leaving chart mode changes how
    // many control rows there are, and the panel band behind them is painted by
    // THIS component. Moving the children only repaints where the children were.
    resized();
    repaint();
}

juce::String MainComponent::installChart (std::unique_ptr<Chart> newChart)
{
    // Anything left over from the previous chart has to go before the new one is
    // installed: a take, a review and a selection all refer to note indices that
    // are about to mean something else.
    stopRecording();
    setListeningBack (false);
    hideReview();

    practiceAudio.cancel();
    engine.getBackingPlayer().unload();
    practiceRender.reset();
    practiceBacking = {};
    practiceReference = {};
    practiceSpeed = 1.0;
    countingIn = false;
    editAfterPreparation = false;
    summaryTakeFile = {};

    chart = std::move (newChart);

    // Degree naming needs the key of whatever is on screen; this is the one
    // choke point every loader passes through.
    applyNamingMode();

    // The detector's Hz -> MIDI conversion must use the chart's own A4
    // reference, or a song analysed off concert pitch reads with a constant
    // cents bias against the very record the singer is matching.
    engine.setChartTuningHz ((float) chart->getTuningHz());

    scorer.setChart (chart.get());
    scorer.setMedianMs (theme->get().colourMedianMs);
    reviewShownForTake = false;
    haveLastTakeSummary = false;
    lastTakeSummary = {};
    reviewButton.setEnabled (false);
    listenButton.setEnabled (false);
    loadedTakeFile = juce::File();

    highway.setChart (chart.get());
    highway.setSelectedNoteId (-1);
    highway.setVisible (true);
    lane.setVisible (false);

    // setChart clears any region, and the button has to follow it: a Loop button
    // left lit over a section of the PREVIOUS song is a control pointing at
    // music that is no longer loaded.
    transportBar.setChart (chart.get());
    setLoop (0.0, 0.0, false);

    lyricStrip.setChart (chart.get());
    lyricStrip.setAutoTranscribed (chart->getLyricSource() == "asr");
    lyricStrip.setVisible (lyricStrip.hasAnyLyrics());

    editPanel.setChart (chart.get());
    editPanel.setStatus ({});

    // Hidden here and shown by whichever loader has something for them, so a
    // chart with no guide can never inherit a live Guide toggle from the chart
    // before it.
    guideVocalToggle.setVisible (false);
    guideVocalLevel.setVisible (false);
    engine.getBackingPlayer().setReferenceGain (0.0f);

    playButton.setVisible (true);
    playButton.setEnabled (true);
    restartButton.setVisible (true);
    rewindButton.setVisible (true);
    loopButton.setVisible (true);
    recordButton.setVisible (true);
    recordButton.setEnabled (true);
    recordButton.setButtonText ("Rec");
    listenButton.setVisible (true);
    reviewButton.setVisible (true);
    loadChartButton.setButtonText ("Unload");

    // The chart supersedes the manual target note and Free Sing entirely, so
    // they go away rather than sitting there greyed out. A disabled control is a
    // standing invitation to work out what you did wrong; a control that is not
    // there says the mode has moved on.
    noteCaption.setVisible (false);
    noteSelector.setVisible (false);
    freeSingToggle.setVisible (false);

    songPlaying = false;
    playButton.setButtonText ("Play");
    pausedChartTime = 0.0;
    songAnchorStream = lastEstimateTime;
    lastAnimationStream = lastEstimateTime;

    titleLabel.setText (chart->getTitle()
                          + (chart->getArtist().isNotEmpty() ? "  -  " + chart->getArtist()
                                                             : juce::String()),
                        juce::dontSendNotification);

    return juce::String (chart->getNotes().size()) + " notes, "
             + juce::String (chart->getDurationSeconds(), 1) + " s";
}

void MainComponent::unloadChart()
{
    if (! preserveDraft()) return;
    practiceAudio.cancel();
    stopRecording();
    setListeningBack (false);
    hideReview();
    setEditMode (false);

    chart.reset();
    chartIsExercise = false;

    scorer.setChart (nullptr);

    highway.setChart (nullptr);
    highway.setVisible (false);
    lane.setVisible (true);

    transportBar.setChart (nullptr);
    setLoop (0.0, 0.0, false);

    lyricStrip.setChart (nullptr);
    lyricStrip.setVisible (false);

    editPanel.setChart (nullptr);

    playButton.setVisible (false);
    playButton.setEnabled (false);
    restartButton.setVisible (false);
    rewindButton.setVisible (false);
    loopButton.setVisible (false);
    recordButton.setVisible (false);
    listenButton.setVisible (false);
    reviewButton.setVisible (false);
    guideVocalToggle.setVisible (false);
    guideVocalLevel.setVisible (false);
    loadChartButton.setButtonText ("Load chart...");

    noteCaption.setVisible (true);
    noteSelector.setVisible (true);
    freeSingToggle.setVisible (true);

    songPlaying = false;
    pausedChartTime = 0.0;

    engine.getBackingPlayer().unload();
    practiceRender.reset();
    practiceBacking = {};
    practiceReference = {};
    practiceSpeed = 1.0;
    engine.setChartTargetMidi (-1.0f);
    engine.setChartTuningHz (440.0f);

    titleLabel.setText ("Free play", juce::dontSendNotification);
    resized();
    repaint();
}

//==============================================================================
// Take review
//==============================================================================
void MainComponent::endTake (bool automatic)
{
    if (! inChartMode())
        return;

    if (songPlaying)
    {
        pausedChartTime = currentChartTime();
        songPlaying = false;
        playButton.setButtonText ("Play");
        engine.getBackingPlayer().stop();
    }

    stopRecording();

    // Reaching the end of a listen-back is not the end of a take: leave the
    // review that was already there alone, and drop out of listen-back so the
    // button does not sit reading "Stop" with nothing playing.
    if (listeningBack)
    {
        setListeningBack (false);
        return;
    }

    reviewButton.setEnabled (scorer.hasAnyData() || haveLastTakeSummary);

    // Nothing was sung, so there is nothing to review. Popping an empty review
    // screen up at the end of a silent run would be pure noise.
    if (automatic && ! scorer.hasAnyData())
        return;

    if (automatic && reviewShownForTake)
        return;

    showReview();
}

void MainComponent::showReview()
{
    if (! inChartMode())
        return;

    // Prefer the live scorer, but fall back to the retained summary: after a
    // listen-back the scorer has been reset and the take it described is the
    // thing the user still wants to look at.
    if (scorer.hasAnyData())
    {
        lastTakeSummary = scorer.buildSummary();
        haveLastTakeSummary = true;
    }
    else if (! haveLastTakeSummary)
    {
        lastTakeSummary = scorer.buildSummary();     // empty, with its own message
    }

    const auto& summary = lastTakeSummary;

    reviewOverlay.show (summary, chart->getTitle());
    reviewOverlay.setTake (summaryTakeFile, summaryHadDropout);

    reviewShownForTake = true;

    resized();
}

void MainComponent::hideReview()
{
    if (reviewOverlay.isVisible())
        reviewOverlay.setVisible (false);
}

//==============================================================================
// Recording and listen-back
//==============================================================================
juce::File MainComponent::getTakesDirectory() const
{
    const auto songDirectory = inChartMode() ? chart->getBaseDirectory() : juce::File();
    const auto songId = inChartMode() ? chart->getSongId() : juce::String();

    // Keyed to the student: a shared machine's takes folder must answer "what
    // did JORDAN sing", not only "what did this class sing".
    return settings->getTakesDirectory (songDirectory, songId,
                                        haveStudent ? student.name : juce::String());
}

void MainComponent::toggleRecording()
{
    auto& recorder = engine.getTakeRecorder();

    if (recorder.isRecording())
    {
        // Stopping the recording stops the take: they are the same act, and
        // leaving the song running after the recording ended would give a take
        // that covers only part of what the review describes.
        endTake (false);
        return;
    }

    if (! inChartMode() || practiceAudio.isBusy())
        return;
    setEditMode (false);

    // Recording while listening back would capture the previous take coming out
    // of the speakers.
    setListeningBack (false);

    const auto stamp = juce::Time::getCurrentTime().formatted ("take-%Y%m%d-%H%M%S");
    const auto destination = getTakesDirectory().getNonexistentChildFile (stamp, ".wav");

    // Resolve the new attempt's position before stamping the recording.
    if (engine.getBackingPlayer().hasFinished() || reviewShownForTake)
        seekSong (0.0);
    else if (engine.getBackingPlayer().isCountingIn())
        seekSong (currentChartTime()); // A recording must start with song audio.
    countingIn = false;

    scorer.reset();
    engine.getBackingPlayer().unloadTake();

    juce::String error;

    if (! recorder.start (destination, engine.getHostSampleRate(),
                          currentChartTime(), error))
    {
        footerLabel.setText ("Could not start recording: " + error,
                            juce::dontSendNotification);
        return;
    }

    recordButton.setButtonText ("Stop");
    loadedTakeFile = juce::File();
    listenButton.setEnabled (false);

    // Recording without the song running would produce a take with nothing to
    // compare it to, so pressing Rec starts the song as well.
    if (! songPlaying)
        setSongPlaying (true);
}

void MainComponent::stopRecording()
{
    auto& recorder = engine.getTakeRecorder();

    if (! recorder.isRecording())
        return;

    const auto finished = recorder.stop();

    recordButton.setButtonText ("Rec");

    if (finished == juce::File())
    {
        footerLabel.setText ("Nothing was recorded.", juce::dontSendNotification);
        return;
    }

    loadedTakeFile = finished;

    // Persist once, against the performance that produced this recording.
    // Viewing Review must never rewrite an earlier recording's results.
    const auto summary = scorer.buildSummary();
    lastTakeSummary = summary;
    haveLastTakeSummary = true;
    summaryTakeFile = finished;
    summaryHadDropout = recorder.hadDropout();
    const bool sidecarSaved = TakeRecorder::writeSidecar (
        finished, recorder.getStartChartSeconds(), chart->getSongId(), chart->getTitle(),
        summary.percentInTune, summary.meanCents, summary.headline(),
        practiceSpeed, chart->getPracticeTransposition());
    const bool historySaved = ! haveStudent || StudentProfiles::appendHistory (
        student.name, juce::Time::getCurrentTime().toISO8601 (true),
        chart->getSongId(), chart->getTitle(), summary.percentInTune,
        summary.meanCents, summary.headline(), finished);

    if (! sidecarSaved || ! historySaved)
        footerLabel.setText ("Audio saved, but its results could not be saved.",
                             juce::dontSendNotification);

    // Load it into the take deck straight away, so Listen is one click rather
    // than one click and a wait.
    juce::String error;

    if (engine.getBackingPlayer().loadTake (finished, recorder.getStartChartSeconds(), error))
        listenButton.setEnabled (true);
    else
        footerLabel.setText ("Recorded, but could not load it back: " + error,
                            juce::dontSendNotification);
}

void MainComponent::setListeningBack (bool shouldListen)
{
    auto& backing = engine.getBackingPlayer();

    if (shouldListen && ! backing.hasTake())
        return;

    if (shouldListen == listeningBack)
        return;

    listeningBack = shouldListen;

    // Unity for the take: it is the thing being listened to, not a reference
    // under something else.
    backing.setTakeGain (listeningBack ? 1.0f : 0.0f);

    listenButton.setButtonText (listeningBack ? "Stop" : "Listen");

    if (listeningBack)
    {
        if (songPlaying)
            setSongPlaying (false);

        // Start from where the recording began, so the take and the chart line
        // up. seekSong also clears the scores, which is correct: the run about to
        // happen is playback, not a performance.
        seekSong (backing.getTakeStartChartSeconds());
        setSongPlaying (true);
    }
    else if (songPlaying)
    {
        setSongPlaying (false);
    }
}

//==============================================================================
// Chart editing
//==============================================================================
void MainComponent::setEditMode (bool shouldEdit)
{
    if (shouldEdit && inChartMode())
    {
        if (practiceAudio.isBusy()) return;
        stopRecording();
        setSongPlaying (false);
        if (chart->getPracticeTransposition() != 0)
        {
            editAfterPreparation = true;
            changePracticeSettings (practiceSpeed, 0);
            return;
        }
    }
    if (editMode == shouldEdit)
        return;

    editMode = shouldEdit && inChartMode();

    editPanel.setVisible (editMode);
    highway.setEditMode (editMode);

    if (editMode)
    {
        // Start on whatever note is under the playhead: that is almost always
        // the one whose defect was just noticed.
        editPanel.selectNoteAtTime (currentChartTime());
        highway.setSelectedNoteId (editPanel.getSelectedNoteId());
        editPanel.setStatus ("Click a note on the highway to select it.");
    }
    else
    {
        highway.setSelectedNoteId (-1);
    }

    resized();
    repaint();
}

void MainComponent::chartEdited()
{
    if (! inChartMode())
        return;

    stopRecording();
    if (! chart->isModified()) drafts.discard (*chart);
    else preserveDraft();
    // The lyric strip caches which notes carry text, and the highway's zoom is
    // derived from the chart's range; both have to be told.
    lyricStrip.setChart (chart.get());
    lyricStrip.setAutoTranscribed (chart->getLyricSource() == "asr");
    lyricStrip.setVisible (lyricStrip.hasAnyLyrics());

    // The scores belong to the chart as it WAS. After an edit the note indices
    // can refer to different notes, and a score attached to the wrong note is
    // worse than no score, so the take AND its review are both discarded.
    scorer.setChart (chart.get());
    reviewShownForTake = false;
    haveLastTakeSummary = false;
    lastTakeSummary = {};
    reviewButton.setEnabled (false);

    highway.repaint();
    resized();
}

void MainComponent::saveChart()
{
    if (! inChartMode())
        return;
    editPanel.commitPendingEdits();

    //-------------------------------------------------------------------------
    // A generated exercise has no file behind it, so saving one means choosing
    // where it goes. Offering that rather than refusing is worth it: a warm-up
    // you liked at a particular tempo and root becomes an ordinary song in the
    // library, and the offline tools can then treat it as one.
    //-------------------------------------------------------------------------
    if (chart->getSourceFile() == juce::File())
    {
        const auto suggested = settings->getSongLibraryRoot()
                                  .getChildFile (chart->getSongId().isNotEmpty()
                                                   ? chart->getSongId()
                                                   : juce::String ("exercise"))
                                  .getChildFile ("chart.json");

        chooser = std::make_unique<juce::FileChooser> ("Save this chart as...",
                                                       suggested, "*.json");

        chooser->launchAsync (juce::FileBrowserComponent::saveMode
                                | juce::FileBrowserComponent::warnAboutOverwriting,
                              [this] (const juce::FileChooser& fc)
                              {
                                  const auto target = fc.getResult();

                                  if (target == juce::File())
                                      return;

                                  juce::String error;

                                  if (ChartWriter::save (*chart, target, error))
                                  {
                                      drafts.discard (*chart);
                                      chart->setSourceFile (target);
                                      chart->markSaved();
                                      editPanel.refresh();
                                      editPanel.setStatus ("Saved to " + target.getFileName());
                                  }
                                  else
                                  {
                                      editPanel.setStatus (error);
                                  }
                              });

        return;
    }

    juce::String error;

    if (ChartWriter::save (*chart, {}, error))
    {
        drafts.discard (*chart);
        chart->markSaved();
        editPanel.refresh();

        editPanel.setStatus (error.isNotEmpty()
                               ? error
                               : "Saved. Previous version kept as chart.json.bak.");
    }
    else
    {
        editPanel.setStatus (error);
    }
}

bool MainComponent::preserveDraft()
{
    editPanel.commitPendingEdits();
    if (chart == nullptr || ! chart->isModified()) return true;
    if (drafts.save (*chart)) return true;
    editPanel.setStatus ("Could not save recovery draft. Save the chart before leaving.");
    footerLabel.setText ("Could not save recovery draft. Save the chart before leaving.",
                         juce::dontSendNotification);
    return false;
}

void MainComponent::showDraftMenu()
{
    if (! preserveDraft()) return;
    auto files = drafts.list();
    juce::PopupMenu menu;
    menu.setLookAndFeel (&lookAndFeel);
    for (int i = 0; i < files.size(); ++i)
    {
        const auto data = juce::JSON::parse (files[i]);
        menu.addItem (i + 1, data["title"].toString() + "  " + data["savedAt"].toString());
    }
    const juce::Component::SafePointer<MainComponent> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (overflowButton),
        [safe, files] (int choice)
        {
            if (safe == nullptr || choice <= 0 || choice > files.size()) return;
            juce::String error;
            auto recovered = safe->drafts.load (files[choice - 1], error);
            if (recovered != nullptr) safe->loadChartData (std::move (recovered));
            else safe->footerLabel.setText (error, juce::dontSendNotification);
        });
}

double MainComponent::countInBpm() const
{
    return (chartIsExercise ? exerciseSpec.bpm : chart != nullptr ? chart->getBpm() : 120.0)
            * practiceSpeed;
}

void MainComponent::changePracticeSettings (double speed, int semitones)
{
    if (! inChartMode() || practiceAudio.isBusy()) return;
    const auto delta = semitones - chart->getPracticeTransposition();
    if (chart->getLowestMidi() + delta < 0 || chart->getHighestMidi() + delta > 127) return;
    stopRecording();
    setSongPlaying (false);
    setListeningBack (false);
    practicePosition = currentChartTime();
    playButton.setEnabled (false);
    recordButton.setEnabled (false);
    practiceAudio.start (practiceBacking, practiceReference, speed, semitones);
}

void MainComponent::finishPracticePreparation (std::shared_ptr<PracticeAudio::Result> result)
{
    if (! inChartMode()) return;
    playButton.setEnabled (true);
    recordButton.setEnabled (true);
    if (result->error.isNotEmpty())
    {
        editAfterPreparation = false;
        footerLabel.setText (result->error, juce::dontSendNotification);
        return;
    }
    auto& backing = engine.getBackingPlayer();
    backing.unload();
    juce::String error;
    if (result->backing != juce::File()) backing.load (result->backing, error);
    if (result->reference != juce::File()) backing.loadReference (result->reference, error);
    practiceRender = std::move (result);
    practiceSpeed = practiceRender->speed;
    backing.setPlaybackSpeed (practiceSpeed);
    chart->setPracticeTransposition (practiceRender->semitones);
    loadedTakeFile = {};
    summaryTakeFile = {};
    haveLastTakeSummary = false;
    listenButton.setEnabled (false);
    scorer.setChart (chart.get());
    highway.setChart (chart.get());
    applyNamingMode();
    pushGuideVocalGain();
    seekSong (practicePosition);
    if (editAfterPreparation)
    {
        editAfterPreparation = false;
        setEditMode (true);
    }
    footerLabel.setText (error.isEmpty() ? "Practice audio ready. Press Play." : error,
                         juce::dontSendNotification);
}

} // namespace pr
