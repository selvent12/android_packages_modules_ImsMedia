/**
 * Copyright (C) 2023 The Android Open Source Project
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

#include <gtest/gtest.h>
#include <AudioJitterBuffer.h>
#include <map>

#define TEST_BUFFER_SIZE    10
#define TEST_FRAME_INTERVAL 20

class AudioJitterBufferCallback : public BaseSessionCallback
{
public:
    AudioJitterBufferCallback()
    {
        numNormal = 0;
        numLost = 0;
        numDuplicated = 0;
        numDiscarded = 0;
    }
    virtual ~AudioJitterBufferCallback() {}

    virtual void onEvent(int32_t type, uint64_t param1, uint64_t /*param2*/)
    {
        if (type == kCollectRxRtpStatus)
        {
            SessionCallbackParameter* param = reinterpret_cast<SessionCallbackParameter*>(param1);

            if (param == nullptr)
            {
                return;
            }

            switch (param->param1)
            {
                case kRtpStatusDuplicated:
                    numDuplicated++;
                    break;
                case kRtpStatusLate:
                case kRtpStatusDiscarded:
                    numDiscarded++;
                    break;
                case kRtpStatusNormal:
                    numNormal++;
                    break;
                default:
                    break;
            }

            delete param;
        }
        else if (type == kCollectOptionalInfo)
        {
            SessionCallbackParameter* param = reinterpret_cast<SessionCallbackParameter*>(param1);

            if (param == nullptr)
            {
                return;
            }

            if (param->type == kReportPacketLossGap)
            {
                numLost += param->param2;
            }

            delete param;
        }
    }

    int32_t getNumNormal() { return numNormal; }
    int32_t getNumLost() { return numLost; }
    int32_t getNumDuplicated() { return numDuplicated; }
    int32_t getNumDiscarded() { return numDiscarded; }

private:
    int32_t numNormal;
    int32_t numLost;
    int32_t numDuplicated;
    int32_t numDiscarded;
};

class AudioJitterBufferTest : public ::testing::Test
{
public:
    AudioJitterBufferTest() {}
    virtual ~AudioJitterBufferTest() {}

protected:
    AudioJitterBuffer* mJitterBuffer;
    AudioJitterBufferCallback mCallback;
    int32_t mStartJitterBufferSize;
    int32_t mMinJitterBufferSize;
    int32_t mMaxJitterBufferSize;

    virtual void SetUp() override
    {
        mStartJitterBufferSize = 4;
        mMinJitterBufferSize = 4;
        mMaxJitterBufferSize = 9;

        mJitterBuffer = new AudioJitterBuffer();
        mJitterBuffer->SetCodecType(kAudioCodecAmr);
        mJitterBuffer->SetSessionCallback(&mCallback);
        mJitterBuffer->SetJitterBufferSize(
                mStartJitterBufferSize, mMinJitterBufferSize, mMaxJitterBufferSize);
        mJitterBuffer->SetJitterOptions(200, 100, 2, 1.8f);
        mJitterBuffer->SetStartTime(0);
    }

    virtual void TearDown() override { delete mJitterBuffer; }

    void AddFrame(uint32_t timestamp, uint32_t seq, uint32_t time,
            ImsMediaSubType dataType = MEDIASUBTYPE_AUDIO_NORMAL)
    {
        mJitterBuffer->Add(MEDIASUBTYPE_RTPPAYLOAD, mFrame, sizeof(mFrame), timestamp, false, seq,
                dataType, time);
    }

    bool GetFrame(uint32_t time, uint32_t* timestamp)
    {
        ImsMediaSubType subtype = MEDIASUBTYPE_UNDEFINED;
        ImsMediaSubType dataType = MEDIASUBTYPE_UNDEFINED;
        uint8_t* data = nullptr;
        uint32_t size = 0;
        bool mark = false;
        uint32_t seq = 0;

        if (mJitterBuffer->Get(&subtype, &data, &size, timestamp, &mark, &seq, time, &dataType))
        {
            mJitterBuffer->Delete();
            return true;
        }

        return false;
    }

    uint8_t mFrame[TEST_BUFFER_SIZE] = {1, 2, 3, 4, 5, 6, 7, 0};
};

