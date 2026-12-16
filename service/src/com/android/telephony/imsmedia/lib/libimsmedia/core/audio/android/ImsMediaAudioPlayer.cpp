/**
 * Copyright (C) 2022 The Android Open Source Project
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

#include <stdio.h>
#include <sys/time.h>
// #include <sys/timeb.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <algorithm>
#include <thread>

#include <ImsMediaDefine.h>
#include <ImsMediaTrace.h>
#include <ImsMediaTimer.h>
#include <ImsMediaAudioUtil.h>
#include <ImsMediaAudioPlayer.h>
#include <cutils/properties.h>
#include <stdlib.h>
#include <utils/Errors.h>

#define AAUDIO_STATE_TIMEOUT_NANO (100 * 1000000L)
#define DEFAULT_SAMPLING_RATE     (8000)
#define CODEC_TIMEOUT_NANO        (100000)
#define FRAMES_PER_SECOND         (50)
#define MAX_SPEAKER_GAIN_DB       (24.0f)

using namespace android;

std::atomic<bool> ImsMediaAudioPlayer::sIsSpeakerOn(false);

ImsMediaAudioPlayer::ImsMediaAudioPlayer()
{
    mAudioStream = nullptr;
    mCodec = nullptr;
    mFormat = nullptr;
    mCodecType = 0;
    mCodecMode = 0;
    mSamplingRate = DEFAULT_SAMPLING_RATE;
    mEvsChAwOffset = 0;
    mEvsBandwidth = kEvsBandwidthNone;
    memset(mBuffer, 0, sizeof(mBuffer));
    mSpeakerGainDb = 0.0f;
    mNumConcealed = 0;
    mNumCutSamples = 0;
    mEvsBitRate = 0;
    mEvsCodecHeaderMode = kRtpPayloadHeaderModeEvsHeaderFull;
    mIsFirstFrame = false;
    mIsEvsInitialized = false;
    mIsOctetAligned = false;
    mIsDtxEnabled = false;
}

ImsMediaAudioPlayer::~ImsMediaAudioPlayer() {}

void ImsMediaAudioPlayer::SetSpeakerOn(bool isSpeakerOn)
{
    IMLOGI1("[SetSpeakerOn] %d", isSpeakerOn);
    sIsSpeakerOn = isSpeakerOn;
}

void ImsMediaAudioPlayer::applySpeakerGain(int32_t numSamples)
{
    if (sIsSpeakerOn && mSpeakerGainDb > 0.0f)
    {
        mSpeakerCompressor.Process(reinterpret_cast<int16_t*>(mBuffer), numSamples);
    }
}

void ImsMediaAudioPlayer::SetCodec(int32_t type)
{
    IMLOGD_PACKET1(IM_PACKET_LOG_AUDIO, "[SetCodec] type[%d]", type);
    mCodecType = type;
}

void ImsMediaAudioPlayer::SetEvsBitRate(int32_t bitRate)
{
    mEvsBitRate = bitRate;
    IMLOGD_PACKET1(IM_PACKET_LOG_AUDIO, "[SetEvsBitRate] mEvsBitRate[%d]", mEvsBitRate);
}

void ImsMediaAudioPlayer::SetEvsChAwOffset(int32_t offset)
{
    mEvsChAwOffset = offset;
}

void ImsMediaAudioPlayer::SetSamplingRate(int32_t samplingRate)
{
    mSamplingRate = samplingRate;
}

void ImsMediaAudioPlayer::SetEvsBandwidth(int32_t evsBandwidth)
{
    mEvsBandwidth = (kEvsBandwidth)evsBandwidth;
}

void ImsMediaAudioPlayer::SetEvsPayloadHeaderMode(int32_t EvsPayloadHeaderMode)
{
    mEvsCodecHeaderMode = (kRtpPayloadHeaderMode)EvsPayloadHeaderMode;
}

void ImsMediaAudioPlayer::SetCodecMode(uint32_t mode)
{
    IMLOGD1("[SetCodecMode] mode[%d]", mode);
    mCodecMode = mode;
}

void ImsMediaAudioPlayer::SetDtxEnabled(bool isDtxEnabled)
{
    mIsDtxEnabled = isDtxEnabled;
}

void ImsMediaAudioPlayer::SetOctetAligned(bool isOctetAligned)
{
    mIsOctetAligned = isOctetAligned;
}

void ImsMediaAudioPlayer::ProcessCmr(const uint32_t cmr)
{
    IMLOGD1("[ProcessCmr] cmr[%d]", cmr);

    mCodecMode = cmr;
    Stop();
    Start();
}

bool ImsMediaAudioPlayer::Start()
{
    char kMimeType[128] = {'\0'};
    switch (mCodecType)
    {
        case kAudioCodecAmr:
            sprintf(kMimeType, "audio/3gpp");
            break;
        case kAudioCodecAmrWb:
            sprintf(kMimeType, "audio/amr-wb");
            break;
        case kAudioCodecEvs:
            // TODO: Integration with libEVS is required.
            sprintf(kMimeType, "audio/evs");
            break;
        case kAudioCodecL16:
            sprintf(kMimeType, "audio/l16");
            break;
        default:
            return false;
    }

    // Some audio HALs apply the call tuning only on the modem voice path. The IMS calls use the
    // VoIP route without it and are quiet on the loudspeaker.
    char gain[PROPERTY_VALUE_MAX] = {'\0'};
    property_get("persist.radio.imsmedia.speaker_gain_db", gain, "0");
    const float gainDb = strtof(gain, nullptr);
    mSpeakerGainDb = gainDb > 0.0f ? std::min(gainDb, MAX_SPEAKER_GAIN_DB) : 0.0f;
    mSpeakerCompressor.Initialize(mSpeakerGainDb, mSamplingRate);
    mConcealer.Initialize(mSamplingRate);
    mNumConcealed = 0;
    mNumCutSamples = 0;
    IMLOGI1("[Start] speaker gain[%f]", mSpeakerGainDb);
    openAudioStream();

    if (mAudioStream == nullptr)
    {
        IMLOGE0("[Start] create audio stream failed");
        return false;
    }

    IMLOGD1("[Start] Creating codec[%s]", kMimeType);

    if (mCodecType == kAudioCodecAmr || mCodecType == kAudioCodecAmrWb)
    {
        mFormat = AMediaFormat_new();
        AMediaFormat_setString(mFormat, AMEDIAFORMAT_KEY_MIME, kMimeType);
        AMediaFormat_setInt32(mFormat, AMEDIAFORMAT_KEY_SAMPLE_RATE, mSamplingRate);
        AMediaFormat_setInt32(mFormat, AMEDIAFORMAT_KEY_CHANNEL_COUNT, 1);

        mCodec = AMediaCodec_createDecoderByType(kMimeType);

        if (mCodec == nullptr)
        {
            IMLOGE1("[Start] unable to create %s codec instance", kMimeType);
            AMediaFormat_delete(mFormat);
            mFormat = nullptr;
            return false;
        }

        IMLOGD0("[Start] configure codec");
        media_status_t codecResult = AMediaCodec_configure(mCodec, mFormat, nullptr, nullptr, 0);

        if (codecResult != AMEDIA_OK)
        {
            IMLOGE2("[Start] unable to configure[%s] codec - err[%d]", kMimeType, codecResult);
            AMediaCodec_delete(mCodec);
            mCodec = nullptr;
            AMediaFormat_delete(mFormat);
            mFormat = nullptr;
            return false;
        }
    }

    aaudio_stream_state_t inputState = AAUDIO_STREAM_STATE_STARTING;
    aaudio_stream_state_t nextState = AAUDIO_STREAM_STATE_UNINITIALIZED;
    auto result = AAudioStream_requestStart(mAudioStream);

    if (result != AAUDIO_OK)
    {
        IMLOGE1("[Start] Error start stream[%s]", AAudio_convertResultToText(result));
        if (mCodecType == kAudioCodecAmr || mCodecType == kAudioCodecAmrWb)
        {
            AMediaCodec_delete(mCodec);
            mCodec = nullptr;
            AMediaFormat_delete(mFormat);
            mFormat = nullptr;
        }
        return false;
    }

    result = AAudioStream_waitForStateChange(
            mAudioStream, inputState, &nextState, AAUDIO_STATE_TIMEOUT_NANO);

    if (result == AAUDIO_ERROR_TIMEOUT)
    {
        // The output is only slow, e.g. because the ringtone is still being stopped. The stream
        // gets to the started state with the first frames, giving up would mute the whole call.
        IMLOGW0("[Start] stream is still starting");
        nextState = AAudioStream_getState(mAudioStream);
    }
    else if (result != AAUDIO_OK)
    {
        IMLOGE1("[Start] Error start stream[%s]", AAudio_convertResultToText(result));
        if (mCodecType == kAudioCodecAmr || mCodecType == kAudioCodecAmrWb)
        {
            AMediaCodec_delete(mCodec);
            mCodec = nullptr;
            AMediaFormat_delete(mFormat);
            mFormat = nullptr;
        }
        return false;
    }

    IMLOGI1("[Start] start stream state[%s]", AAudio_convertStreamStateToText(nextState));

    if (mCodecType == kAudioCodecAmr || mCodecType == kAudioCodecAmrWb)
    {
        media_status_t codecResult = AMediaCodec_start(mCodec);
        if (codecResult != AMEDIA_OK)
        {
            IMLOGE1("[Start] unable to start codec - err[%d]", codecResult);
            AMediaCodec_delete(mCodec);
            mCodec = nullptr;
            AMediaFormat_delete(mFormat);
            mFormat = nullptr;
            return false;
        }
    }

    IMLOGD0("[Start] exit");
    return true;
}

void ImsMediaAudioPlayer::Stop()
{
    IMLOGD0("[Stop] enter");
    ImsMediaMutex::Autolock lock(mMutex);
    if (mSpeakerGainDb > 0.0f)
    {
        IMLOGI4("[Stop] loudspeaker: gain[%.1f], speech level[%.1f], peak[%.1f], limited[%.2f%%]",
                mSpeakerGainDb, mSpeakerCompressor.GetInputLevelDb(),
                mSpeakerCompressor.GetInputPeakDb(), mSpeakerCompressor.GetLimitedPercent());
    }
    if ((mCodecType == kAudioCodecAmr || mCodecType == kAudioCodecAmrWb) && (mCodec != nullptr))
    {
        AMediaCodec_stop(mCodec);
        AMediaCodec_delete(mCodec);
        mCodec = nullptr;
    }

    if ((mCodecType == kAudioCodecAmr || mCodecType == kAudioCodecAmrWb) && (mFormat != nullptr))
    {
        AMediaFormat_delete(mFormat);
        mFormat = nullptr;
    }

    if (mAudioStream != nullptr)
    {
        IMLOGI3("[Stop] concealed frames[%u], cut samples[%u], underruns[%d]", mNumConcealed,
                mNumCutSamples, AAudioStream_getXRunCount(mAudioStream));
        aaudio_stream_state_t inputState = AAUDIO_STREAM_STATE_STOPPING;
        aaudio_stream_state_t nextState = AAUDIO_STREAM_STATE_UNINITIALIZED;
        aaudio_result_t result = AAudioStream_requestStop(mAudioStream);

        if (result != AAUDIO_OK)
        {
            IMLOGE1("[Stop] Error stop stream[%s]", AAudio_convertResultToText(result));
        }

        // TODO: if it causes extra delay in stop, optimize later
        result = AAudioStream_waitForStateChange(
                mAudioStream, inputState, &nextState, AAUDIO_STATE_TIMEOUT_NANO);

        if (result != AAUDIO_OK)
        {
            IMLOGE1("[Stop] Error stop stream[%s]", AAudio_convertResultToText(result));
        }

        IMLOGI1("[Stop] stream state[%s]", AAudio_convertStreamStateToText(nextState));

        AAudioStream_close(mAudioStream);
        mAudioStream = nullptr;
    }

    IMLOGD0("[Stop] exit ");
}

bool ImsMediaAudioPlayer::onDataFrame(uint8_t* buffer, uint32_t size, FrameType /*frameType*/,
        bool /*hasNextFrame*/, uint8_t /*nextFrameByte*/)
{
    ImsMediaMutex::Autolock lock(mMutex);

    if (mAudioStream == nullptr)
    {
        return false;
    }

    // a write also updates the state of a stream that is still starting
    aaudio_stream_state_t state = AAudioStream_getState(mAudioStream);

    if (state != AAUDIO_STREAM_STATE_STARTED && state != AAUDIO_STREAM_STATE_STARTING)
    {
        return false;
    }

    if (size == 0 || buffer == nullptr)
    {
        if ((mCodecType == kAudioCodecAmr || mCodecType == kAudioCodecAmrWb) && mCodec != nullptr)
        {
            writeMissingFrame();
        }
        return false;
    }

    if (mCodecType == kAudioCodecAmr || mCodecType == kAudioCodecAmrWb)
    {
        if (mCodec == nullptr)
        {
            return false;
        }
        else
        {
            return decodeAmr(buffer, size);
        }
    }
    else if (mCodecType == kAudioCodecEvs)
    {
        // TODO:Integration with libEVS is required.
        return decodeEvs(buffer, size);
    }
    else if (mCodecType == kAudioCodecL16)
    {
        memcpy(mBuffer, buffer, (MAX_PCM_SIZE * 2));
        // call audio write
        AAudioStream_write(mAudioStream, mBuffer, MAX_PCM_SIZE, 0);
    }
    return false;
}

