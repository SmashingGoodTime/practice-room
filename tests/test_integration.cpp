#include "MainComponent.h"
#include "app/DataDirectory.h"
#include "chart/ChartDrafts.h"
#include <iostream>
#include <cstdlib>
#include <cmath>

namespace
{
int checks = 0, failures = 0;
void check (bool condition, const char* message)
{
    ++checks;
    if (! condition) ++failures;
    std::cout << (condition ? "[PASS] " : "[FAIL] ") << message << std::endl;
}
void env (const char* name, const juce::String& value)
{
#if JUCE_WINDOWS
    _putenv_s (name, value.toRawUTF8());
#else
    setenv (name, value.toRawUTF8(), 1);
#endif
}
bool pumpUntil (std::function<bool()> done, int timeoutMs)
{
    const auto until = juce::Time::getMillisecondCounterHiRes() + timeoutMs;
    while (! done() && juce::Time::getMillisecondCounterHiRes() < until)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
    return done();
}
constexpr double rate = 48000.0;
juce::AudioBuffer<float> tone (double seconds = 2.0)
{
    juce::AudioBuffer<float> result (2, (int) (seconds * rate));
    for (int i = 0; i < result.getNumSamples(); ++i)
    {
        const float value = 0.2f * (float) std::sin (juce::MathConstants<double>::twoPi * 220.0 * i / rate);
        result.setSample (0, i, value);
        result.setSample (1, i, value * 0.5f);
    }
    return result;
}
juce::File writeTone (const juce::File& folder)
{
    auto file = folder.getChildFile ("backing.wav");
    std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
    juce::WavAudioFormat format;
    auto writer = format.createWriterFor (stream, juce::AudioFormatWriterOptions()
        .withSampleRate (rate).withNumChannels (2).withBitsPerSample (24));
    auto buffer = tone();
    if (writer) writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples());
    return file;
}
juce::File writeChart (const juce::File& folder)
{
    auto file = folder.getChildFile ("chart.json");
    file.replaceWithText (R"json({"schemaVersion":"1.0",
        "song":{"id":"integration","title":"Integration song","durationSeconds":2,
                "tuningHz":440,"bpm":120,"backingAudio":"backing.wav","key":0},
        "generator":{"lyricSource":"asr","custom":"keep me"},
        "notes":[{"id":0,"startSeconds":0,"durationSeconds":0.9,"midi":60,"syllable":"one","phraseId":0},
                 {"id":1,"startSeconds":1,"durationSeconds":0.9,"midi":62,"syllable":"two","phraseId":0}],
        "phrases":[{"id":0,"startSeconds":0,"endSeconds":1.9,"text":"one two","noteIds":[0,1]}]})json");
    return file;
}
void testEditing (const juce::File& folder)
{
    juce::String error;
    const auto file = writeChart (folder);
    auto chart = pr::Chart::loadFrom (file, error);
    check (chart != nullptr, "chart fixture loads");
    if (! chart) return;
    chart->setNoteMidi (0, 65);
    check (chart->undo() && chart->getNotes()[0].midi == 60 && ! chart->isModified(),
           "undo restores pitch and the original save point");
    check (chart->redo() && chart->getNotes()[0].midi == 65 && chart->isModified(),
           "redo restores pitch and dirty state");
    chart->markSaved();
    chart->setPhraseText (0, "hello world");
    check (chart->undo() && ! chart->isModified() && chart->getNotes()[0].syllable == "one",
           "phrase undo restores text, provenance, and saved state");
    check (chart->redo() && chart->getNotes()[0].syllable == "hello", "phrase redo works");
    chart->undo();
    chart->setNoteMidi (0, 64);
    check (! chart->canRedo(), "new edit clears redo branch");
    pr::ChartDrafts drafts (folder.getChildFile ("drafts"));
    check (drafts.save (*chart) && drafts.matchesSource (*chart), "draft is saved against source fingerprint");
    auto restored = drafts.load (drafts.fileFor (*chart), error);
    check (restored && restored->getNotes()[0].midi == 64 && restored->getSourceFile() == file
            && restored->isModified(), "draft restores edits and original audio directory");
    chart->setPracticeTransposition (12);
    auto json = pr::ChartWriter::toJson (*chart, juce::JSON::parse (file));
    check ((int) json["notes"][0]["midi"] == 64 && chart->getNotes()[0].midi == 76,
           "practice transposition does not change saved chart pitches");
    chart->setPracticeTransposition (0);
    file.appendText ("\n ");
    check (! drafts.matchesSource (*chart), "changed source does not silently receive a stale draft");
    chart->markSaved();
    check (drafts.save (*chart) && ! drafts.fileFor (*chart).exists(), "saved chart removes recovery draft");
}
void testAudio()
{
    pr::PracticeAudio::Source source;
    source.samples = std::make_shared<juce::AudioBuffer<float>> (tone());
    source.sampleRate = rate;
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    for (const auto settings : { std::pair { 0.5, 0 }, std::pair { 0.75, 12 }, std::pair { 1.5, -12 } })
    {
        auto result = pr::PracticeAudio::render (source, source, settings.first, settings.second);
        check (result->error.isEmpty(), "practice audio renders successfully");
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (result->backing));
        std::unique_ptr<juce::AudioFormatReader> guide (formats.createReaderFor (result->reference));
        check (reader != nullptr && guide != nullptr, "both practice decks are readable");
        if (! reader || ! guide) continue;
        check (std::abs ((double) reader->lengthInSamples - 96000.0 / settings.first) <= 1
                && guide->lengthInSamples == reader->lengthInSamples,
               "speed changes duration exactly and keeps the guide aligned");
        juce::AudioBuffer<float> measured (2, 24000);
        reader->read (&measured, 0, 24000, 16000, true, true);
        int crossings = 0;
        for (int i = 1; i < measured.getNumSamples(); ++i)
            if (measured.getSample (0, i - 1) <= 0 && measured.getSample (0, i) > 0) ++crossings;
        const auto frequency = crossings * rate / measured.getNumSamples();
        const auto expected = 220.0 * std::pow (2.0, settings.second / 12.0);
        check (std::abs (frequency - expected) < 4.0,
               "rendered pitch follows transpose and is independent of speed");
        check (std::abs (measured.getRMSLevel (0, 0, 24000)
                        / measured.getRMSLevel (1, 0, 24000) - 2.0f) < 0.1f,
               "time processing preserves stereo channel balance");
        reader.reset(); guide.reset();
        const auto temporary = result->backing;
        result.reset();
        check (! temporary.exists(), "temporary practice audio is released");
    }
    auto burst = std::make_shared<juce::AudioBuffer<float>> (tone());
    burst->clear (0, 24000);
    burst->clear (72000, 24000);
    pr::PracticeAudio::Source burstSource;
    burstSource.samples = burst;
    auto stretchedBurst = pr::PracticeAudio::render (burstSource, {}, 0.5, 0);
    std::unique_ptr<juce::AudioFormatReader> burstReader (formats.createReaderFor (stretchedBurst->backing));
    if (burstReader)
    {
        juce::AudioBuffer<float> samples (2, (int) burstReader->lengthInSamples);
        burstReader->read (&samples, 0, samples.getNumSamples(), 0, true, true);
        int first = samples.getNumSamples(), last = 0;
        for (int i = 0; i < samples.getNumSamples(); ++i)
            if (std::abs (samples.getSample (0, i)) > 0.04f) { first = juce::jmin (first, i); last = i; }
        check (std::abs (first / rate - 1.0) < 0.065 && std::abs (last / rate - 3.0) < 0.065,
               "time-stretch latency is trimmed so onsets and tails stay aligned");
    }
    else check (false, "stretched burst is readable");
    auto cancelled = pr::PracticeAudio::render (source, {}, 0.5, 0, [] { return true; });
    check (cancelled->error.isNotEmpty(), "practice rendering supports cancellation");

    pr::BackingPlayer backing;
    backing.prepare (rate, 240);
    backing.loadFromBuffer (*source.samples, rate, "test");
    backing.start (2, 120);
    juce::AudioBuffer<float> block (2, 240);
    float countPeak = 0.0f;
    bool positionHeld = true;
    for (int i = 0; i < 200; ++i)
    {
        block.clear(); backing.renderInto (block);
        countPeak = juce::jmax (countPeak, block.getMagnitude (0, 240));
        positionHeld = positionHeld && backing.getPositionSeconds() == 0.0;
    }
    check (positionHeld, "count-in holds chart position");
    check (countPeak > 0.05f && ! backing.isCountingIn(), "two audible beats occupy exactly one second");
    block.clear(); backing.renderInto (block);
    check (std::abs (backing.getPositionSeconds() - 0.005) < 0.0001,
           "backing starts immediately after the last count-in sample");
    backing.stop();
    backing.setPlaybackSpeed (0.5);
    backing.setPosition (0.5);
    backing.start();
    block.clear(); backing.renderInto (block);
    check (std::abs (backing.getPositionSeconds() - 0.5025) < 0.0001,
           "practice speed maps rendered seconds back to chart seconds");
    const pr::TimelineMap map { 10.0, 5.0, 2.0, 3.5, 0.5 };
    check (std::abs (map.chartTimeFor (9.8) - 4.9) < 1.0e-9,
           "microphone estimates use the same speed mapping as playback");
}
void testImporter (const juce::File& file)
{
    const auto executable = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
    env ("PR_TEST_PROBE", "silent");
    juce::String error;
    auto before = juce::Time::getMillisecondCounterHiRes();
    check (! pr::SongImporter::checkInterpreter (executable, error, {}, 150),
           "silent interpreter times out without waiting for output");
    check (juce::Time::getMillisecondCounterHiRes() - before < 1500, "interpreter deadline is bounded");
    env ("PR_TEST_PROBE", "");
    env ("PRACTICECHART_PYTHON", executable.getFullPathName());
    pr::SongImporter importer;
    bool progress = false, finished = false, wasCancelled = false;
    importer.onProgress = [&] (auto p) { progress = p.stage == "f0"; };
    importer.onFinished = [&] (auto result) { finished = true; wasCancelled = result.cancelled; };
    check (importer.start (file, "voice", error), "import starts asynchronously");
    check (pumpUntil ([&] { return progress; }, 3000), "short progress lines arrive without waiting to fill a pipe");
    importer.cancel();
    check (pumpUntil ([&] { return finished; }, 11000) && wasCancelled,
           "silent hung import is cancelled by the independent deadline");
    env ("PRACTICECHART_PYTHON", "");
}
}