TEST_F(AudioJitterBufferTest, TestNormalAddGet)
{
    const int32_t kNumFrames = 50;
    char buffer[TEST_BUFFER_SIZE] = {"\x1\x2\x3\x4\x5\x6\x7\x0"};
    int32_t countGet = 0;
    int32_t countGetFrame = 0;
    int32_t countNotGet = 0;
    int32_t getTime = 0;

    ImsMediaSubType subtype = MEDIASUBTYPE_UNDEFINED;
    uint8_t* data = nullptr;
    uint32_t size = 0;
    uint32_t timestamp = 0;
    bool mark = false;
    uint32_t seq = 0;

    for (int32_t i = 0; i < kNumFrames; i++)
    {
        int32_t addTime = i * TEST_FRAME_INTERVAL;
        mJitterBuffer->Add(MEDIASUBTYPE_UNDEFINED, reinterpret_cast<uint8_t*>(buffer),
                sizeof(buffer), i * TEST_FRAME_INTERVAL, false, i, MEDIASUBTYPE_UNDEFINED, addTime);

        getTime = countGet * TEST_FRAME_INTERVAL;

        if (mJitterBuffer->Get(&subtype, &data, &size, &timestamp, &mark, &seq, getTime))
        {
            EXPECT_EQ(size, sizeof(buffer));
            EXPECT_EQ(timestamp, countGetFrame * TEST_FRAME_INTERVAL);
            EXPECT_EQ(seq, countGetFrame);
            mJitterBuffer->Delete();
            countGetFrame++;
        }
        else
        {
            countNotGet++;
        }

        countGet++;
    }

    while (mJitterBuffer->GetCount() > 0)
    {
        getTime = countGet * TEST_FRAME_INTERVAL;

        if (mJitterBuffer->Get(&subtype, &data, &size, &timestamp, &mark, &seq, getTime))
        {
            EXPECT_EQ(size, sizeof(buffer));
            EXPECT_EQ(timestamp, countGetFrame * TEST_FRAME_INTERVAL);
            EXPECT_EQ(seq, countGetFrame);
            mJitterBuffer->Delete();
            countGetFrame++;
        }
        else
        {
            countNotGet++;
        }

        countGet++;
    }

    EXPECT_EQ(countNotGet, mStartJitterBufferSize);
    EXPECT_EQ(mCallback.getNumNormal(), kNumFrames);
}

TEST_F(AudioJitterBufferTest, TestNormalAddGetSeqRounding)
{
    const int32_t kNumFrames = 20;
    char buffer[TEST_BUFFER_SIZE] = {"\x1\x2\x3\x4\x5\x6\x7\x0"};
    int32_t countGet = 0;
    int32_t countGetFrame = 0;
    int32_t countNotGet = 0;
    int32_t getTime = 0;

    ImsMediaSubType subtype = MEDIASUBTYPE_UNDEFINED;
    uint8_t* data = nullptr;
    uint32_t size = 0;
    uint32_t timestamp = 0;
    bool mark = false;
    uint32_t seq = 0;
    uint16_t startSeq = 65530;
    uint16_t addSeq = 0;
    uint16_t getSeq = 0;

    for (int32_t i = 0; i < kNumFrames; i++)
    {
        addSeq = startSeq + (uint16_t)i;
        int32_t addTime = i * TEST_FRAME_INTERVAL;
        mJitterBuffer->Add(MEDIASUBTYPE_UNDEFINED, reinterpret_cast<uint8_t*>(buffer),
                sizeof(buffer), i * TEST_FRAME_INTERVAL, false, addSeq, MEDIASUBTYPE_UNDEFINED,
                addTime);

        getTime = countGet * TEST_FRAME_INTERVAL;

        if (mJitterBuffer->Get(&subtype, &data, &size, &timestamp, &mark, &seq, getTime))
        {
            getSeq = startSeq + (uint16_t)countGetFrame;
            EXPECT_EQ(size, sizeof(buffer));
            EXPECT_EQ(timestamp, countGetFrame * TEST_FRAME_INTERVAL);
            EXPECT_EQ(seq, getSeq);
            mJitterBuffer->Delete();
            countGetFrame++;
        }
        else
        {
            countNotGet++;
        }
        countGet++;
    }

    while (mJitterBuffer->GetCount() > 0)
    {
        getTime = countGet * TEST_FRAME_INTERVAL;

        if (mJitterBuffer->Get(&subtype, &data, &size, &timestamp, &mark, &seq, getTime))
        {
            getSeq = startSeq + (uint16_t)countGetFrame;
            EXPECT_EQ(size, sizeof(buffer));
            EXPECT_EQ(timestamp, countGetFrame * TEST_FRAME_INTERVAL);
            EXPECT_EQ(seq, getSeq);
            mJitterBuffer->Delete();
            countGetFrame++;
        }
        else
        {
            countNotGet++;
        }

        countGet++;
    }

    EXPECT_EQ(countNotGet, mStartJitterBufferSize);
    EXPECT_EQ(mCallback.getNumNormal(), kNumFrames);
}