void ImsMediaAudioPlayer::writeAudio(int32_t numSamples, bool isSilence)
{
    if (isSilence)
    {
        // The stream needs a reserve for the next speech, but keep room for a whole frame
        const int64_t framesRead = AAudioStream_getFramesRead(mAudioStream);
        const int64_t level = AAudioStream_getFramesWritten(mAudioStream) - framesRead;
        const int32_t limit = std::max(numSamples,
                std::min(AAudioStream_getFramesPerBurst(mAudioStream) + numSamples,
                        AAudioStream_getBufferSizeInFrames(mAudioStream) - numSamples));

        // The output starts only when the buffer was full once
        if (framesRead > 0 && level + numSamples > limit)
        {
            return;
        }
    }

    applySpeakerGain(numSamples);
    const aaudio_result_t written = AAudioStream_write(mAudioStream, mBuffer, numSamples, 0);

    if (!isSilence && written >= 0 && written < numSamples)
    {
        mNumCutSamples += numSamples - written;
    }
}

void ImsMediaAudioPlayer::writeMissingFrame()
{
    const int32_t numSamples = mSamplingRate / FRAMES_PER_SECOND;
    const bool isVoice = mConcealer.Conceal(reinterpret_cast<int16_t*>(mBuffer), numSamples);

    if (isVoice)
    {
        mNumConcealed++;
    }

    writeAudio(numSamples, !isVoice);
}

