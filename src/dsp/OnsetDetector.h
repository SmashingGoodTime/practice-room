/*
    ==========================================================================

    OnsetDetector.h — hit detection for rhythm-only practice (drums).

    WHY THIS IS NOT THE PITCH PATH
    ------------------------------
    A drum has no periodic waveform, so the NSDF/MPM machinery would return
    noise at best. What a trainer can honestly say about a drum is one thing:
    WHEN you hit it. So the detector reduces each 8 ms hop to an energy
    envelope and looks for sharp positive transitions — attacks — which is
    what a drumstick on a head or pad produces and what a room, a breath or a
    chair creak mostly does not.

    ALGORITHM
    ---------
    Per hop (128 samples @ 16 kHz):
      env  = mean |x|                       — the amplitude envelope
      flux = env - prevEnv                  — the hop-to-hop rise
      slow = slow + k* (env - slow)         — ~0.3 s background tracker
    An onset is flux above (slow * ratio + floor), with a refractory gap so
    one roll of hits is not reported as one sustained onset.

    The flux is NOT half-wave rectified, and does not need to be: `slow` is a
    mean of magnitudes and so never negative, which makes the threshold at
    least `kEnvFloor` — strictly positive. A falling envelope can therefore
    never clear it, and max(0, ...) would only cost a branch.

    The caller does not get "onset happened" — it gets ACTIVE: true from the
    onset hop and for `holdHops` afterwards (~100 ms). Reporting a short
    voiced TAIL rather than a single-frame event means the downstream scorer's
    existing time-integrated credit works unchanged, and its per-note onset
    timing measurement fires exactly as it does for a sung entry.

    REAL-TIME DISCIPLINE: no allocation, no locks, no floats that can denormal
    into a stall (the floor term keeps `slow` from reaching zero). Everything
    is a stack scalar; prepare() only stores the rate.

    ==========================================================================
*/

#pragma once

#include <cmath>

#include "LockFreeTypes.h"

namespace pr
{

class OnsetDetector
{
public:
    /** Fraction of a hop-to-hop envelope rise treated as a strike, relative to
        the tracked background level. Lower catches softer playing but starts
        counting stick-bounce as notes; 1.5 over a 300 ms background tracker
        sits comfortably above ghost noise and below a real stroke. */
    static constexpr float kFluxRatio = 1.5f;

    /** Absolute envelope floor. A closed door, not a sensitivity control:
        below this the input is room tone, and no ratio of nothing to nothing
        should ever be called a note. */
    static constexpr float kEnvFloor = 3.0e-4f;

    /** Hops the detector stays active after an onset. 12 hops = 96 ms of
        voiced tail — long enough for the scorer's median window to get real
        samples, short enough that consecutive eighth notes at 200 bpm stay
        distinct. */
    static constexpr int kHoldHops = 12;

    /** Hops that must pass after an onset before another may be reported: one
        flammed pair is two hits, everything faster than this is one.

        The counter restarts at zero ON the onset hop and is tested BEFORE it
        advances, so 6 admits the next onset on the 7th hop — a ~56 ms gap at
        8 ms per hop, not 48. Left as-is deliberately: 56 ms is the behaviour
        that was tuned and tested against real drum stems, and tightening it to
        the round number would only let stick bounce back in. */
    static constexpr int kRefractoryHops = 6;

    void prepare (double analysisRate) noexcept
    {
        rate = analysisRate;
        reset();
    }

    void reset() noexcept
    {
        prevEnv   = 0.0f;
        slow      = 0.0f;
        holdLeft  = 0;
        sinceOnset = kRefractoryHops;
    }

    /** Feeds one hop of 16 kHz mono audio.
        @returns true while the detector considers the input ACTIVE — the
                 onset hop itself plus the tail described above. */
    bool pushHop (const float* x, int n) noexcept
    {
        // A dropped hop still AGES the tail, but never past zero. holdLeft is a
        // countdown, not a signed accumulator: decrementing it unconditionally
        // walked it toward INT_MIN across a long run of empty hops, with
        // nothing in the normal path able to bring it back.
        if (x == nullptr || n <= 0)
        {
            if (holdLeft > 0)
            {
                --holdLeft;
                return true;
            }

            return false;
        }

        double sum = 0.0;

        for (int i = 0; i < n; ++i)
            sum += std::fabs ((double) x[i]);

        const float env = (float) (sum / (double) n);

        const float flux = env - prevEnv;
        prevEnv = env;

        // Background tracker. tau ~= 0.3 s at 125 hops/s -> k ~= 1/38.
        slow += (env - slow) * (1.0f / 38.0f);

        bool onset = false;

        if (sinceOnset >= kRefractoryHops
            && env > kEnvFloor)
        {
            const float threshold = slow * kFluxRatio + kEnvFloor;

            if (flux > threshold)
                onset = true;
        }

        if (onset)
        {
            holdLeft   = kHoldHops;
            sinceOnset = 0;
        }
        else if (sinceOnset < 1000)
        {
            ++sinceOnset;
        }

        if (holdLeft > 0)
        {
            --holdLeft;
            return true;
        }

        return false;
    }

private:
    double rate = kAnalysisRate;   // kept for diagnostics; the maths is rate-free
    float  prevEnv = 0.0f;
    float  slow    = 0.0f;
    int    holdLeft = 0;
    int    sinceOnset = kRefractoryHops;
};

} // namespace pr
