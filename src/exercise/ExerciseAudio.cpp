#include "ExerciseAudio.h"

#include <array>
#include <cmath>
#include <vector>

namespace pr
{

namespace
{
    /** Click voice. Short enough to be a transient rather than a pitch. */
    constexpr double kClickSeconds     = 0.045;
    constexpr float  kClickHz          = 1000.0f;
    constexpr float  kAccentHz         = 1600.0f;

    /** Quiet on purpose: the click is a reference, and a loud metronome in
        headphones makes people tense their throat. */
    constexpr float  kClickAmplitude   = 0.10f;
    constexpr float  kAccentAmplitude  = 0.20f;

    //== The piano voice ======================================================
    /** Twelve partials. Enough for the strike to have a recognisable edge;
        beyond about twelve the extra content is above 6 kHz for any note in
        singing range, where it is doing nothing but adding hiss. */
    constexpr int kNumPartials = 12;

    /** String stiffness. A real string's partials are not exact multiples of the
        fundamental — f(n) = n·f0·sqrt(1 + B·n²) — and that slight stretch is a
        large part of why a piano sounds like a piano and an additive stack of
        exact harmonics sounds like an organ. Kept LOW here: an upright with
        worn hammers, warm rather than metallic. */
    constexpr double kInharmonicity = 0.00030;

    /** Hammers strike about an eighth of the way along the string, which nulls
        the 8th partial and thins the ones either side of it. One multiply at
        setup, and without it the tone is noticeably more nasal. */
    constexpr double kHammerPosition = 1.0 / 8.0;

    /** Partial amplitudes fall off as 1/n^this. Steeper than the ideal struck
        string's 1/n² on purpose — this is a soft upright meant to sit UNDER a
        voice, not compete with it. At 1.9 the tone reads as bright; at 2.6 the
        fundamental and lower partials carry it and the attack loses its edge. */
    constexpr double kPartialRolloff = 2.6;

    /** Ring time of the fundamental at middle C, and how much faster each
        partial above it dies away. The upper partials decaying FIRST is the
        signature of a struck string — it is what makes the note settle into a
        purer tone a moment after the strike instead of buzzing at one colour.

        Shorter than a concert grand on purpose: felt dampers and front-room
        acoustics, so a held guide note settles quickly into something the
        singer can lean against without the previous note still hanging over it. */
    constexpr double kT60AtMiddleC    = 3.5;
    constexpr double kT60PerPartial   = 0.55;
    constexpr double kT60Min          = 1.1;
    constexpr double kT60Max          = 4.0;

    /** A slow attack is what makes a hammer read as FELT rather than hard.
        Four milliseconds is a forte strike; nine is someone playing gently,
        which is how an accompanist plays under a singer. */
    constexpr double kPianoAttackSeconds = 0.009;

    //== The drum voices ======================================================
    /** A kick is a sine whose pitch collapses — beater attack into shell tone.
        110 Hz falling to 45 Hz inside sixty milliseconds is the whole gesture;
        slower than that it reads as a bass note, faster as a tick. */
    constexpr float  kKickStartHz       = 110.0f;
    constexpr float  kKickEndHz         = 45.0f;
    constexpr double kKickSweepSeconds  = 0.06;
    constexpr double kKickT60Seconds    = 0.30;
    constexpr double kKickMaxSeconds    = 0.50;

    /** A snare is two things at once: a short tonal body (the shell, ~180-330
        Hz) and the longer broadband snap of the wires underneath it. Neither
        alone reads as a snare; the body without the wires is a tom, the wires
        without the body is static. */
    constexpr float  kSnareBody1Hz      = 185.0f;
    constexpr float  kSnareBody2Hz      = 330.0f;
    constexpr double kSnareBodyT60      = 0.08;
    constexpr double kSnareNoiseT60     = 0.16;
    constexpr double kSnareMaxSeconds   = 0.35;

    /** A closed hat: white noise through a crude first-difference highpass,
        gone almost before it started. The difference IS the metal — there is
        no tonal content to model, which is why hats survive terrible PAs. */
    constexpr double kHatT60Seconds     = 0.05;
    constexpr double kHatMaxSeconds     = 0.12;

    /** Shared fade so no truncated hit ends in a click. */
    constexpr double kDrumFadeSeconds   = 0.008;

    /** How far the note rings past the span it was asked for, and the fade
        applied at the very end of that so a truncated note cannot click. */
    constexpr double kPianoTailSeconds = 0.30;
    constexpr double kPianoFadeSeconds = 0.06;