TEST_F(AudioJitterBufferTest, TestNormalAddGetTimestampRounding)
{
    const int32_t kNumFrames = 50;
    char buffer[TEST_BUFFER_SIZE] = {"\x1\x2\x3\x4\x5\x6\x7\x0"};
    int32_t countGet = 0;
    int32_t countGetFrame = 0;
    int32_t countNotGet = 0;
    int32_t getTime = 0;

    ImsMediaSubType subtype = MEDIASUBTYPE_UNDEFINED;
    uint8_t* data = nullptr;
    uint32_t size = 0;
    uint32_t timestamp = 0;
    bool mark = false;
    uint32_t seq = 0;
    uint32_t startTimestamp = 4294967295 - 200;
    uint32_t addTimestamp = 0;
    uint32_t getTimestamp = 0;

    for (int32_t i = 0; i < kNumFrames; i++)
    {
        addTimestamp = startTimestamp + i * TEST_FRAME_INTERVAL;
        int32_t addTime = i * TEST_FRAME_INTERVAL;
        mJitterBuffer->Add(MEDIASUBTYPE_UNDEFINED, reinterpret_cast<uint8_t*>(buffer),
                sizeof(buffer), addTimestamp, false, i, MEDIASUBTYPE_UNDEFINED, addTime);

        getTime = countGet * TEST_FRAME_INTERVAL;

        if (mJitterBuffer->Get(&subtype, &data, &size, &timestamp, &mark, &seq, getTime))
        {
            getTimestamp = startTimestamp + countGetFrame * TEST_FRAME_INTERVAL;
            EXPECT_EQ(size, sizeof(buffer));
            EXPECT_EQ(timestamp, getTimestamp);
            EXPECT_EQ(seq, countGetFrame);
            mJitterBuffer->Delete();
            countGetFrame++;
        }
        else
        {
            countNotGet++;
        }

        countGet++;
    }

    while (mJitterBuffer->GetCount() > 0)
    {
        getTime = countGet * TEST_FRAME_INTERVAL;

        if (mJitterBuffer->Get(&subtype, &data, &size, &timestamp, &mark, &seq, getTime))
        {
            getTimestamp = startTimestamp + countGetFrame * TEST_FRAME_INTERVAL;
            EXPECT_EQ(size, sizeof(buffer));
            EXPECT_EQ(timestamp, getTimestamp);
            EXPECT_EQ(seq, countGetFrame);
            mJitterBuffer->Delete();
            countGetFrame++;
        }
        else
        {
            countNotGet++;
        }

        countGet++;
    }

    EXPECT_EQ(countNotGet, mStartJitterBufferSize);
    EXPECT_EQ(mCallback.getNumNormal(), kNumFrames);
}