bool ImsMediaAudioPlayer::decodeAmr(uint8_t* buffer, uint32_t size)
{
    auto index = AMediaCodec_dequeueInputBuffer(mCodec, CODEC_TIMEOUT_NANO);

    if (index >= 0)
    {
        size_t bufferSize = 0;
        uint8_t* inputBuffer = AMediaCodec_getInputBuffer(mCodec, index, &bufferSize);
        if (inputBuffer != nullptr)
        {
            memcpy(inputBuffer, buffer, size);
            IMLOGD_PACKET2(IM_PACKET_LOG_AUDIO,
                    "[decodeAmr] queue input buffer index[%d], size[%d]", index, size);

            auto err = AMediaCodec_queueInputBuffer(
                    mCodec, index, 0, size, ImsMediaTimer::GetTimeInMicroSeconds(), 0);
            if (err != AMEDIA_OK)
            {
                IMLOGE1("[decodeAmr] Unable to queue input buffers - err[%d]", err);
            }
        }
    }
    else
    {
        IMLOGE1("[decodeAmr] Unable to get input buffers - err[%d]", index);
    }

    AMediaCodecBufferInfo info;
    index = AMediaCodec_dequeueOutputBuffer(mCodec, &info, CODEC_TIMEOUT_NANO);

    // Get the frame after a change too, otherwise all the audio is played one frame later
    while (index == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED ||
            index == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED)
    {
        if (index == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED)
        {
            if (mFormat != nullptr)
            {
                AMediaFormat_delete(mFormat);
            }

            mFormat = AMediaCodec_getOutputFormat(mCodec);
            IMLOGD1("[decodeAmr] format changed, format[%s]", AMediaFormat_toString(mFormat));
        }

        index = AMediaCodec_dequeueOutputBuffer(mCodec, &info, CODEC_TIMEOUT_NANO);
    }

    if (index >= 0)
    {
        IMLOGD_PACKET5(IM_PACKET_LOG_AUDIO,
                "[decodeAmr] index[%d], size[%d], offset[%d], time[%ld], flags[%d]", index,
                info.size, info.offset, info.presentationTimeUs, info.flags);

        if (info.size > 0)
        {
            size_t buffCapacity;
            uint8_t* buf = AMediaCodec_getOutputBuffer(mCodec, index, &buffCapacity);
            if (buf != nullptr && buffCapacity > 0)
            {
                memcpy(mBuffer, buf, info.size);
                const int32_t numSamples = info.size / 2;
                int16_t* samples = reinterpret_cast<int16_t*>(mBuffer);
                mConcealer.OnFrame(samples, numSamples);
                // call audio write, the SID frames are decoded as silence
                writeAudio(numSamples,
                        std::all_of(samples, samples + numSamples,
                                [](int16_t sample) { return sample == 0; }));
            }
        }

        AMediaCodec_releaseOutputBuffer(mCodec, index, false);
    }
    else if (index == AMEDIACODEC_INFO_TRY_AGAIN_LATER)
    {
        IMLOGD0("[decodeAmr] no output buffer");
    }
    else
    {
        IMLOGD1("[decodeAmr] unexpected index[%d]", index);
    }

    return true;
}