    /** Stop rendering a note once it is 80 dB down: the remaining tail is
        inaudible, and for a long exercise it is most of the samples. */
    constexpr double kPianoSilenceFloor = 1.0e-4;

    /** Phasor renormalisation interval — see the recurrence in addPianoNote. */
    constexpr int kRenormaliseInterval = 8192;

    /** Peak amplitude of the guide tone before the reference-deck gain is
        applied. The Guide slider defaults to -12 dB (theme: guideVocalDb), so
        this lands around 0.125 in practice — present, not dominant. */
    constexpr float  kToneAmplitude    = 0.50f;

    /** A re-strike inside a long note is a reminder, not a new note, so it is
        quieter than the one that started it. */
    constexpr float  kRestrikeAmplitude = 0.55f;

    /** Notes are re-struck every this many beats, and never faster than
        kRestrikeMinSeconds apart at a quick tempo.

        Three beats, not four: an eight-beat long tone struck twice leaves the
        reference 20 dB down by the last quarter of the note, which is precisely
        the part where a held note starts to sag and the singer most needs
        something to check it against. */
    constexpr double kRestrikeBeats      = 3.0;
    constexpr double kRestrikeMinSeconds = 1.5;

    /** Peak amplitude of the starting reference pitch, which plays on the CLICK
        deck at unity rather than through the Guide slider. Louder than the
        clicks it sits over, quiet enough not to be a shock in headphones. */
    constexpr float  kReferenceAmplitude = 0.32f;

    /** A cap, not a design limit: a pathological spec must not try to allocate
        an hour of audio. */
    constexpr double kMaxRenderSeconds = 900.0;

    inline float midiToHz (int midi) noexcept
    {
        return 440.0f * std::pow (2.0f, ((float) midi - 69.0f) / 12.0f);
    }