TEST_F(AudioJitterBufferTest, TestAddGetDuplicatedSeqDetection)
{
    const int32_t kNumFrames = 10;
    const int32_t kNumDuplicated = 2;
    char buffer[TEST_BUFFER_SIZE] = {"\x1\x2\x3\x4\x5\x6\x7\x0"};
    int32_t countGet = 0;
    int32_t countGetFrame = 0;
    int32_t countNotGet = 0;
    int32_t getTime = 0;
    uint32_t seq = 0;
    uint32_t addTime = 0;
    uint32_t listSeq[kNumFrames + kNumDuplicated] = {0, 1, 2, 3, 4, 5, 5, 5, 6, 7, 8, 9};
    uint32_t listTimestamp[kNumFrames + kNumDuplicated] = {
            0, 20, 40, 60, 80, 100, 100, 100, 120, 140, 160, 180};

    ImsMediaSubType subtype = MEDIASUBTYPE_UNDEFINED;
    uint8_t* data = nullptr;
    uint32_t size = 0;
    uint32_t timestamp = 0;
    bool mark = false;

    for (int32_t i = 0; i < kNumFrames + kNumDuplicated; i++)
    {
        mJitterBuffer->Add(MEDIASUBTYPE_UNDEFINED, reinterpret_cast<uint8_t*>(buffer),
                sizeof(buffer), listTimestamp[i], false, listSeq[i], MEDIASUBTYPE_UNDEFINED,
                addTime);
        addTime += TEST_FRAME_INTERVAL;

        if (mJitterBuffer->Get(&subtype, &data, &size, &timestamp, &mark, &seq,
                    getTime += TEST_FRAME_INTERVAL))
        {
            EXPECT_EQ(size, sizeof(buffer));
            EXPECT_EQ(timestamp, countGetFrame * TEST_FRAME_INTERVAL);
            EXPECT_EQ(seq, countGetFrame);
            mJitterBuffer->Delete();
            countGetFrame++;
        }
        else
        {
            countNotGet++;
        }

        countGet++;
    }

    while (mJitterBuffer->GetCount() > 0)
    {
        getTime = countGet * TEST_FRAME_INTERVAL;

        if (mJitterBuffer->Get(&subtype, &data, &size, &timestamp, &mark, &seq, getTime))
        {
            EXPECT_EQ(size, sizeof(buffer));
            EXPECT_EQ(timestamp, countGetFrame * TEST_FRAME_INTERVAL);
            EXPECT_EQ(seq, countGetFrame);
            mJitterBuffer->Delete();
            countGetFrame++;
        }
        else
        {
            countNotGet++;
        }

        countGet++;
    }

    EXPECT_EQ(mCallback.getNumLost(), 0);
    EXPECT_EQ(mCallback.getNumDuplicated(), kNumDuplicated);
    EXPECT_EQ(mCallback.getNumDiscarded(), 0);
    EXPECT_EQ(countNotGet, mStartJitterBufferSize - 1);
    EXPECT_EQ(mCallback.getNumNormal(), kNumFrames);
}

TEST_F(AudioJitterBufferTest, TestAddGetInBurstIncoming)
{
    const int32_t kNumFrames = 30;
    char buffer[TEST_BUFFER_SIZE] = {"\x1\x2\x3\x4\x5\x6\x7\x0"};
    int32_t getTime = 0;

    ImsMediaSubType subtype = MEDIASUBTYPE_UNDEFINED;
    uint8_t* data = nullptr;
    uint32_t size = 0;
    uint32_t timestamp = 0;
    bool mark = false;
    uint32_t seq = 0;
    uint16_t startSeq = 0;
    uint16_t addSeq = startSeq;
    uint32_t addTimestamp = 0;
    int32_t iter = 0;
    int32_t addTime = 0;
    uint32_t numBurstFrames = 11;

    while (addSeq < kNumFrames)
    {
        if (iter > 5 && iter < 5 + numBurstFrames)  // not added for 10 frame interval
        {
            addTime += TEST_FRAME_INTERVAL;
        }
        else if (iter == 5 + numBurstFrames)
        {
            do  // 11 frames burst added
            {
                mJitterBuffer->Add(MEDIASUBTYPE_UNDEFINED, reinterpret_cast<uint8_t*>(buffer),
                        sizeof(buffer), addTimestamp, false, addSeq++, MEDIASUBTYPE_AUDIO_NORMAL,
                        addTime);
                addTime += 1;  // 1ms burst
                addTimestamp += TEST_FRAME_INTERVAL;
            } while (++iter < 14);
        }
        else  // normal
        {
            mJitterBuffer->Add(MEDIASUBTYPE_UNDEFINED, reinterpret_cast<uint8_t*>(buffer),
                    sizeof(buffer), addTimestamp, false, addSeq++, MEDIASUBTYPE_AUDIO_NORMAL,
                    addTime);
            addTime += TEST_FRAME_INTERVAL;
            addTimestamp += TEST_FRAME_INTERVAL;
        }

        iter++;

        if (mJitterBuffer->Get(&subtype, &data, &size, &timestamp, &mark, &seq,
                    getTime += TEST_FRAME_INTERVAL))
        {
            mJitterBuffer->Delete();
        }
    }

    while (mJitterBuffer->GetCount() > 0)
    {
        if (mJitterBuffer->Get(&subtype, &data, &size, &timestamp, &mark, &seq,
                    getTime += TEST_FRAME_INTERVAL))
        {
            mJitterBuffer->Delete();
        }
    }

    int kdiscarded = 5;

    EXPECT_EQ(mCallback.getNumLost(), 0);
    EXPECT_EQ(mCallback.getNumDuplicated(), 0);
    EXPECT_EQ(mCallback.getNumDiscarded(), kdiscarded);
    EXPECT_EQ(mCallback.getNumNormal(), kNumFrames - kdiscarded);
}

