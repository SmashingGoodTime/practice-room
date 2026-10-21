#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_events/juce_events.h>
#include <functional>
#include <memory>

namespace pr
{
// Renders practice audio off the message/audio threads, with bounded memory.
class PracticeAudio final : private juce::Thread, private juce::AsyncUpdater
{
public:
    struct Source
    {
        juce::File file;
        std::shared_ptr<const juce::AudioBuffer<float>> samples;
        double sampleRate = 48000.0;
        bool empty() const { return file == juce::File() && samples == nullptr; }
    };
    struct Result
    {
        juce::File backing, reference;
        double speed = 1.0;
        int semitones = 0;
        juce::String error;
        std::vector<juce::File> temporaryFiles;
        ~Result() { for (const auto& f : temporaryFiles) f.deleteFile(); }
    };
    PracticeAudio() : juce::Thread ("practice-audio") {}
    ~PracticeAudio() override { cancel(); }
    void start (Source backing, Source reference, double speed, int semitones);
    void cancel();
    bool isBusy() const { return isThreadRunning(); }
    std::function<void (std::shared_ptr<Result>)> onFinished;

    // Also used by DSP tests. Caller owns the returned temporary files.
    static std::shared_ptr<Result> render (const Source&, const Source&, double speed,
                                          int semitones, std::function<bool()> cancelled = {});
private:
    void run() override;
    void handleAsyncUpdate() override;
    Source backingSource, referenceSource;
    double requestedSpeed = 1.0;
    int requestedSemitones = 0;
    juce::CriticalSection mutex;
    std::shared_ptr<Result> completed;
};
} // namespace pr
