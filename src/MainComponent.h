/*
  ==============================================================================

    MainComponent.h
    Practice Room — M1

    The message-thread half of the loop.

    Driven by juce::VBlankAttachment, NOT a 60 Hz juce::Timer. A free-running
    timer beats against non-60 Hz displays and produces visible judder; the
    vblank callback fires once per actual display refresh, inline just before
    JUCE's paint cycle. (The one Timer in this project is the 4 Hz theme.json
    poll in Theme, where a Timer is the correct tool.)

    Per vblank:
      1. drain the PitchEstimate FIFO
      2. run the 1-Euro display filter over the drained values
      3. push them into the lane's ~600 ms ring
      4. feed the scorer, in chart time
      5. repaint the LANE ONLY

  ==============================================================================
*/

#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <functional>
#include <limits>

#include "AudioEngine.h"
#include "audio/PracticeAudio.h"
#include "app/AppSettings.h"
#include "app/Instrument.h"
#include "app/NativeFullScreen.h"
#include "app/StudentProfile.h"
#include "chart/Chart.h"
#include "chart/ChartDrafts.h"
#include "dsp/OneEuroFilter.h"
#include "exercise/ExerciseDiagram.h"
#include "exercise/ExerciseLibrary.h"
#include "import/SongImporter.h"
#include "score/TakeScorer.h"
#include "ui/ChartEditPanelComponent.h"
#include "ui/ExerciseDiagramComponent.h"
#include "ui/ImportOverlayComponent.h"
#include "ui/LyricStripComponent.h"
#include "ui/NoteHighwayComponent.h"
#include "ui/NoteNaming.h"
#include "ui/PianoKeyboardComponent.h"
#include "ui/PitchLaneComponent.h"
#include "ui/PracticeRoomLookAndFeel.h"
#include "ui/RangeResultOverlayComponent.h"
#include "ui/ReviewOverlayComponent.h"
#include "ui/StudentPickerOverlayComponent.h"
#include "ui/Theme.h"
#include "ui/TransportBarComponent.h"