TEST_F(AudioJitterBufferTest, TestAddGetInReceivingSid)
{
    const int32_t kNumFrames = 20;
    char buffer[TEST_BUFFER_SIZE] = {"\x1\x2\x3\x4\x5\x6\x7\x0"};
    int32_t countGetFrame = 0;
    int32_t getTime = 0;

    ImsMediaSubType subtype = MEDIASUBTYPE_UNDEFINED;
    uint8_t* data = nullptr;
    uint32_t size = 0;
    uint32_t timestamp = 0;
    bool mark = false;
    uint32_t seq = 0;
    uint16_t startSeq = 0;
    uint16_t addSeq = startSeq;
    uint16_t getSeq = startSeq;
    uint32_t addTimestamp = 0;

    int32_t addTime = 0;
    const int32_t kSidInterval = 160;  // ms

    while (addSeq < kNumFrames)
    {
        if (getTime % kSidInterval == 0)
        {
            addTime = kSidInterval * addSeq;
            addTimestamp = addTime;
            mJitterBuffer->Add(MEDIASUBTYPE_UNDEFINED, reinterpret_cast<uint8_t*>(buffer),
                    sizeof(buffer), addTimestamp, false, addSeq++, MEDIASUBTYPE_UNDEFINED, addTime);
        }

        if (mJitterBuffer->Get(&subtype, &data, &size, &timestamp, &mark, &seq, getTime))
        {
            EXPECT_EQ(size, sizeof(buffer));
            EXPECT_EQ(timestamp, countGetFrame * kSidInterval);
            EXPECT_EQ(seq, getSeq++);
            mJitterBuffer->Delete();
            countGetFrame++;
        }

        getTime += TEST_FRAME_INTERVAL;
    }

    while (mJitterBuffer->GetCount() > 0)
    {
        if (mJitterBuffer->Get(&subtype, &data, &size, &timestamp, &mark, &seq, getTime))
        {
            getSeq = startSeq + (uint16_t)countGetFrame;
            EXPECT_EQ(size, sizeof(buffer));
            EXPECT_EQ(timestamp, countGetFrame * kSidInterval);
            EXPECT_EQ(seq, getSeq);
            mJitterBuffer->Delete();
            countGetFrame++;
        }

        getTime += TEST_FRAME_INTERVAL;
    }

    EXPECT_EQ(mCallback.getNumLost(), 0);
    EXPECT_EQ(mCallback.getNumDuplicated(), 0);
    EXPECT_EQ(mCallback.getNumDiscarded(), 0);
    EXPECT_EQ(mCallback.getNumNormal(), kNumFrames);
}

TEST_F(AudioJitterBufferTest, TestAddGetWithShortLost)
{
    const int32_t kNumFrames = 20;
    char buffer[TEST_BUFFER_SIZE] = {"\x1\x2\x3\x4\x5\x6\x7\x0"};
    int32_t countGetFrame = 0;
    int32_t countNotGetFrame = 0;
    int32_t getTime = 0;

    ImsMediaSubType subtype = MEDIASUBTYPE_UNDEFINED;
    uint8_t* data = nullptr;
    uint32_t size = 0;
    uint32_t timestamp = 0;
    bool mark = false;
    uint32_t seq = 0;
    uint16_t startSeq = 0;
    uint16_t addSeq = startSeq;
    uint32_t addTimestamp = 0;
    int32_t addTime = 0;
    uint32_t numLostFrames = 4;

    while (addSeq < kNumFrames)
    {
        addTime = 20 * addSeq;
        addTimestamp = addTime;

        if (addSeq >= 10 && addSeq < 10 + numLostFrames)  // 4 packet lost
        {
            addSeq++;
        }
        else
        {
            mJitterBuffer->Add(MEDIASUBTYPE_UNDEFINED, reinterpret_cast<uint8_t*>(buffer),
                    sizeof(buffer), addTimestamp, false, addSeq++, MEDIASUBTYPE_UNDEFINED, addTime);
        }

        if (mJitterBuffer->Get(&subtype, &data, &size, &timestamp, &mark, &seq, getTime))
        {
            mJitterBuffer->Delete();
            countGetFrame++;
        }
        else
        {
            countNotGetFrame++;
        }

        getTime += TEST_FRAME_INTERVAL;
    }

    while (mJitterBuffer->GetCount() > 0)
    {
        if (mJitterBuffer->Get(&subtype, &data, &size, &timestamp, &mark, &seq, getTime))
        {
            mJitterBuffer->Delete();
            countGetFrame++;
        }
        else
        {
            countNotGetFrame++;
        }

        getTime += TEST_FRAME_INTERVAL;
    }

    EXPECT_EQ(countNotGetFrame, numLostFrames + mStartJitterBufferSize);
    EXPECT_EQ(countGetFrame, kNumFrames - numLostFrames);
    EXPECT_EQ(mCallback.getNumLost(), numLostFrames);
    EXPECT_EQ(mCallback.getNumDuplicated(), 0);
    EXPECT_EQ(mCallback.getNumDiscarded(), 0);
    EXPECT_EQ(mCallback.getNumNormal(), kNumFrames - numLostFrames);
}