namespace pr
{
struct PracticeRoomIntegrationTest
{
    static void run (const juce::File& folder)
    {
        AudioEngine engine;
        engine.prepareToPlay (rate, 512);
        MainComponent app (engine);
        app.drafts = ChartDrafts (folder.getChildFile ("app-drafts"));
        app.studentPicker.setVisible (false);
        app.student.name = "Integration test";
        app.haveStudent = true;
        StudentProfiles::save (app.student);
        const auto file = writeChart (folder);
        app.loadChart (file);
        juce::AudioBuffer<float> block (2, 512);
        juce::MidiBuffer midi;
        const auto audio = [&] (int blocks)
        {
            for (int b = 0; b < blocks; ++b)
            {
                for (int ch = 0; ch < 2; ++ch)
                    for (int i = 0; i < 512; ++i) block.setSample (ch, i, 0.02f);
                engine.processBlock (block, midi);
            }
        };
        const auto score = [&] (float pitch)
        {
            for (int i = 0; i < 60; ++i) app.scorer.feed (0.008 * i, pitch);
        };
        // A cappella count-in has no transport clock: its completion must
        // re-anchor before the highway maps the first frame's microphone data.
        engine.getBackingPlayer().unload();
        app.outputLatencySeconds = 0.0;
        app.lastEstimateTime = 10.0;
        app.seekSong (0.5);
        app.countInBeats = 2;
        app.setSongPlaying (true);
        for (int i = 0; i < 94; ++i)
        {
            block.clear();
            engine.getBackingPlayer().renderInto (block);
        }
        app.lastEstimateTime = 11.0;
        app.onVBlank();
        check (std::abs (app.highway.getNowTime() - 0.5) < 0.001,
               "a cappella count-in re-anchors before the first scoring frame");
        app.setSongPlaying (false);
        app.loadChart (file);
        app.setSongPlaying (true);
        check (engine.getBackingPlayer().isCountingIn(), "Play begins the requested count-in");
        app.toggleRecording();
        check (! engine.getBackingPlayer().isCountingIn(),
               "recording during count-in starts song audio without a silent recording prefix");
        app.countInBeats = 0;
        audio (10); score (60.0f);
        app.setSongPlaying (false);
        check (! engine.getTakeRecorder().isRecording(), "pause finalizes the recording");
        check (app.loadedTakeFile.existsAsFile(), "paused recording is retained on disk");
        auto sidecar = app.loadedTakeFile.withFileExtension ("json");
        auto metadata = sidecar.loadFileAsString();
        auto history = StudentProfiles::readHistory (app.student.name).size();
        check (history == 1 && metadata.isNotEmpty(), "take results persist at finalization");
        app.showReview(); app.showReview();
        check (StudentProfiles::readHistory (app.student.name).size() == history
                && sidecar.loadFileAsString() == metadata, "repeated Review is read-only");
        app.hideReview(); app.setSongPlaying (true); score (64.0f); app.endTake (false);
        check (StudentProfiles::readHistory (app.student.name).size() == history
                && sidecar.loadFileAsString() == metadata && app.summaryTakeFile == juce::File(),
               "unrecorded practice cannot overwrite or claim an older recording");
        app.hideReview(); app.toggleRecording();
        check (engine.getTakeRecorder().getStartChartSeconds() == 0.0,
               "record after Review stamps the restarted chart position");
        audio (10); app.seekSong (1.0);
        check (! engine.getTakeRecorder().isRecording(), "seek finishes recording before changing time");
        check (StudentProfiles::readHistory (app.student.name).size() == history + 1,
               "seek persists one completed segment");
        app.loadChart (file);
        // Use memory audio so this tight simulated callback loop cannot starve
        // a disk read-ahead thread by running hundreds of times faster than real time.
        engine.getBackingPlayer().loadFromBuffer (tone(), rate, "loop fixture");
        app.setLoop (0.25, 2.5, true); app.setSongPlaying (true);
        audio (200);
        check (engine.getBackingPlayer().hasFinished(), "loop fixture reaches audio EOF");
        check (app.applyLoopWrap() && engine.getBackingPlayer().isPlaying(), "EOF loop wrap restarts audio");
        audio (1);
        check (app.currentChartTime() > 0.25 && app.currentChartTime() < 0.3, "wrapped loop advances from its start");
        app.setSongPlaying (false);
        app.chart->setNoteMidi (0, 66); app.chartEdited();
        const auto draft = app.drafts.fileFor (*app.chart);
        app.unloadChart();
        check (draft.existsAsFile(), "unloading an edited chart preserves a recovery draft");
        app.loadChart (file);
        check (app.chart->getNotes()[0].midi == 66 && app.chart->isModified(), "reloading recovers unsaved notes");
        app.saveChart();
        check (! draft.existsAsFile() && ! app.chart->isModified(), "explicit Save clears the recovery draft");
        app.changePracticeSettings (0.75, 3);
        check (pumpUntil ([&] { return app.practiceSpeed == 0.75; }, 10000),
               "background practice preparation completes through the UI callback");
        check (app.chart->getNotes()[0].midi == 69
                && engine.getBackingPlayer().getPlaybackSpeed() == 0.75,
               "practice controls update audio and chart targets together");
        app.setEditMode (true);
        check (pumpUntil ([&] { return app.editMode; }, 10000)
                && app.chart->getPracticeTransposition() == 0,
               "entering chart editing restores the original key");
        app.setSize (1280, 800);
        app.hideReview();
        auto screenshot = app.createComponentSnapshot (app.getLocalBounds());
        auto stream = folder.getChildFile ("editor.png").createOutputStream();
        if (stream) juce::PNGImageFormat().writeImageToStream (screenshot, *stream);
        check (screenshot.isValid(), "editor renders with undo/redo controls");
        engine.releaseResources();
    }
};
}

