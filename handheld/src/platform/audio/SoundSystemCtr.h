#ifndef SoundSystemCtr_H__
#define SoundSystemCtr_H__

#include "SoundSystem.h"
#include <3ds.h>

class SoundSystemCtr : public SoundSystem
{
public:
    SoundSystemCtr();
    virtual ~SoundSystemCtr();

    virtual bool isAvailable();
    virtual void enable(bool status);
    virtual void setListenerPos(float x, float y, float z);
    virtual void setListenerAngle(float deg);
    virtual void playAt(const SoundDesc& sound, float x, float y, float z, float volume, float pitch);

private:
    static const int NUM_VOICES = 16;
    static const int CSND_FIRST_CHANNEL = 8;

    enum Backend
    {
        BACKEND_NONE = 0,
        BACKEND_NDSP,
        BACKEND_CSND
    };

    struct Voice
    {
        ndspWaveBuf waveBuf;
        void* data;
        int dataSize;
    };

    void initVoice(int channel);
    void releaseVoice(int channel);
    void reclaimFinishedVoices();
    int formatFor(const SoundDesc& sound) const;
    int csndChannelForVoice(int voice) const { return CSND_FIRST_CHANNEL + voice; }

    Voice voices[NUM_VOICES];
    int voiceIndex;
    Backend backend;
    bool available;
    bool enabled;
    float listenerX;
    float listenerY;
    float listenerZ;
    float listenerAngle;
};

#endif