TEST_F(AudioJitterBufferTest, TestAddGetWithLongLost)
{
    const int32_t kNumFrames = 30;
    char buffer[TEST_BUFFER_SIZE] = {"\x1\x2\x3\x4\x5\x6\x7\x0"};
    int32_t countGetFrame = 0;
    int32_t countNotGetFrame = 0;
    int32_t getTime = 0;

    ImsMediaSubType subtype = MEDIASUBTYPE_UNDEFINED;
    uint8_t* data = nullptr;
    uint32_t size = 0;
    uint32_t timestamp = 0;
    bool mark = false;
    uint32_t seq = 0;
    uint16_t startSeq = 0;
    uint16_t addSeq = startSeq;
    uint32_t addTimestamp = 0;
    int32_t addTime = 0;
    uint32_t numLostFrames = mMaxJitterBufferSize + 1;

    while (addSeq < kNumFrames)
    {
        addTime = 20 * addSeq;
        addTimestamp = addTime;

        if (addSeq >= 10 && addSeq < 10 + numLostFrames)  // 10 packet lost
        {
            addSeq++;
        }
        else
        {
            mJitterBuffer->Add(MEDIASUBTYPE_UNDEFINED, reinterpret_cast<uint8_t*>(buffer),
                    sizeof(buffer), addTimestamp, false, addSeq++, MEDIASUBTYPE_UNDEFINED, addTime);
        }

        if (mJitterBuffer->Get(&subtype, &data, &size, &timestamp, &mark, &seq, getTime))
        {
            mJitterBuffer->Delete();
            countGetFrame++;
        }
        else
        {
            countNotGetFrame++;
        }

        getTime += TEST_FRAME_INTERVAL;
    }

    while (mJitterBuffer->GetCount() > 0)
    {
        if (mJitterBuffer->Get(&subtype, &data, &size, &timestamp, &mark, &seq, getTime))
        {
            mJitterBuffer->Delete();
            countGetFrame++;
        }
        else
        {
            countNotGetFrame++;
        }

        getTime += TEST_FRAME_INTERVAL;
    }

    EXPECT_EQ(countNotGetFrame, numLostFrames + mStartJitterBufferSize);
    EXPECT_EQ(countGetFrame, kNumFrames - numLostFrames);
    EXPECT_EQ(mCallback.getNumLost(), numLostFrames);
    EXPECT_EQ(mCallback.getNumDuplicated(), 0);
    EXPECT_EQ(mCallback.getNumDiscarded(), 0);
    EXPECT_EQ(mCallback.getNumNormal(), kNumFrames - numLostFrames);
}