// TODO: Integration with libEVS is required.
bool ImsMediaAudioPlayer::decodeEvs(uint8_t* buffer, uint32_t size)
{
    uint16_t output[PCM_BUFFER_SIZE];
    int decodeSize = 0;

    // TODO: Integration with libEVS is required to decode buffer data.
    (void)buffer;
    (void)size;

    if (!mIsEvsInitialized)
    {
        IMLOGD0("[decodeEvs] Decoder has been initialised");
        mIsEvsInitialized = true;
    }

    if (!mIsFirstFrame)
    {
        IMLOGD0("[decodeEvs] First frame has been decoded");
        mIsFirstFrame = true;
    }

    AAudioStream_write(mAudioStream, output, (decodeSize / 2), 0);
    memset(output, 0, PCM_BUFFER_SIZE);

    return true;
}

void ImsMediaAudioPlayer::openAudioStream()
{
    AAudioStreamBuilder* builder = nullptr;
    aaudio_result_t result = AAudio_createStreamBuilder(&builder);

    if (result != AAUDIO_OK)
    {
        IMLOGE1("[openAudioStream] Error creating stream builder[%s]",
                AAudio_convertResultToText(result));
        return;
    }

    // setup builder
    AAudioStreamBuilder_setInputPreset(builder, AAUDIO_INPUT_PRESET_VOICE_COMMUNICATION);
    AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setChannelCount(builder, 1);
    AAudioStreamBuilder_setSampleRate(builder, mSamplingRate);
    AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_EXCLUSIVE);
    AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setUsage(builder, AAUDIO_USAGE_VOICE_COMMUNICATION);
    AAudioStreamBuilder_setErrorCallback(builder, audioErrorCallback, this);

    // open stream
    result = AAudioStreamBuilder_openStream(builder, &mAudioStream);
    AAudioStreamBuilder_delete(builder);

    if (result != AAUDIO_OK)
    {
        IMLOGE1("[openAudioStream] Failed to openStream. Error[%s]",
                AAudio_convertResultToText(result));
        if (mAudioStream != nullptr)
        {
            AAudioStream_close(mAudioStream);
        }
        mAudioStream = nullptr;
    }
}

