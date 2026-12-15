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

#ifndef IMS_MEDIA_LOSS_CONCEALER_H_INCLUDED
#define IMS_MEDIA_LOSS_CONCEALER_H_INCLUDED

#include <algorithm>
#include <math.h>
#include <stdint.h>
#include <string.h>

/**
 * Hides the gaps of missing speech frames.
 *
 * The platform AMR decoder cannot conceal a lost frame. Without this every missing frame is a hard
 * cut in the voice. The last pitch period is repeated and faded out instead, and the next received
 * frame is blended in. After silence, e.g. between the SID frames, this gives silence.
 */
class ImsMediaLossConcealer
{
public:
    void Initialize(int32_t samplingRate)
    {
        mRate = std::min(samplingRate > 0 ? samplingRate : 16000, kMaxRate);
        memset(mHistory, 0, sizeof(mHistory));
        memset(mPeriod, 0, sizeof(mPeriod));
        mLag = 0;
        mPosition = 0;
        mStep = 0.0f;
        mConcealed = 0;
        mIsConcealing = false;
        mHasVoice = false;
    }

    /** Takes a decoded frame, its beginning is changed if it comes after a gap */
    void OnFrame(int16_t* buffer, int32_t numSamples)
    {
        if (mIsConcealing && mHasVoice)
        {
            const int32_t length = std::min(mRate * kBlendMs / 1000, numSamples);

            for (int32_t i = 0; i < length; ++i)
            {
                const float weight = static_cast<float>(i + 1) / (length + 1);
                buffer[i] = toSample(buffer[i] * weight + nextSample() * (1.0f - weight));
            }
        }

        mIsConcealing = false;
        store(buffer, numSamples);
    }

    /**
     * Makes a frame in place of a missing one
     *
     * @return false if the frame is silent
     */
    bool Conceal(int16_t* buffer, int32_t numSamples)
    {
        if (!mIsConcealing)
        {
            start();
        }

        if (!mHasVoice || mConcealed >= mRate * kFadeEndMs / 1000)
        {
            memset(buffer, 0, numSamples * sizeof(int16_t));
            return false;
        }

        for (int32_t i = 0; i < numSamples; ++i)
        {
            buffer[i] = toSample(nextSample());
        }

        return true;
    }

private:
    static constexpr int32_t kMaxRate = 16000;
    static constexpr int32_t kMaxLag = kMaxRate / 50;
    static constexpr int32_t kHistory = kMaxLag * 2;
    static constexpr int32_t kBlendMs = 5;
    static constexpr int32_t kFadeStartMs = 10;
    static constexpr int32_t kFadeEndMs = 60;
    static constexpr float kVoicedCorrelation = 0.5f;

    static int16_t toSample(float value)
    {
        return static_cast<int16_t>(lrintf(std::clamp(value, -32768.0f, 32767.0f)));
    }

    void store(const int16_t* buffer, int32_t numSamples)
    {
        if (numSamples >= kHistory)
        {
            memcpy(mHistory, buffer + numSamples - kHistory, sizeof(mHistory));
        }
        else if (numSamples > 0)
        {
            memmove(mHistory, mHistory + numSamples, (kHistory - numSamples) * sizeof(int16_t));
            memcpy(mHistory + kHistory - numSamples, buffer, numSamples * sizeof(int16_t));
        }
    }

    void start()
    {
        const int16_t* end = mHistory + kHistory;
        const int32_t minLag = mRate / 400;
        const int32_t maxLag = mRate / 50;
        float bestCorrelation = 0.0f;

        mIsConcealing = true;
        mConcealed = 0;
        mPosition = 0;
        mHasVoice = std::any_of(end - maxLag, end, [](int16_t sample) { return sample != 0; });

        if (!mHasVoice)
        {
            return;
        }

        // The distance at which the end of the speech is most similar to what was before it
        mLag = maxLag;

        for (int32_t lag = minLag; lag <= maxLag; ++lag)
        {
            float cross = 0.0f;
            float energy = 0.0f;
            float energyBefore = 0.0f;

            for (int32_t i = 1; i <= maxLag; ++i)
            {
                const float now = end[-i];
                const float before = end[-i - lag];
                cross += now * before;
                energy += now * now;
                energyBefore += before * before;
            }

            const float correlation = cross / sqrtf(energy * energyBefore + 1.0f);

            // prefer the shortest one, its multiples are similar too
            if (correlation > bestCorrelation * 1.02f)
            {
                bestCorrelation = correlation;
                mLag = lag;
            }
        }

        if (bestCorrelation < kVoicedCorrelation)
        {
            mLag = maxLag;  // a short period would turn noise into a tone
        }

        // Blend the end of the period so that it can be repeated without a step
        const int32_t blend = std::max(mLag / 4, 1);

        for (int32_t i = 0; i < mLag; ++i)
        {
            mPeriod[i] = end[i - mLag];
            const int32_t k = i - (mLag - blend);

            if (k >= 0)
            {
                const float weight = static_cast<float>(k + 1) / blend;
                mPeriod[i] = mPeriod[i] * (1.0f - weight) + end[i - 2 * mLag] * weight;
            }
        }

        mStep = static_cast<float>(end[-1]) - end[-mLag - 1];
    }

    float nextSample()
    {
        const int32_t fadeStart = mRate * kFadeStartMs / 1000;
        const int32_t fadeEnd = mRate * kFadeEndMs / 1000;

        if (mConcealed >= fadeEnd)
        {
            return 0.0f;
        }

        float gain = 1.0f;

        if (mConcealed > fadeStart)
        {
            gain = static_cast<float>(fadeEnd - mConcealed) / (fadeEnd - fadeStart);
        }

        // Even out the step to the last received sample within about 2 ms
        const float sample = (mPeriod[mPosition] + mStep) * gain;
        mStep *= 1.0f - 1000.0f / mRate;
        mPosition = (mPosition + 1) % mLag;
        mConcealed++;
        return sample;
    }

    int32_t mRate = kMaxRate;
    int16_t mHistory[kHistory] = {};
    float mPeriod[kMaxLag] = {};
    int32_t mLag = 0;
    int32_t mPosition = 0;
    float mStep = 0.0f;
    int32_t mConcealed = 0;
    bool mIsConcealing = false;
    bool mHasVoice = false;
};

#endif