TEST_F(AudioJitterBufferTest, TestAddGetWithLostOverOutlier)
{
    const int32_t kNumFrames = 20;
    char buffer[TEST_BUFFER_SIZE] = {"\x1\x2\x3\x4\x5\x6\x7\x0"};
    int32_t countGetFrame = 0;
    int32_t countNotGetFrame = 0;
    int32_t getTime = 0;

    ImsMediaSubType subtype = MEDIASUBTYPE_UNDEFINED;
    uint8_t* data = nullptr;
    uint32_t size = 0;
    uint32_t timestamp = 0;
    bool mark = false;
    uint32_t seq = 0;
    uint32_t countAdd = 0;
    uint16_t startSeq = 30000;
    uint16_t addSeq = startSeq;
    uint32_t addTimestamp = 0;
    int32_t addTime = 0;

    while (countAdd++ < kNumFrames)
    {
        addTime = 20 * countAdd;
        addTimestamp = addTime;

        if (countAdd > 10)
        {
            addSeq += 3000;
        }

        mJitterBuffer->Add(MEDIASUBTYPE_UNDEFINED, reinterpret_cast<uint8_t*>(buffer),
                sizeof(buffer), addTimestamp, false, addSeq++, MEDIASUBTYPE_UNDEFINED, addTime);

        if (mJitterBuffer->Get(&subtype, &data, &size, &timestamp, &mark, &seq, getTime))
        {
            mJitterBuffer->Delete();
            countGetFrame++;
        }
        else
        {
            countNotGetFrame++;
        }

        getTime += TEST_FRAME_INTERVAL;
    }

    while (mJitterBuffer->GetCount() > 0)
    {
        if (mJitterBuffer->Get(&subtype, &data, &size, &timestamp, &mark, &seq, getTime))
        {
            mJitterBuffer->Delete();
            countGetFrame++;
        }
        else
        {
            countNotGetFrame++;
        }

        getTime += TEST_FRAME_INTERVAL;
    }

    EXPECT_EQ(countNotGetFrame, mStartJitterBufferSize);
    EXPECT_EQ(countGetFrame, kNumFrames);
    EXPECT_EQ(mCallback.getNumLost(), 0);
    EXPECT_EQ(mCallback.getNumDuplicated(), 0);
    EXPECT_EQ(mCallback.getNumDiscarded(), 0);
    EXPECT_EQ(mCallback.getNumNormal(), kNumFrames);
}

TEST_F(AudioJitterBufferTest, TestAdditionalDelay)
{
    char buffer[TEST_BUFFER_SIZE] = {"\x1\x2\x3\x4\x5\x6\x7\x0"};

    ImsMediaSubType subtype = MEDIASUBTYPE_UNDEFINED;
    uint8_t* data = nullptr;
    uint32_t size = 0;
    uint32_t timestamp = 0;
    bool mark = false;
    uint32_t seq = 0;
    const uint16_t startSeq = 10000;
    uint16_t addSeq = startSeq;
    uint32_t addTimestamp = 0;
    int32_t addTime = 0;
    int32_t getTime = addTime + mStartJitterBufferSize * TEST_FRAME_INTERVAL;

    for (int i = 0; i < mStartJitterBufferSize; i++)
    {
        mJitterBuffer->Add(MEDIASUBTYPE_UNDEFINED, reinterpret_cast<uint8_t*>(buffer),
                sizeof(buffer), addTimestamp += TEST_FRAME_INTERVAL, false, addSeq++,
                MEDIASUBTYPE_UNDEFINED, addTime += TEST_FRAME_INTERVAL);

        if (mJitterBuffer->Get(&subtype, &data, &size, &timestamp, &mark, &seq,
                    getTime += TEST_FRAME_INTERVAL))
        {
            mJitterBuffer->Delete();
        }
    }

    int32_t additionalDelay = 100;
    mJitterBuffer->SetAdditionalDelay(additionalDelay);

    EXPECT_EQ(mJitterBuffer->GetCurrentSize(),
            additionalDelay / TEST_FRAME_INTERVAL + mStartJitterBufferSize);

    additionalDelay = 200;
    mJitterBuffer->SetAdditionalDelay(additionalDelay);

    EXPECT_EQ(mJitterBuffer->GetCurrentSize(),
            additionalDelay / TEST_FRAME_INTERVAL + mStartJitterBufferSize);
}

TEST_F(AudioJitterBufferTest, TestSizeLimitWithAdditionalDelay)
{
    const int32_t kAdditionalDelay = 200;
    const uint32_t maxSize = mMaxJitterBufferSize + kAdditionalDelay / TEST_FRAME_INTERVAL;
    std::multimap<uint32_t, uint32_t> arrivals;
    uint32_t timestamp = 0;

    // Every second frame is much too late all the time
    for (uint32_t i = 0; i < 10000; i++)
    {
        arrivals.insert({i * TEST_FRAME_INTERVAL + (i > 100 && i % 2 ? 900 : 0), i});
    }

    auto next = arrivals.begin();

    for (uint32_t i = 0; i < 10000; i++)
    {
        const uint32_t time = i * TEST_FRAME_INTERVAL;

        for (; next != arrivals.end() && next->first <= time; next++)
        {
            AddFrame(next->second * TEST_FRAME_INTERVAL, next->second, next->first);
        }

        GetFrame(time + 1, &timestamp);

        if (i == 50)
        {
            mJitterBuffer->SetAdditionalDelay(kAdditionalDelay);
        }

        ASSERT_LE(mJitterBuffer->GetCurrentSize(), maxSize);
    }
}

