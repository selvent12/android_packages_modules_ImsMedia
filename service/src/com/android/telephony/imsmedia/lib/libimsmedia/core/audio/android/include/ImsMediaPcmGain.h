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

#ifndef IMS_MEDIA_PCM_GAIN_H_INCLUDED
#define IMS_MEDIA_PCM_GAIN_H_INCLUDED

#include <cutils/properties.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>

/**
 * Optional digital gain for the call audio that is played on the loudspeaker.
 *
 * Some audio HALs apply the call tuning only on the modem voice path. The IMS
 * calls use the VoIP route without it and are quiet on the loudspeaker. The
 * gain in dB is read when a stream starts:
 *   persist.radio.imsmedia.speaker_gain_db
 * Unset or <= 0 means no change. Peaks above the knee are soft-limited instead
 * of hard-clipped.
 */
namespace ImsMediaPcmGain
{
static constexpr float kMaxGainDb = 24.0f;
static constexpr float kKnee = 24576.0f;  // -2.5 dBFS
static constexpr float kFullScale = 32767.0f;

inline float LoadGain(const char* property)
{
    char value[PROPERTY_VALUE_MAX] = {'\0'};
    property_get(property, value, "0");

    float db = strtof(value, nullptr);
    if (!(db > 0.0f))  // also rejects NaN
    {
        return 1.0f;
    }
    if (db > kMaxGainDb)
    {
        db = kMaxGainDb;
    }
    return powf(10.0f, db / 20.0f);
}

inline int16_t ApplySample(int16_t sample, float gain)
{
    float x = static_cast<float>(sample) * gain;
    float mag = fabsf(x);
    if (mag > kKnee)
    {
        const float range = kFullScale - kKnee;
        mag = kKnee + range * tanhf((mag - kKnee) / range);
        x = x < 0.0f ? -mag : mag;
    }
    return static_cast<int16_t>(lrintf(x));
}

inline void Apply(int16_t* buffer, int32_t numSamples, float gain)
{
    if (buffer == nullptr || gain == 1.0f)
    {
        return;
    }
    for (int32_t i = 0; i < numSamples; ++i)
    {
        buffer[i] = ApplySample(buffer[i], gain);
    }
}
}  // namespace ImsMediaPcmGain

#endif