    juce::AudioBuffer<float> makeStereoBuffer (double seconds, double sampleRate)
    {
        const auto clamped = juce::jlimit (0.25, kMaxRenderSeconds, seconds);
        const auto numSamples = (int) std::ceil (clamped * sampleRate);

        // Stereo, even though both channels are identical: every consumer of
        // these buffers mixes channel-wise into a stereo output, and handing it
        // a mono source is one more special case for no benefit.
        juce::AudioBuffer<float> buffer (2, juce::jmax (1, numSamples));
        buffer.clear();
        return buffer;
    }
}

//==============================================================================
void ExerciseAudio::addClick (juce::AudioBuffer<float>& buffer, double startSeconds,
                              double sampleRate, float frequency, float amplitude)
{
    const auto start = (int) std::llround (startSeconds * sampleRate);
    const auto length = (int) std::llround (kClickSeconds * sampleRate);

    if (start < 0 || start >= buffer.getNumSamples())
        return;

    const auto n = juce::jmin (length, buffer.getNumSamples() - start);
    const auto omega = juce::MathConstants<float>::twoPi * frequency / (float) sampleRate;

    // Exponential decay to about -60 dB over the click's length: a hard cutoff
    // would put a step in the waveform, which is audible as a second, duller
    // click a few milliseconds after the first.
    const auto decay = std::exp (-7.0f / (float) juce::jmax (1, n));

    float env = amplitude;

    for (int i = 0; i < n; ++i)
    {
        const auto s = env * std::sin (omega * (float) i);

        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            buffer.addSample (ch, start + i, s);

        env *= decay;
    }
}

//==============================================================================
void ExerciseAudio::addPianoNote (juce::AudioBuffer<float>& buffer, double startSeconds,
                                  double sustainSeconds, double frequency,
                                  float amplitude, double sampleRate)
{
    const auto start = (int) std::llround (startSeconds * sampleRate);

    if (start < 0 || start >= buffer.getNumSamples()
          || frequency <= 0.0 || amplitude <= 0.0f || sampleRate <= 0.0)
        return;

    const auto span = (int) std::llround ((juce::jmax (0.0, sustainSeconds) + kPianoTailSeconds)
                                            * sampleRate);
    const auto n = juce::jmin (span, buffer.getNumSamples() - start);

    if (n <= 0)
        return;

    //-------------------------------------------------------------------------
    // ONE ROTATING PHASOR PER PARTIAL, not a std::sin per partial per sample.
    //
    // Twelve partials over a two-minute exercise is on the order of a hundred
    // million sine calls, which is a visible freeze on the message thread when
    // all the user did was pick an item from a menu. Rotating a unit complex
    // number by a fixed angle costs four multiplies and gives the same sequence;
    // its magnitude drifts by rounding, so it is renormalised periodically.
    //-------------------------------------------------------------------------
    struct Partial
    {
        double re = 1.0, im = 0.0;    // phase 0 => starts at zero, so no click
        double cosW = 1.0, sinW = 0.0;
        double amp = 0.0;
        double env = 1.0;
        double decay = 1.0;
    };

    std::array<Partial, (size_t) kNumPartials> partials {};
    int used = 0;
    double ampSum = 0.0;

    // Lower notes ring longer, as they do on a real instrument — and, more to the
    // point here, a low reference that died as fast as a high one would leave a
    // bass singer with nothing to pitch against half way through the note.
    const auto t60Fundamental = juce::jlimit (kT60Min, kT60Max,
                                              kT60AtMiddleC * std::sqrt (261.6256 / frequency));

    for (int p = 1; p <= kNumPartials; ++p)
    {
        const auto f = frequency * (double) p
                         * std::sqrt (1.0 + kInharmonicity * (double) (p * p));

        // Anything close to Nyquist would alias into an audible wrong pitch,
        // which for a PITCH REFERENCE is the one unacceptable artefact.
        if (f >= 0.45 * sampleRate)
            break;

        auto amp = std::pow (1.0 / (double) p, kPartialRolloff);
        amp *= std::abs (std::sin (juce::MathConstants<double>::pi * (double) p * kHammerPosition));

        if (amp <= 0.0)
            continue;

        const auto t60 = t60Fundamental / (1.0 + kT60PerPartial * (double) (p - 1));
        const auto omega = juce::MathConstants<double>::twoPi * f / sampleRate;

        auto& partial = partials[(size_t) used++];
        partial.cosW  = std::cos (omega);
        partial.sinW  = std::sin (omega);
        partial.amp   = amp;
        partial.decay = std::exp (-std::log (1000.0) / (t60 * sampleRate));

        ampSum += amp;
    }

    if (used == 0 || ampSum <= 0.0)
        return;

    const auto gain    = (double) amplitude / ampSum;
    const auto attack  = juce::jmax (1.0, kPianoAttackSeconds * sampleRate);
    const auto fadeLen = juce::jmax (1, (int) std::llround (kPianoFadeSeconds * sampleRate));
    const auto fadeAt  = n - fadeLen;

    for (int i = 0; i < n; ++i)
    {
        double sum = 0.0;

        for (int k = 0; k < used; ++k)
        {
            auto& partial = partials[(size_t) k];

            sum += partial.amp * partial.env * partial.im;

            const auto re = partial.re * partial.cosW - partial.im * partial.sinW;
            partial.im    = partial.re * partial.sinW + partial.im * partial.cosW;
            partial.re    = re;
            partial.env  *= partial.decay;
        }

        const auto rise = juce::jmin (1.0, (double) i / attack);
        const auto fall = i >= fadeAt ? (double) (n - i) / (double) fadeLen : 1.0;
        const auto s    = (float) (gain * sum * rise * fall);

        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            buffer.addSample (ch, start + i, s);

        if ((i % kRenormaliseInterval) == kRenormaliseInterval - 1)
        {
            for (int k = 0; k < used; ++k)
            {
                auto& partial = partials[(size_t) k];
                const auto mag = std::sqrt (partial.re * partial.re + partial.im * partial.im);

                if (mag > 0.0)
                {
                    partial.re /= mag;
                    partial.im /= mag;
                }
            }
        }

        // The fundamental has the longest ring time of the lot, so once IT is
        // below the floor everything above it already is.
        if (partials[0].env < kPianoSilenceFloor)
            break;
    }
}

//==============================================================================
void ExerciseAudio::addPluckNote (juce::AudioBuffer<float>& buffer, double startSeconds,
                                  double sustainSeconds, double frequency,
                                  float amplitude, double sampleRate,
                                  int brightness, double t60Seconds)
{
    const auto start = (int) std::llround (startSeconds * sampleRate);

    if (start < 0 || start >= buffer.getNumSamples()
          || frequency <= 0.0 || amplitude <= 0.0f || sampleRate <= 0.0)
        return;

    // The delay line is one PERIOD of the played pitch. At a bass low E (41 Hz)
    // that is ~1170 samples at 48 kHz; at the top of the practice range it is
    // under 100, where the per-sample averaging still behaves.
    auto period = (int) std::llround (sampleRate / frequency);

    if (period < 2)
        return;

    const auto span = (int) std::llround (juce::jmax (0.0, sustainSeconds) * sampleRate);
    const auto n = juce::jmin (span, buffer.getNumSamples() - start);

    if (n <= 0)
        return;

    //-------------------------------------------------------------------------
    // Karplus-Strong: fill one period with a noise burst (pre-smoothed
    // `brightness` times for a darker attack), then recirculate it through a
    // one-pole averaging filter. The averaging lowpass is not an effect bolted
    // on top — it IS the string stiffness, absorbing high frequencies each time
    // round the loop exactly as a real string sheds them.
    //
    // Deterministic LCG rather than std::rand: same exercise sounds the same
    // every load, and no global generator state is touched.
    //-------------------------------------------------------------------------
    std::vector<float> line ((size_t) period);

    uint32_t seed = 0x1234567u ^ (uint32_t) std::llround (frequency * 16.0);

    const auto nextRand = [&seed]() noexcept
    {
        seed = seed * 1664525u + 1013904223u;
        return (float) (int32_t) seed / 2147483648.0f;   // -1..1
    };

    for (auto& s : line)
        s = nextRand();

    for (int pass = 0; pass < juce::jlimit (1, 8, brightness); ++pass)
        for (int i = 0; i < period; ++i)
            line[(size_t) i] = 0.5f * (line[(size_t) i]
                                         + line[(size_t) ((i + 1) % period)]);

    // Per-PASS loss factor, from the wanted ring time: g^(t60 * freq) = 0.001,
    // because the signal passes through the filter once per period.
    const auto lossPerPeriod =
        std::exp (-std::log (1000.0) / juce::jmax (1.0, t60Seconds * frequency));

    // Half-period energy loss -> per-sample gain of sqrt over the two-tap mean.
    const auto decay = (float) std::sqrt (lossPerPeriod);

    int pos = 0;
    const auto fadeLen = juce::jmax (1, (int) std::llround (kPianoFadeSeconds * sampleRate));
    const auto fadeAt  = n - fadeLen;

    for (int i = 0; i < n; ++i)
    {
        const auto current = line[(size_t) pos];
        const auto averaged = 0.5f * (current + line[(size_t) ((pos + 1) % period)]);

        line[(size_t) pos] = averaged * decay;
        pos = (pos + 1) % period;

        const auto fall = i >= fadeAt ? (float) (n - i) / (float) fadeLen : 1.0f;
        const auto s = current * amplitude * fall;

        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            buffer.addSample (ch, start + i, s);
    }
}

//==============================================================================
void ExerciseAudio::addDrumHit (juce::AudioBuffer<float>& buffer, double startSeconds,
                                const juce::String& syllable,
                                float amplitude, double sampleRate)
{
    const auto start = (int) std::llround (startSeconds * sampleRate);

    if (start < 0 || start >= buffer.getNumSamples()
          || amplitude <= 0.0f || sampleRate <= 0.0)
        return;

    // Which voice of the kit this hit asks for. The chart carries the answer in
    // the note's syllable — "K", "S", "H" for the beat patterns, "R"/"L" for
    // the rudiments, all of which land on a snare. Falling back to the snare
    // rather than to silence: an unlabelled hit should sound SOMETHING.
    const auto first = syllable.isNotEmpty() ? (char) syllable[0] : 'S';

    const bool kick  = first == 'K';
    const bool hat   = first == 'H';

    const auto maxSeconds = kick ? kKickMaxSeconds
                          : hat  ? kHatMaxSeconds
                                 : kSnareMaxSeconds;

    const auto n = juce::jmin ((int) std::llround (maxSeconds * sampleRate),
                               buffer.getNumSamples() - start);

    if (n <= 0)
        return;

    // Deterministic LCG for the noise voices, same reasoning as the pluck:
    // identical renders on every load, no global generator state touched.
    uint32_t seed = kick ? 0x51ed5eedu : hat ? 0x00c0ffeeu : 0xdec0bad5u;
    const auto nextRand = [&seed]() noexcept
    {
        seed = seed * 1664525u + 1013904223u;
        return (float) (int32_t) seed / 2147483648.0f;   // -1..1
    };

    const auto t60     = kick ? kKickT60Seconds
                       : hat  ? kHatT60Seconds
                              : kSnareNoiseT60;   // the wires set a snare's length
    const auto decay   = std::exp (-std::log (1000.0) / (t60 * sampleRate));
    const auto fadeLen = juce::jmax (1, (int) std::llround (kDrumFadeSeconds * sampleRate));

    float env = 1.0f;

    // Kick-only state: swept-sine phase, integrated per sample because the
    // frequency is itself changing.
    //
    // THE RECURRENCE MULTIPLIES BY sweepDecay AND NOTHING ELSE.
    //
    // It used to be `end + span * decay * (hz - end)`, mixing the CLOSED FORM
    //     f(t) = end + span * exp(-t/tau)
    // with the step form. That makes the step gain span*decay = 64.98, not
    // 0.9997 — so the "sweep" multiplies by 65 every sample: 110 Hz, 4.3 kHz,
    // 274 kHz, and float overflow inside 20 samples. `phase += inf` then makes
    // every subsequent sin() a NaN.
    //
    // The damage was not confined to the kick, which is why it was worth
    // chasing rather than tweaking. addSample() ACCUMULATES, so every later hit
    // landing inside the kick's half-second of NaN was added to a NaN and
    // vanished too — a hat on the "&" of 1 simply did not exist. And it hid
    // from the ear as well as the meter: NaN is silence through most audio
    // paths, so the drum guide just sounded like it was missing half the
    // groove.
    double phase = 0.0;
    const auto sweepDecay = std::exp (-1.0 / (kKickSweepSeconds * sampleRate));
    float sweepHz = kKickStartHz;

    // Snare-only state: two shell tones plus the wire noise.
    double bodyPhase1 = 0.0, bodyPhase2 = 0.0;
    float prevNoise = 0.0f;

    for (int i = 0; i < n; ++i)
    {
        env *= decay;

        const auto fall = i >= n - fadeLen ? (float) (n - i) / (float) fadeLen : 1.0f;
        float s = 0.0f;

        if (kick)
        {
            phase += juce::MathConstants<double>::twoPi * (double) sweepHz / sampleRate;
            sweepHz = kKickEndHz + (sweepHz - kKickEndHz) * (float) sweepDecay;

            s = (float) std::sin (phase);
        }
        else if (hat)
        {
            const auto white = nextRand();
            s = white - prevNoise;      // first difference: crude highpass
            prevNoise = white;
        }
        else
        {
            bodyPhase1 += juce::MathConstants<double>::twoPi
                            * (double) kSnareBody1Hz / sampleRate;
            bodyPhase2 += juce::MathConstants<double>::twoPi
                            * (double) kSnareBody2Hz / sampleRate;

            const auto white = nextRand();
            const auto snap  = white - prevNoise;   // brighten the wire noise
            prevNoise = white;

            // Body dies faster than the wires (kSnareBodyT60 vs kSnareNoiseT60).
            const auto bodyEnv = env * env;

            s = 0.45f * (float) std::sin (bodyPhase1) * bodyEnv
              + 0.30f * (float) std::sin (bodyPhase2) * bodyEnv
              + 0.55f * snap * env;
        }

        const auto out = s * amplitude * env * fall;

        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            buffer.addSample (ch, start + i, out);
    }
}

//==============================================================================
void ExerciseAudio::addVoiceNote (juce::AudioBuffer<float>& buffer, InstrumentId instrument,
                                  double startSeconds, double sustainSeconds,
                                  double frequency, float amplitude, double sampleRate)
{
    switch (instrument)
    {
        case InstrumentId::guitar:
            addPluckNote (buffer, startSeconds, sustainSeconds, frequency,
                          amplitude, sampleRate,
                          2,      // bright steel-string bite
                          3.5);   // guitar strings ring ~3-4 s at exercise pitch
            break;

        case InstrumentId::bass:
            addPluckNote (buffer, startSeconds, sustainSeconds, frequency,
                          amplitude, sampleRate,
                          5,      // heavily pre-smoothed: the round attack of a
                                  // wound string picked with the pad of a thumb
                          6.5);   // long, thick strings ring longest
            break;

        case InstrumentId::drums:
            break;   // drums are handled by addDrumHit — see renderGuideTone

        case InstrumentId::voice:
        case InstrumentId::piano:
        default:
            addPianoNote (buffer, startSeconds, sustainSeconds, frequency,
                          amplitude, sampleRate);
            break;
    }
}

//==============================================================================
juce::AudioBuffer<float> ExerciseAudio::renderClickTrack (const Chart& chart,
                                                          const ExerciseSpec& spec,
                                                          double sampleRate)
{
    if (sampleRate <= 0.0)
        return {};

    // A beat of air past the end, so the transport does not report the exercise
    // finished while the last note is still being played.
    auto buffer = makeStereoBuffer (chart.getDurationSeconds() + 1.0, sampleRate);

    const auto beat = ExerciseLibrary::beatSeconds (spec);
    const auto leadIn = ExerciseLibrary::leadInSeconds (spec);
    const auto referenceSeconds = ExerciseLibrary::referencePitchSeconds (spec);
    const auto totalSeconds = (double) buffer.getNumSamples() / sampleRate;

    if (beat <= 0.0)
        return buffer;

    //-------------------------------------------------------------------------
    // The starting pitch, struck alone. It rings through the count-in and is
    // gone by the time the player comes in, which is the whole shape of the
    // thing: here is the note, now here is the tempo, now play it. In the
    // instrument's own voice, for the same reason the running guide is.
    //-------------------------------------------------------------------------
    if (referenceSeconds > 0.0 && ! chart.getNotes().empty())
    {
        const auto& first = chart.getNotes().front();

        addVoiceNote (buffer, spec.instrument, 0.0, leadIn,
                      (double) midiToHz (first.midi)
                        * std::pow (2.0, (double) first.centsOffset / 1200.0),
                      kReferenceAmplitude, sampleRate);
    }

    // Clicks start AFTER the reference pitch, not at zero. A tick over the strike
    // is the one moment the singer is listening hardest to the pitch, and it is
    // the moment they have least need of the tempo.
    for (double t = referenceSeconds; t < totalSeconds; t += beat)
    {
        // Everything before the first note is count-in and is accented.
        const bool countIn = t < leadIn - 1.0e-6;

        addClick (buffer, t, sampleRate,
                  countIn ? kAccentHz : kClickHz,
                  countIn ? kAccentAmplitude : kClickAmplitude);
    }

    return buffer;
}

//==============================================================================
juce::AudioBuffer<float> ExerciseAudio::renderGuideTone (const Chart& chart,
                                                         const ExerciseSpec& spec,
                                                         double sampleRate)
{
    if (sampleRate <= 0.0)
        return {};

    // An unpitched instrument still gets a guide track — but what it guides is
    // the BEAT, not a pitch. Each chart note's syllable names its voice of the
    // kit ("K"/"S"/"H", or "R"/"L" for a rudiment), and the hit is synthesised
    // in that voice, so a drum student hears the groove they are meant to play
    // rather than a metronome that ignores half of what is on the highway.
    // It lives on the reference deck like every guide: silencing it leaves the
    // click, so "play along without the demo beat" stays one toggle away.
    if (! Instruments::get (spec.instrument).pitched)
    {
        auto buffer = makeStereoBuffer (chart.getDurationSeconds() + 1.0, sampleRate);

        for (const auto& note : chart.getNotes())
        {
            if (note.durationSeconds <= 0.0)
                continue;

            addDrumHit (buffer, note.startSeconds, note.syllable,
                        kToneAmplitude, sampleRate);
        }

        return buffer;
    }

    auto buffer = makeStereoBuffer (chart.getDurationSeconds() + 1.0, sampleRate);

    const auto restrikeEvery = juce::jmax (kRestrikeMinSeconds,
                                           ExerciseLibrary::beatSeconds (spec) * kRestrikeBeats);

    for (const auto& note : chart.getNotes())
    {
        if (note.durationSeconds <= 0.0)
            continue;

        // centsOffset is respected: for a chart derived from a real recording it
        // carries the reference singer's own deviation, and a guide tone that
        // ignored it would disagree with the ghost contour drawn on the highway.
        const auto hz = (double) midiToHz (note.midi)
                          * std::pow (2.0, (double) note.centsOffset / 1200.0);

        // Re-strike a note that outlasts the decay. Not doing so is what made
        // the long-tone exercise silent for its second half — the player is left
        // holding a note with nothing to check it against at exactly the point
        // where a held note starts to drift.
        //
        // The FIRST strike is unconditional. Gating it on
        // `durationSeconds - 0.4 > 0` silenced every short-note exercise
        // outright: an eighth-note riff at 96 bpm is a quarter of a second per
        // note, which fails that test and renders nothing at all.
        for (double offset = 0.0;
             offset <= 0.0 || offset < note.durationSeconds - 0.4;
             offset += restrikeEvery)
            addVoiceNote (buffer, spec.instrument, note.startSeconds + offset,
                          note.durationSeconds - offset, hz,
                          offset > 0.0 ? kToneAmplitude * kRestrikeAmplitude : kToneAmplitude,
                          sampleRate);
    }

    return buffer;
}

} // namespace pr