TEST_F(AudioJitterBufferTest, TestSizeLimitWithPendingUpdate)
{
    const uint32_t kNumFrames = 6000;
    const uint32_t kTalkPeriod = 600;
    const uint32_t kTalkFrames = 540;
    std::multimap<uint32_t, uint32_t> arrivals;
    uint32_t timestamp = 0;

    // Some frames are late all the time. The size grows in the speech, while the update for the
    // same jitter waits for the silence.
    for (uint32_t i = 0; i < kNumFrames; i++)
    {
        arrivals.insert({i * TEST_FRAME_INTERVAL + (i > 100 && i % 10 == 0 ? 100 : 0), i});
    }

    auto next = arrivals.begin();

    for (uint32_t i = 0; i < kNumFrames; i++)
    {
        const uint32_t time = i * TEST_FRAME_INTERVAL;

        for (; next != arrivals.end() && next->first <= time; next++)
        {
            const uint32_t frame = next->second;
            const uint32_t position = frame % kTalkPeriod;

            if (position < kTalkFrames)
            {
                AddFrame(frame * TEST_FRAME_INTERVAL, frame, next->first);
            }
            else if (position % 8 == 2)
            {
                AddFrame(frame * TEST_FRAME_INTERVAL, frame, next->first, MEDIASUBTYPE_AUDIO_SID);
            }
        }

        GetFrame(time + 1, &timestamp);
        ASSERT_LE(mJitterBuffer->GetCurrentSize(), mMaxJitterBufferSize);
        ASSERT_GE(mJitterBuffer->GetCurrentSize(), mMinJitterBufferSize);
    }
}

TEST_F(AudioJitterBufferTest, TestFollowLatePacketsWithManyFrames)
{
    const uint32_t kFramesInPacket = 3;
    const uint32_t kPacketInterval = kFramesInPacket * TEST_FRAME_INTERVAL;
    const uint32_t kStepPacket = 100;
    const uint32_t kStep = 400;
    uint32_t packet = 0;
    uint32_t timestamp = 0;
    uint32_t firstTimestamp = 0;

    for (uint32_t time = 0; time < 20000 && firstTimestamp == 0; time += TEST_FRAME_INTERVAL)
    {
        // All the packets take longer from one moment on
        for (uint32_t arrival = 0;; packet++)
        {
            arrival = packet * kPacketInterval + (packet >= kStepPacket ? kStep : 0);

            if (arrival > time)
            {
                break;
            }

            for (uint32_t i = 0; i < kFramesInPacket; i++)
            {
                AddFrame(packet * kPacketInterval + i * TEST_FRAME_INTERVAL, packet, arrival);
            }
        }

        if (GetFrame(time + 1, &timestamp) && timestamp >= kStepPacket * kPacketInterval)
        {
            firstTimestamp = timestamp;
        }
    }

    // The whole packet is played, not only its last frame
    ASSERT_GT(firstTimestamp, 0);
    EXPECT_EQ(firstTimestamp % kPacketInterval, 0);
}

TEST_F(AudioJitterBufferTest, TestShortenDelayWithLostFrames)
{
    const uint32_t kNumFrames = 2000;
    const uint32_t kStall = 200;
    uint32_t added = 0;
    uint32_t stall = 0;
    uint32_t timestamp = 0;
    uint32_t delay = 0;

    for (uint32_t i = 0; i < kNumFrames; i++)
    {
        // The output stalls once after the start of the call
        if (i == 300)
        {
            stall = kStall;
        }

        const uint32_t time = i * TEST_FRAME_INTERVAL + stall;

        for (; added * TEST_FRAME_INTERVAL <= time; added++)
        {
            // Each time 50 frames were played, the next one is a lost one
            if (added % 11 != 10)
            {
                AddFrame(added * TEST_FRAME_INTERVAL, added, added * TEST_FRAME_INTERVAL);
            }
        }

        if (GetFrame(time + 1, &timestamp))
        {
            delay = time - timestamp;
        }
    }

    EXPECT_LT(delay, kStall);
}
