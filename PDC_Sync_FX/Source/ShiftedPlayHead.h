// The core of PDC Sync: the host's song position, moved back by the Offset, for the plugin hosted inside.
// Header only, so tools/check can test the math without a host.
#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <cmath>

namespace pdcsync
{
using Position = juce::AudioPlayHead::PositionInfo;

/** Length of one bar in quarter notes (4/4 -> 4, 6/8 -> 3). Falls back to 4/4. */
inline double barLengthPpq (const Position& p)
{
    const auto sig = p.getTimeSignature().orFallback (juce::AudioPlayHead::TimeSignature {});
    return (sig.numerator > 0 && sig.denominator > 0) ? sig.numerator * 4.0 / sig.denominator : 4.0;
}

/** The host position moved back by `offsetSamples`.
    - timeInSamples, timeInSeconds and ppqPosition move back by the same amount of time.
    - While the host loops and the host position is inside the loop, a position that falls before the loop
      start wraps to the matching place before the loop end (time values move with it).
    - Before the song start the position simply goes negative, like a pre-roll: phase stays continuous.
    - ppqPositionOfLastBarStart and barCount are recomputed on the host's own bar grid and time signature.
    - Tempo, time signature, isPlaying, isRecording, host time and loop points pass through unchanged. */
inline Position shift (const Position& host, double offsetSamples, double sampleRate)
{
    Position out = host;
    if (offsetSamples == 0.0 || ! (sampleRate > 0.0))
        return out;

    double deltaSeconds = -offsetSamples / sampleRate;

    const auto bpm = host.getBpm();
    const auto ppq = host.getPpqPosition();
    if (bpm.hasValue() && *bpm > 0.0 && ppq.hasValue())
    {
        const double beatsPerSecond = *bpm / 60.0;
        double shifted = *ppq + deltaSeconds * beatsPerSecond;

        if (host.getIsLooping())
        {
            if (const auto loop = host.getLoopPoints())
            {
                const double len = loop->ppqEnd - loop->ppqStart;
                constexpr double eps = 1.0e-9;
                if (len > eps && *ppq >= loop->ppqStart - eps && *ppq < loop->ppqEnd + eps
                    && (shifted < loop->ppqStart || shifted >= loop->ppqEnd))
                {
                    double wrapped = std::fmod (shifted - loop->ppqStart, len);
                    if (wrapped < 0.0)
                        wrapped += len;
                    wrapped += loop->ppqStart;
                    deltaSeconds += (wrapped - shifted) / beatsPerSecond;    // keep the time values in step
                    shifted = wrapped;
                }
            }
        }

        out.setPpqPosition (shifted);

        const double barLen = barLengthPpq (host);
        const double anchor = host.getPpqPositionOfLastBarStart().orFallback (0.0);
        const double hostBar = std::floor ((*ppq - anchor) / barLen + 1.0e-9);     // 0 when the host gave its bar start
        const double shiftedBar = std::floor ((shifted - anchor) / barLen + 1.0e-9);
        out.setPpqPositionOfLastBarStart (anchor + shiftedBar * barLen);
        if (const auto bars = host.getBarCount())
            out.setBarCount (*bars + (juce::int64) (shiftedBar - hostBar));
    }

    if (const auto seconds = host.getTimeInSeconds())
        out.setTimeInSeconds (*seconds + deltaSeconds);
    if (const auto samples = host.getTimeInSamples())
        out.setTimeInSamples (*samples + (juce::int64) std::llround (deltaSeconds * sampleRate));

    return out;
}

/** The play head the hosted plugin sees. Its position is set once per block, before the inner plugin runs. */
class ShiftedPlayHead final : public juce::AudioPlayHead
{
public:
    juce::Optional<PositionInfo> getPosition() const override { return position; }

    void set (juce::Optional<PositionInfo> p) noexcept { position = std::move (p); }

    bool canControlTransport() override { return false; }

private:
    juce::Optional<PositionInfo> position;
};
}