void ImsMediaAudioPlayer::restartAudioStream()
{
    ImsMediaMutex::Autolock lock(mMutex);

    if (mAudioStream == nullptr)
    {
        return;
    }

    AAudioStream_requestStop(mAudioStream);
    AAudioStream_close(mAudioStream);

    mAudioStream = nullptr;
    openAudioStream();

    if (mAudioStream == nullptr)
    {
        return;
    }

    aaudio_stream_state_t inputState = AAUDIO_STREAM_STATE_STARTING;
    aaudio_stream_state_t nextState = AAUDIO_STREAM_STATE_UNINITIALIZED;
    aaudio_result_t result = AAudioStream_requestStart(mAudioStream);
    if (result != AAUDIO_OK)
    {
        IMLOGE1("[restartAudioStream] Error start stream[%s]", AAudio_convertResultToText(result));
        return;
    }

    result = AAudioStream_waitForStateChange(
            mAudioStream, inputState, &nextState, 3 * AAUDIO_STATE_TIMEOUT_NANO);

    if (result != AAUDIO_OK)
    {
        IMLOGE1("[restartAudioStream] Error start stream[%s]", AAudio_convertResultToText(result));
        return;
    }

    IMLOGI1("[restartAudioStream] start stream state[%s]",
            AAudio_convertStreamStateToText(nextState));
}

void ImsMediaAudioPlayer::audioErrorCallback(
        AAudioStream* stream, void* userData, aaudio_result_t error)
{
    if (stream == nullptr || userData == nullptr)
    {
        return;
    }

    aaudio_stream_state_t streamState = AAudioStream_getState(stream);
    IMLOGW2("[errorCallback] error[%s], state[%d]", AAudio_convertResultToText(error), streamState);

    if (error == AAUDIO_ERROR_DISCONNECTED)
    {
        // Handle stream restart on a separate thread
        std::thread streamRestartThread(&ImsMediaAudioPlayer::restartAudioStream,
                reinterpret_cast<ImsMediaAudioPlayer*>(userData));
        streamRestartThread.detach();
    }
}
