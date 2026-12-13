/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#ifndef IMS_MEDIA_SPEECH_COMPRESSOR_H_INCLUDED
#define IMS_MEDIA_SPEECH_COMPRESSOR_H_INCLUDED

#include <algorithm>
#include <math.h>
#include <stdint.h>

/**
 * Makes the call audio louder on the loudspeaker without distorting it.
 *
 * A plain gain drives the loud parts of the speech into the limiter long before the quiet parts are
 * loud enough. This applies the full gain to the quiet parts and less to the loud ones, like the
 * platform's LoudnessEnhancer effect (frameworks/av/media/libeffects/loudness). The low
 * frequencies, which the small speakers cannot play, are removed first to leave the headroom to the
 * speech, and the range that is most important for the loudness and clarity of speech is raised.
 */
class ImsMediaSpeechCompressor
{
public:
    void Initialize(float gainDb, int32_t samplingRate)
    {
        const float rate = samplingRate > 0 ? static_cast<float>(samplingRate) : 16000.0f;
        mGain = powf(10.0f, gainDb / 20.0f);
        mAttack = expf(-1.0f / (kAttackSec * rate));
        mRelease = expf(-1.0f / (kReleaseSec * rate));
        mReductionDb = 0.0f;

        // Second order filters, see the Audio EQ Cookbook
        const float highPassW = 2.0f * static_cast<float>(M_PI) * kHighPassHz / rate;
        const float highPassAlpha = sinf(highPassW) / (2.0f * static_cast<float>(M_SQRT1_2));
        const float highPassB = (1.0f + cosf(highPassW)) / 2.0f;
        mHighPass.Initialize(highPassB, -2.0f * highPassB, highPassB, 1.0f + highPassAlpha,
                -2.0f * cosf(highPassW), 1.0f - highPassAlpha);

        const float presenceW = 2.0f * static_cast<float>(M_PI) * kPresenceHz / rate;
        const float presenceAlpha = sinf(presenceW) / (2.0f * kPresenceQ);
        const float presenceA = powf(10.0f, kPresenceDb / 40.0f);
        mPresence.Initialize(1.0f + presenceAlpha * presenceA, -2.0f * cosf(presenceW),
                1.0f - presenceAlpha * presenceA, 1.0f + presenceAlpha / presenceA,
                -2.0f * cosf(presenceW), 1.0f - presenceAlpha / presenceA);

        mInputPeak = 0.0f;
        mSpeechEnergy = 0.0;
        mSpeechSamples = 0;
        mLimitedSamples = 0;
    }

    void Process(int16_t* buffer, int32_t numSamples)
    {
        float energy = 0.0f;
        for (int32_t i = 0; i < numSamples; ++i)
        {
            const float in = static_cast<float>(buffer[i]);
            energy += in * in;
            mInputPeak = std::max(mInputPeak, fabsf(in));
            buffer[i] = processSample(in);
        }

        // Only count the frames with speech
        if (numSamples > 0 && energy / numSamples > kSpeechRms * kSpeechRms)
        {
            mSpeechEnergy += energy;
            mSpeechSamples += numSamples;
        }
    }

    /** Level of the speech before the gain in dBFS, for tuning */
    float GetInputLevelDb() const
    {
        return mSpeechSamples == 0
                ? -96.0f
                : static_cast<float>(10.0 *
                          log10(mSpeechEnergy / mSpeechSamples / (kFullScale * kFullScale)));
    }

    /** Highest peak before the gain in dBFS, for tuning */
    float GetInputPeakDb() const
    {
        return 20.0f * log10f(std::max(mInputPeak, 1.0f) / kFullScale);
    }

    /** Share of the speech samples that reached the limiter in percent, for tuning */
    float GetLimitedPercent() const
    {
        return mSpeechSamples == 0 ? 0.0f : 100.0f * mLimitedSamples / mSpeechSamples;
    }

private:
    struct Biquad
    {
        void Initialize(float b0, float b1, float b2, float a0, float a1, float a2)
        {
            mB0 = b0 / a0;
            mB1 = b1 / a0;
            mB2 = b2 / a0;
            mA1 = a1 / a0;
            mA2 = a2 / a0;
            mZ1 = 0.0f;
            mZ2 = 0.0f;
        }

        float Process(float in)
        {
            const float out = mB0 * in + mZ1;
            mZ1 = mB1 * in - mA1 * out + mZ2;
            mZ2 = mB2 * in - mA2 * out;
            return out;
        }

        float mB0 = 1.0f;
        float mB1 = 0.0f;
        float mB2 = 0.0f;
        float mA1 = 0.0f;
        float mA2 = 0.0f;
        float mZ1 = 0.0f;
        float mZ2 = 0.0f;
    };

    static constexpr float kFullScale = 32767.0f;
    static constexpr float kHighPassHz = 350.0f;
    static constexpr float kPresenceHz = 2200.0f;
    static constexpr float kPresenceQ = 0.7f;
    static constexpr float kPresenceDb = 6.0f;
    static constexpr float kAttackSec = 0.0005f;
    static constexpr float kReleaseSec = 0.020f;
    static constexpr float kThresholdDb = -4.0f;  // dBFS, after the gain
    static constexpr float kRatio = 20.0f;
    static constexpr float kKnee = 0.8f * kFullScale;
    static constexpr float kSpeechRms = 100.0f;  // about -50 dBFS

    int16_t processSample(float in)
    {
        const float amplified = mPresence.Process(mHighPass.Process(in)) * mGain;
        const float levelDb = 20.0f * log10f(std::max(fabsf(amplified), 1.0f) / kFullScale);
        const float targetDb = std::max(levelDb - kThresholdDb, 0.0f) * (1.0f - 1.0f / kRatio);
        const float alpha = targetDb > mReductionDb ? mAttack : mRelease;
        mReductionDb = alpha * mReductionDb + (1.0f - alpha) * targetDb;

        float out = amplified * powf(10.0f, -mReductionDb / 20.0f);
        // The first peaks are faster than the attack: limit them softly
        const float magnitude = fabsf(out);
        if (magnitude > kKnee)
        {
            mLimitedSamples++;
            const float range = kFullScale - kKnee;
            out = copysignf(kKnee + range * tanhf((magnitude - kKnee) / range), out);
        }
        return static_cast<int16_t>(lrintf(out));
    }

    float mGain = 1.0f;
    float mAttack = 0.0f;
    float mRelease = 0.0f;
    float mReductionDb = 0.0f;
    Biquad mHighPass;
    Biquad mPresence;

    float mInputPeak = 0.0f;
    double mSpeechEnergy = 0.0;
    int64_t mSpeechSamples = 0;
    int64_t mLimitedSamples = 0;
};

#endif