int main (int argc, char** argv)
{
    // This executable doubles as a deliberately quiet fake Python child.
    if (argc > 1 && juce::String (argv[1]) == "-c")
    {
        if (juce::SystemStats::getEnvironmentVariable ("PR_TEST_PROBE", {}) == "silent")
            juce::Thread::sleep (5000);
        return 0;
    }
    if (argc > 4 && juce::String (argv[1]) == "-u")
    {
        juce::FileOutputStream log { juce::File (juce::String (argv[4])) };
        log.writeText ("{\"event\":\"stage\",\"name\":\"f0\"}\n", false, false, "\n");
        log.flush();
        juce::Thread::sleep (20000);
        return 0;
    }
    const auto folder = juce::File::getCurrentWorkingDirectory().getChildFile (
        "build-windows/test-data/integration-" + juce::String (juce::Time::currentTimeMillis()));
    folder.createDirectory();
    env ("PRACTICE_ROOM_DATA", folder.getFullPathName());
    juce::ScopedJuceInitialiser_GUI init;
    const auto backing = writeTone (folder);
    testEditing (folder);
    testAudio();
    pr::PracticeRoomIntegrationTest::run (folder);
    testImporter (backing);
    std::cout << checks << " checks, " << failures << " failures; artifacts: " << folder.getFullPathName() << std::endl;
    return failures == 0 ? 0 : 1;
}