namespace pr
{

class MainComponent final : public juce::AudioProcessorEditor,
                                 private juce::ChangeListener,
                                 private juce::KeyListener
{
public:
    explicit MainComponent (AudioEngine&);
    ~MainComponent() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    /** Re-registers the full-screen shortcut on whatever window now owns this
        editor. See attachKeyListener(). */
    void parentHierarchyChanged() override;

private:
    friend struct PracticeRoomIntegrationTest;
    void onVBlank();
    void changeListenerCallback (juce::ChangeBroadcaster*) override;

    //== Full screen ===========================================================
    /** THE WHOLE SCREEN, not a maximised window.

        The standalone wrapper builds its window with a minimise button and a
        close button and nothing else — there is no maximise box to reach for,
        which is why this had to be added rather than merely allowed. And a
        maximised window would not be the right answer anyway: this app is used
        from several feet away, standing up, with an instrument in both hands,
        and the two centimetres of title bar are two centimetres of highway.

        juce::Desktop's kiosk mode rather than ResizableWindow::setFullScreen:
        the latter is a maximise on X11 and leaves the title bar and the panel
        where they are. */
    bool isFullScreen() const noexcept;
    void setFullScreen (bool shouldBeFullScreen);
    void toggleFullScreen() { setFullScreen (! isFullScreen()); }

    /** F11 toggles, Escape leaves. Registered on the TOP-LEVEL WINDOW, not on
        this component: JUCE delivers a key press to the focused component and
        walks up from there, and with focus on a slider — or on nothing at all,
        which is the state the app opens in — that walk never reaches an editor
        that only listens to itself. */
    bool keyPressed (const juce::KeyPress&, juce::Component*) override;
    void attachKeyListener();

    /** The KeyListener overload above HIDES Component::keyPressed(KeyPress),
        which is a different virtual with the same name. Unhidden explicitly
        rather than left to the -Woverloaded-virtual warning: a component whose
        own key handling silently stopped being reachable is a bug that only
        shows up as a shortcut that used to work. */
    using juce::Component::keyPressed;

    void applyTheme();
    void updateFooter();

    /** Rebuilds the header's right-hand status from the instrument and student
        currently in force. Cheap; called at every point either can change. */
    void updateHeaderStatus();
    void syncParametersToLane();

    //== M3: chart mode ========================================================
    void openChartChooser();
    void loadChart (const juce::File&);
    void unloadChart();
    void loadChartData (std::unique_ptr<Chart>);
    void showDraftMenu();
    bool preserveDraft();
    bool inChartMode() const noexcept { return chart != nullptr; }

    /** Everything shared between loading a chart from disk and generating an
        exercise. Returns the footer summary text. */
    juce::String installChart (std::unique_ptr<Chart> newChart);

    //== M3.5: importing a song from an audio file ============================
    void openAudioChooser();
    void beginImport (const juce::File& audioFile);

    void setSongPlaying (bool shouldPlay);
    void pushGuideVocalGain();
    void changePracticeSettings (double speed, int semitones);
    void finishPracticePreparation (std::shared_ptr<PracticeAudio::Result>);
    double countInBpm() const;
    void pushMonitorLevel();
    void seekSong (double chartSeconds);

    //== Scrubbing and section looping ========================================
    /** Pushes the loop into the transport bar and syncs the Loop button. */
    void setLoop (double startSeconds, double endSeconds, bool enabled);

    /** The Loop button. Arming with no region yet picks the phrase the playhead
        is in — the section you want to drill is almost always the one you just
        sang, and making the user draw a region before the button does anything
        would be a control that appears broken the first time it is pressed. */
    void toggleLoop();

    /** Start and end of the phrase containing `t`, falling back to a fixed
        window around it when the chart has no phrases. Returns false when there
        is nothing sensible to loop. */
    bool phraseRangeAt (double t, double& start, double& end) const;

    /** Wraps the playhead when a running take reaches the end of the loop.
        Called from the vblank. Returns true if it seeked. */
    bool applyLoopWrap();

    /** Jumps back by kRewindSeconds, clamped at zero (or at the loop start
        while a loop is armed — a rewind out of the section you are drilling is
        not a rewind, it is losing your place). */
    void rewind();

    //== Exercises =============================================================
    void showExerciseMenu();
    void loadExercise (const ExerciseSpec&);

    /** Rebuilds the loaded exercise from the current settings — root, tempo,
        length and naming vocabulary. No-op unless an exercise is loaded and it
        belongs to the selected instrument. */
    void regenerateCurrentExercise();

    /** Makes `name` the active instrument: persists it, switches the analysis
        between pitch and onset modes and retargets the detector's search
        range. Unknown names are ignored rather than coerced. Called once from
        the constructor with whatever was persisted. */
    void applyInstrument (const juce::String& name);

    /** Profile of the currently-selected instrument. */
    const InstrumentProfile& currentProfile() const noexcept { return *profile; }

    //== Students ==============================================================
    /** Shows the name picker over the playing area. `atLaunch` only changes
        the subtitle: a first-run picker must not imply something was skipped. */
    void showStudentPicker (bool atLaunch);

    /** Makes `name` the active student: loads (or creates) the profile and
        applies every value it carries. */
    void chooseStudent (const juce::String& name);

    /** Pushes the loaded profile into the settings, sliders and engine. */
    void applyStudentProfile();

    /** Snapshots the profile-carrying values back into students/<name>.json.
        Cheap enough to call at every change point rather than trying to track
        which of them moved. */
    void persistStudent();

    /** The starting-note bounds for THIS PERSON: the instrument menu
        intersected with their measured range when there is one. Until a range
        is measured this is exactly the instrument's own menu — an unmeasured
        range must never constrain anything. */
    void effectiveRootBounds (int& lowest, int& highest) const;

    /** The root an exercise should be generated on: the remembered root,
        clamped to effectiveRootBounds(), then nudged until the whole exercise
        fits inside the student's measured range. This is what makes "sing your
        lowest and highest once" transpose every later warm-up automatically. */
    int rootForGeneration (ExerciseSpec::Kind kind) const;

    /** Reads settings->getNoteNamingMode() plus the current chart's key into
        the highway. Called whenever either input changes. */
    void applyNamingMode();

    //== Range finder ==========================================================
    /** Guided capture of the student's comfortable range: sing the lowest
        comfortable note, hold; then the highest. Runs off the same estimates
        the free-play lane already drains, so there is no second analysis path
        to disagree with it. */
    enum class RangeStage { off, waitingLow, capturingLow, waitingHigh, capturingHigh };

    void beginRangeFinder();
    void cancelRangeFinder();
    void layoutRangePanel();

    /** The finder's REVIEW SCREEN, shown the moment both ends are captured.

        The measurement used to land in the footer, one line, alongside the
        clarity number, overwritten by the next frame — which for the most
        personal thing the app measures is the wrong place by a wide margin.
        See RangeResultOverlayComponent.h. */
    void showRangeResult();
    void hideRangeResult();

    /** Per-estimate step of the capture state machine, driven from the vblank.
        Unvoiced or low-clarity estimates are simply ignored. */
    void updateRangeFinder (float smoothedMidi, float clarity, double streamTime);

    /** The median of the samples gathered so far, rounded to a semitone. */
    int capturedMedianMidi() const;

    /** Whether this exercise belongs to the selected instrument — i.e. whether
        a settings change from the menu can legitimately regenerate it. */
    bool belongsToCurrentInstrument (ExerciseSpec::Kind kind) const;

    /** "How to play" call-out for the loaded exercise.

        TWO WAYS OF SAYING THE SAME THING, because an instruction only helps
        if it arrives in a form you can use at the moment you get it:

          - a DIAGRAM of the shape, derived from the exercise's own chart
            (ExerciseDiagram) — the fretboard box, the keys, the sticking;
          - the WORDS, which carry what a picture cannot: why, and what to
            listen for.

        Shown automatically the FIRST time a given exercise is loaded (not on
        tempo/length regenerations), and again from the overflow menu. */
    void showExerciseHowTo();
    void layoutHowToPanel();

    //== Controls that are not on the toolbar ==================================
    /** The tools that are not part of singing: add a song, edit the chart, open
        the theme file. All three are things you do BETWEEN takes, and each one
        was costing a permanent button on a bar the singer looks at while they
        are actually singing. */
    void showOverflowMenu();

    /** The built-in themes, off the overflow menu. Picking one REWRITES
        theme.json — see Theme::applyPreset. */
    void showThemeMenu();

    /** Monitor and Guide levels, in a call-out under the Levels button.

        They are sliders and sliders are wide — the two of them were most of a
        control row on their own, which is what forced the transport onto a
        second row and cost the highway 30-odd pixels of height. Behind a button
        they cost one click when you change a level, which is a thing you do
        once a session, not once a phrase. */
    void showLevelsPanel();
    void layoutLevelsPanel();

    /** Output and input latency offsets, in a call-out off the overflow menu.

        Behind the overflow rather than on the toolbar because calibrating is a
        thing you do ONCE per set of headphones, not once a session — and the
        toolbar is what the singer looks at while they are actually singing. */
    void showLatencyPanel();
    void layoutLatencyPanel();

    /** Reads the two sliders into the cached seconds values and persists them. */
    void pushLatencyOffsets();

    /** Fills the sliders in from whatever the audio driver reports.

        Only ever a STARTING POINT. A driver reports its own buffering; it knows
        nothing about what happens after the samples leave it, so on Bluetooth
        this recovers a few milliseconds out of a couple of hundred. */
    void fillLatencyFromDriver();

    /** Shows `panel` in a CallOutBox anchored to `anchor`, owned by `slot`. */
    void showCallout (juce::Component& panel, const juce::Component& anchor,
                      std::unique_ptr<juce::CallOutBox>& slot);

    /** Shows `panel` in a CallOutBox in the MIDDLE of the window, arrowless.

        For the one panel that is not a control's annotation but a thing you
        stop and read. A call-out pinned to the Exercises button put a page of
        text against the top-left corner, which on a full-screen window is the
        far edge of a metre of glass. */
    void showCentredCallout (juce::Component& panel,
                             std::unique_ptr<juce::CallOutBox>& slot);

    /** The modal plumbing both of the above share. `targetArea` is in THIS
        component's coordinates, which is what CallOutBox wants when it is
        given a parent. */
    void showCalloutAt (juce::Component& panel, juce::Rectangle<int> targetArea,
                        std::unique_ptr<juce::CallOutBox>& slot);

    /** Width of the toggle column in the Levels call-out, measured from the
        labels themselves rather than tabulated. */
    int levelsLabelColumnWidth() const;

    /** True when the controls need a second row: chart mode on a window too
        narrow to hold the transport beside the library buttons. */
    bool usesTwoRows() const noexcept;

    /** Header plus however many control rows there are. Shared by paint(),
        resized() and the overlay geometry, which have to agree or the overlays
        cover the toolbar. */
    int controlsBandHeight() const noexcept;

    //== Scoring and review ===================================================
    /** Called when the take ends, by whatever means. `automatic` distinguishes
        "the song ran out" from "the user asked to see the review", which changes
        whether an empty take is worth showing a screen for. */
    void endTake (bool automatic);
    void showReview();
    void hideReview();

    //== Recording and listen-back ============================================
    void toggleRecording();
    void stopRecording();
    void setListeningBack (bool shouldListen);
    juce::File getTakesDirectory() const;

    //== Chart editing =========================================================
    void setEditMode (bool shouldEdit);
    void saveChart();
    void chartEdited();

    /** Chart-time position of the now-line, derived from the AUDIO STREAM clock
        rather than wall-clock. Estimates arrive at a steady 125 Hz even during
        silence, so the stream is a drift-free master and it is already the
        timebase the pitch samples are stamped in. */
    double currentChartTime() const noexcept;

    /** Chart time the singer is EXPERIENCING: currentChartTime() less the
        output-latency offset, because audio written to the buffer now does not
        reach their ears until later.

        Kept separate from currentChartTime() rather than folded into it, and
        that separation is load-bearing. currentChartTime() is transport TRUTH
        and is what pause, resume, seek and the end-of-take test are written
        against; pausing into a compensated value and resuming out of it would
        walk the song backwards by the offset on every pause. So: anything the
        singer looks at or is scored against uses this one, anything that moves
        the transport uses the raw one. */
    double perceivedChartTime() const noexcept;

    //==========================================================================
    AudioEngine& engine;
    juce::SharedResourcePointer<Theme> theme;
    juce::SharedResourcePointer<AppSettings> settings;

    /** DECLARED BEFORE EVERY CHILD COMPONENT, so it is destroyed after them.
        A LookAndFeel that dies while a component still points at it is a
        use-after-free in Component's destructor, and the editor's own
        setLookAndFeel(nullptr) only covers the children it owns directly — a
        CallOutBox in flight is not one of them. */
    PracticeRoomLookAndFeel lookAndFeel { *theme };

    /** Never null: points into the static profile table, and only ever moves
        through applyInstrument(). */
    const InstrumentProfile* profile = &Instruments::getDefault();

    PitchLaneComponent lane;
    NoteHighwayComponent highway { *theme };
    PianoKeyboardComponent keyboard { *theme };
    TransportBarComponent transportBar { *theme };
    LyricStripComponent lyricStrip { *theme };
    ImportOverlayComponent importOverlay { *theme };
    ReviewOverlayComponent reviewOverlay { *theme };
    RangeResultOverlayComponent rangeResult { *theme };
    ChartEditPanelComponent editPanel { *theme };
    StudentPickerOverlayComponent studentPicker { *theme };

    /** The student whose profile is active. `haveStudent` gates every read and
        write of it: with no student, behaviour is exactly what it was before
        profiles existed. */
    StudentProfile student;
    bool haveStudent = false;

    /** Its callbacks touch members declared after it, so the editor's
        destructor clears them and cancels explicitly rather than relying on
        member destruction order. */
    SongImporter importer;
    PracticeAudio practiceAudio;
    PracticeAudio::Source practiceBacking, practiceReference;
    std::shared_ptr<PracticeAudio::Result> practiceRender;
    double practiceSpeed = 1.0, practicePosition = 0.0;
    int countInBeats = 0;
    bool countingIn = false;
    bool editAfterPreparation = false;

    ChartDrafts drafts;
    std::unique_ptr<Chart> chart;
    std::unique_ptr<juce::FileChooser> chooser;   // MUST be a member: a stack-local
                                                  // FileChooser silently never appears.

    /** Per-note results for the take in progress. Lives here rather than on the
        engine because it is fed from, and read by, the message thread only. */
    TakeScorer scorer;

    bool   songPlaying = false;
    double songAnchorStream = 0.0;    // stream seconds at chart t=0
    double pausedChartTime = 0.0;
    double lastAnimationStream = 0.0;

    /** The section being drilled. `loopEnd <= loopStart` means no region.

        Held here rather than read back off the transport bar because the bar is
        a VIEW — it is hidden by the theme, and by free-sing mode, and looping
        must not stop working because the strip that draws it is not on screen. */
    double loopStartSeconds = 0.0, loopEndSeconds = 0.0;
    bool   loopEnabled = false;

    /** True when the loaded chart was GENERATED rather than read from a file.
        It has no chart.json behind it, so saving an edit needs a destination
        and unloading it does not need to touch the library. */
    bool chartIsExercise = false;

    /** The spec of the generated exercise, kept so it can be regenerated at a
        new root or tempo without re-picking it from the menu. */
    ExerciseSpec exerciseSpec;

    /** The menu's filtered exercise list, rebuilt each time the menu opens and
        read by its callback: the item ids are indices into THIS, not into the
        full library, so the numbering survives per-instrument filtering. */
    std::vector<ExerciseLibrary::Definition> exerciseKinds;

    /** True while playing a recorded take back. Scoring is suspended: the mic is
        hearing a room with a recording in it, and crediting that to the singer
        would report a performance nobody gave. */
    bool listeningBack = false;

    /** Set once a take has ended and its review has been shown, so the automatic
        end-of-song trigger cannot fire the same review twice. */
    bool reviewShownForTake = false;

    /** The finished take's analysis, kept so it survives listen-back.

        Listening back seeks the transport, and a seek resets the scorer — a
        score stitched from two attempts describes a performance nobody gave. But
        that would also mean "Listen back" silently destroyed the review it was
        launched from, so the summary is retained here and only discarded when the
        singer actually starts a NEW take. */
    TakeSummary lastTakeSummary;
    bool haveLastTakeSummary = false;

    bool editMode = false;

    juce::File loadedTakeFile, summaryTakeFile;
    bool summaryHadDropout = false;

    /** The window the full-screen shortcut is registered on. A SafePointer
        because the editor can outlive a reparenting and must not hand a
        removeKeyListener() to an address that is no longer a component. */
    juce::Component::SafePointer<juce::Component> keyTarget;

    /** Where the window was before it went full screen. Empty means it never
        has. */
    juce::Rectangle<int> windowedBounds;

    juce::Label  titleLabel;

    /** Right end of the header: which instrument, and whose session.

        THE HEADER USED TO REPEAT THE WINDOW TITLE. In free play it said
        "Practice Room" — which the OS title bar two centimetres above it was
        already saying — while the two pieces of state that actually change what
        every control does, the selected instrument and the selected student,
        appeared nowhere in the window at all. You could not tell whether the
        detector was listening for a bass or a piccolo without opening the
        Exercises menu to look. */
    juce::Label  headerStatus;
    juce::Label  noteCaption;
    juce::ComboBox noteSelector;
    juce::ToggleButton freeSingToggle { "Free Play" };
    juce::TextButton loadChartButton { "Load chart..." };
    juce::TextButton exerciseButton { "Exercises..." };
    juce::TextButton playButton { "Play" };
    juce::TextButton restartButton { "|<" };
    juce::TextButton rewindButton { "<<" };
    juce::TextButton loopButton { "Loop" };
    juce::TextButton levelsButton { "Levels" };
    juce::TextButton recordButton { "Rec" };
    juce::TextButton listenButton { "Listen" };
    juce::TextButton reviewButton { "Review" };
    juce::TextButton overflowButton { "..." };
    juce::Label  footerLabel;

    //== The call-outs =========================================================
    /** Holds a group of controls so they can be shown together in a call-out. A
        named class rather than a bare Component only so that resizing it lays
        its children out — the editor owns the layout, as it does for everything
        else on the toolbar.

        ONE class taking a layout function, rather than one class per call-out:
        a second near-copy of the same four lines is how the two would drift
        apart. */
    class CalloutPanel final : public juce::Component
    {
    public:
        explicit CalloutPanel (std::function<void()> layoutFn)
            : layout (std::move (layoutFn)) {}

        void resized() override { if (layout != nullptr) layout(); }

    private:
        std::function<void()> layout;
    };

    CalloutPanel levelsPanel  { [this] { layoutLevelsPanel(); } };
    CalloutPanel latencyPanel { [this] { layoutLatencyPanel(); } };
    CalloutPanel howToPanel   { [this] { layoutHowToPanel(); } };
    CalloutPanel rangePanel   { [this] { layoutRangePanel(); } };

    /** The range finder's current instruction, e.g. "Sing your LOWEST
        comfortable note and hold it..." */
    juce::Label rangePrompt;

    /** Voiced pitch samples gathered for the stage in progress. Small (a few
        hundred floats over ~2.5 s), so sorting for the median is free. */
    std::vector<float> rangeSamples;
    double rangeCaptureStart = 0.0;

    /** Clarity floor in force while the finder is up. A lowest note is the
        breathiest, creakiest singing anyone does all day, and at the normal
        gate it often never reads as pitch — which stalls the finder on its
        first prompt forever. The gate is widened while capturing and restored
        on exit; the 2.5-second median does the cleaning instead. */
    float rangeClarityFloor = 0.85f;

    /** Half-second step last shown in the capture countdown, so the prompt
        string is rebuilt at 2 Hz rather than at the 125 Hz estimate rate.
        -1 == nothing shown for the stage in progress. */
    int lastRangePromptStep = -1;

    /** The how-to text. A read-only multiline editor styled as a label —
        juce::Label is single-line by contract, and instructions do not fit in
        one line. Configured (colours, borders) in the constructor. */
    juce::TextEditor howToText;

    /** The exercise's shape, drawn. Sits ABOVE the words in the call-out: the
        picture is what you check while playing, the words are what you read
        once. */
    ExerciseDiagramComponent howToDiagram { *theme };

    juce::Label      howToTitle;

    /** Kind of the exercise whose how-to was last shown, as its raw value, so
        picking tempo/length on the SAME exercise does not re-pop the panel at
        the user every regeneration. -1 == nothing shown yet. */
    int lastHowToKind = -1;

    /** Cached character count of the how-to text, for sizing the panel. */
    int howToLength = 0;

    juce::ToggleButton monitorToggle { "Monitor" };
    juce::Slider monitorLevel { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
    juce::ToggleButton guideVocalToggle { "Guide" };
    juce::Slider guideVocalLevel { juce::Slider::LinearHorizontal,
                                   juce::Slider::TextBoxRight };

    juce::Label  outputLatencyCaption;
    juce::Slider outputLatency { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
    juce::Label  inputLatencyCaption;
    juce::Slider inputLatency { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
    juce::TextButton latencyDriverButton { "From driver" };
    juce::Label  latencyHint;

    /** Cached in SECONDS so the vblank does not touch PropertiesFile or a
        Slider 60 times a second. Written only by pushLatencyOffsets(). */
    double outputLatencySeconds = 0.0;
    double inputLatencySeconds  = 0.0;

    /** Declared AFTER the panels they display, so they are destroyed BEFORE
        them. A CallOutBox constructed this way does not own its content. */
    std::unique_ptr<juce::CallOutBox> levelsCallout;
    std::unique_ptr<juce::CallOutBox> latencyCallout;
    std::unique_ptr<juce::CallOutBox> howToCallout;
    std::unique_ptr<juce::CallOutBox> rangeCallout;

    /** Which end of the voice is being captured. Off unless the range finder
        was started from the overflow menu and its call-out is still up — the
        call-out doubling as the cancel button means there is exactly one exit
        path to keep honest. */
    RangeStage rangeStage = RangeStage::off;

    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> noteAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>   freeSingAttachment;

    //== vblank scratch — all preallocated ====================================
    static constexpr int kDrainCapacity = 512;
    std::array<PitchEstimate, (size_t) kDrainCapacity> drainBuffer {};

    /** The 1-Euro filter lives here, not on the worker thread. See the long
        comment in MainComponent.cpp — the shared PitchEstimate contract carries a
        single fracMidi field, and it has to be the RAW value so the trail can
        show honest vibrato. Running the filter over the drained sequence is
        numerically identical to running it in the worker. */
    OneEuroFilter smoother;

    double lastEstimateTime  = 0.0;
    bool   haveLastEstimate  = false;

    /** Newest smoothed pitch of the drain, in TRUE fractional MIDI (NaN when
        unvoiced). The keyboard's marker needs the unfolded value — see the
        vblank. */
    float  newestSmoothedMidi = std::numeric_limits<float>::quiet_NaN();
    juce::uint32 lastFooterUpdateMs = 0;
    bool   suppressToleranceSync = true;   // don't clobber saved state on first load

    // Declared LAST so it is destroyed FIRST: the callback captures `this` and
    // touches every member above.
    juce::VBlankAttachment vblank;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};

} // namespace pr
