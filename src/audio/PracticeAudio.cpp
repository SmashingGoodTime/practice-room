#include "PracticeAudio.h"
#if defined (_MSC_VER)
 #pragma warning (push, 0)
#endif
#include "signalsmith-stretch.h"
#if defined (_MSC_VER)
 #pragma warning (pop)
#endif
#include <cmath>

namespace pr
{
namespace
{
bool renderSource (const PracticeAudio::Source& source, double speed, int semitones,
                   PracticeAudio::Result& result, juce::File& destination,
                   const std::function<bool()>& cancelled)
{
    if (source.empty()) return true;
    if (speed == 1.0 && semitones == 0 && source.file.existsAsFile())
    {
        destination = source.file;
        return true;
    }
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader;
    if (source.file != juce::File()) reader.reset (formats.createReaderFor (source.file));
    if (reader == nullptr && source.samples == nullptr)
    {
        result.error = "Could not read " + source.file.getFileName();
        return false;
    }
    const double rate = reader != nullptr ? reader->sampleRate : source.sampleRate;
    const juce::int64 length = reader != nullptr ? reader->lengthInSamples : source.samples->getNumSamples();
    if (! std::isfinite (rate) || rate <= 0.0 || length <= 0
        || (source.samples != nullptr && source.samples->getNumChannels() <= 0)) { result.error = "The audio is empty."; return false; }
    const auto read = [&] (juce::AudioBuffer<float>& buffer, juce::int64 at, int count)
    {
        buffer.clear();
        const int n = (int) juce::jlimit<juce::int64> (0, count, length - at);
        if (n <= 0) return;
        if (reader != nullptr) reader->read (&buffer, 0, n, at, true, true);
        else for (int ch = 0; ch < 2; ++ch)
            buffer.copyFrom (ch, 0, *source.samples,
                             juce::jmin (ch, source.samples->getNumChannels() - 1), (int) at, n);
    };
    signalsmith::stretch::SignalsmithStretch<float> stretch;
    stretch.presetDefault (2, (float) rate);
    stretch.setTransposeSemitones ((float) semitones);
    const int prefix = stretch.inputLatency();
    const int latency = stretch.outputLatency();
    constexpr int block = 1024;
    juce::AudioBuffer<float> input (2, juce::jmax (prefix, block * 2 + 2));
    juce::AudioBuffer<float> output (2, juce::jmax (latency, block));
    read (input, 0, prefix);
    stretch.seek (input.getArrayOfReadPointers(), prefix, speed);

    destination = juce::File::createTempFile (".wav");
    result.temporaryFiles.push_back (destination);
    std::unique_ptr<juce::OutputStream> stream = destination.createOutputStream();
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions()
        .withSampleRate (rate).withNumChannels (2).withBitsPerSample (24));
    if (writer == nullptr) { result.error = "Could not create practice audio."; return false; }

    int discard = latency;
    const juce::int64 total = (juce::int64) std::llround ((double) length / speed);
    juce::int64 inputAt = prefix;
    const auto write = [&] (int count)
    {
        const int skip = juce::jmin (count, discard);
        discard -= skip;
        return count == skip || writer->writeFromAudioSampleBuffer (output, skip, count - skip);
    };
    for (juce::int64 out = 0; out < total;)
    {
        if (cancelled && cancelled()) { result.error = "Preparation cancelled."; return false; }
        const int n = (int) juce::jmin<juce::int64> (block, total - out);
        const int in = (int) (std::llround ((double) (out + n) * speed)
                              - std::llround ((double) out * speed));
        read (input, inputAt, in);
        stretch.process (input.getArrayOfReadPointers(), in, output.getArrayOfWritePointers(), n);
        if (! write (n)) { result.error = "Could not write practice audio (disk full?)."; return false; }
        inputAt += in;
        out += n;
    }
    stretch.flush (output.getArrayOfWritePointers(), latency);
    if (! write (latency)) { result.error = "Could not finish practice audio."; return false; }
    return true;
}
}

std::shared_ptr<PracticeAudio::Result> PracticeAudio::render (
    const Source& backing, const Source& reference, double speed, int semitones,
    std::function<bool()> cancelled)
{
    auto result = std::make_shared<Result>();
    result->speed = juce::jlimit (0.5, 1.5, speed);
    result->semitones = juce::jlimit (-12, 12, semitones);
    if (! std::isfinite (speed)) { result->error = "Invalid playback speed."; return result; }
    if (renderSource (backing, result->speed, result->semitones, *result, result->backing, cancelled))
        renderSource (reference, result->speed, result->semitones, *result, result->reference, cancelled);
    return result;
}
void PracticeAudio::start (Source backing, Source reference, double speed, int semitones)
{
    cancel();
    backingSource = std::move (backing);
    referenceSource = std::move (reference);
    requestedSpeed = speed;
    requestedSemitones = semitones;
    startThread (juce::Thread::Priority::background);
}
void PracticeAudio::cancel()
{
    signalThreadShouldExit();
    stopThread (10000);
    cancelPendingUpdate();
    const juce::ScopedLock sl (mutex);
    completed.reset();
}
void PracticeAudio::run()
{
    auto result = render (backingSource, referenceSource, requestedSpeed, requestedSemitones,
                          [this] { return threadShouldExit(); });
    if (threadShouldExit()) return;
    const juce::ScopedLock sl (mutex);
    completed = std::move (result);
    triggerAsyncUpdate();
}
void PracticeAudio::handleAsyncUpdate()
{
    waitForThreadToExit (1000);
    std::shared_ptr<Result> result;
    {
        const juce::ScopedLock sl (mutex);
        result = std::move (completed);
    }
    if (result != nullptr && onFinished) onFinished (std::move (result));
}
} // namespace pr
