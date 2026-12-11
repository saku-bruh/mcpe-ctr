#include "SoundSystemCtr.h"
#include "../../client/sound/Sound.h"
#include "../log.h"
#include <cstring>

static int alignUp(int value, int alignment)
{
    return (value + alignment - 1) & ~(alignment - 1);
}

SoundSystemCtr::SoundSystemCtr()
:   voiceIndex(0),
    backend(BACKEND_NONE),
    available(false),
    enabled(true),
    listenerX(0.0f),
    listenerY(0.0f),
    listenerZ(0.0f),
    listenerAngle(0.0f)
{
    std::memset(voices, 0, sizeof(voices));

    Result result = ndspInit();
    if (R_SUCCEEDED(result)) {
        backend = BACKEND_NDSP;
        ndspSetOutputMode(NDSP_OUTPUT_STEREO);
        ndspSetClippingMode(NDSP_CLIP_SOFT);
        ndspSetMasterVol(1.0f);

        for (int i = 0; i < NUM_VOICES; i++) {
            initVoice(i);
        }

        available = true;
        LOGI("SoundSystemCtr NDSP initialized successfully.\n");
        return;
    }

    LOGI("NDSP init failed: 0x%08lX, trying CSND fallback\n", (unsigned long)result);
    result = csndInit();
    if (R_FAILED(result)) {
        LOGI("CSND init failed: 0x%08lX\n", (unsigned long)result);
        return;
    }

    backend = BACKEND_CSND;
    available = true;
    LOGI("SoundSystemCtr CSND fallback initialized successfully.\n");
}

SoundSystemCtr::~SoundSystemCtr()
{
    if (!available) return;

    for (int i = 0; i < NUM_VOICES; i++) {
        releaseVoice(i);
    }

    if (backend == BACKEND_NDSP) {
        ndspExit();
    } else if (backend == BACKEND_CSND) {
        csndExit();
    }
    backend = BACKEND_NONE;
    available = false;
}

bool SoundSystemCtr::isAvailable()
{
    return available;
}

void SoundSystemCtr::enable(bool status)
{
    enabled = status;
}

void SoundSystemCtr::setListenerPos(float x, float y, float z)
{
    listenerX = x;
    listenerY = y;
    listenerZ = z;
}

void SoundSystemCtr::setListenerAngle(float deg)
{
    listenerAngle = deg;
}

void SoundSystemCtr::initVoice(int channel)
{
    if (backend != BACKEND_NDSP) return;

    ndspChnReset(channel);
    ndspChnInitParams(channel);
    ndspChnSetInterp(channel, NDSP_INTERP_LINEAR);

    float mix[12] = {};
    mix[0] = 1.0f;
    mix[1] = 1.0f;
    ndspChnSetMix(channel, mix);
}

void SoundSystemCtr::releaseVoice(int channel)
{
    if (backend == BACKEND_NDSP) {
        ndspChnReset(channel);
    } else if (backend == BACKEND_CSND && voices[channel].data != NULL) {
        int chn = csndChannelForVoice(channel);
        u8 playing = 0;
        if (R_SUCCEEDED(csndIsPlaying(chn, &playing)) && playing) {
            CSND_SetPlayState(chn, 0);
            csndExecCmds(true);
        }
    }

    if (voices[channel].data != NULL) {
        linearFree(voices[channel].data);
        voices[channel].data = NULL;
        voices[channel].dataSize = 0;
    }

    std::memset(&voices[channel].waveBuf, 0, sizeof(voices[channel].waveBuf));
}

void SoundSystemCtr::reclaimFinishedVoices()
{
    for (int i = 0; i < NUM_VOICES; i++) {
        if (voices[i].data == NULL) continue;
        if (backend == BACKEND_NDSP) {
            if (voices[i].waveBuf.status == NDSP_WBUF_DONE) {
                releaseVoice(i);
            }
        } else if (backend == BACKEND_CSND) {
            u8 playing = 0;
            if (R_SUCCEEDED(csndIsPlaying(csndChannelForVoice(i), &playing)) && !playing) {
                linearFree(voices[i].data);
                voices[i].data = NULL;
                voices[i].dataSize = 0;
            }
        }
    }
}

int SoundSystemCtr::formatFor(const SoundDesc& sound) const
{
    if (sound.byteWidth == 1) {
        return sound.channels == 2 ? NDSP_FORMAT_STEREO_PCM8 : NDSP_FORMAT_MONO_PCM8;
    }

    return sound.channels == 2 ? NDSP_FORMAT_STEREO_PCM16 : NDSP_FORMAT_MONO_PCM16;
}

void SoundSystemCtr::playAt(const SoundDesc& sound, float x, float y, float z, float volume, float pitch)
{
    if (!available || !enabled || !sound.isValid() || sound.size <= 0) return;
    if (sound.channels <= 0 || sound.byteWidth <= 0 || sound.numFrames <= 0) return;
    if (volume <= 0.0f) return;
    if (pitch < 0.01f) pitch = 1.0f;
    if (volume > 1.0f) volume = 1.0f;

    reclaimFinishedVoices();

    int channel = voiceIndex;
    voiceIndex++;
    if (voiceIndex >= NUM_VOICES) {
        voiceIndex = 0;
    }

    releaseVoice(channel);

    const int targetChannels = (backend == BACKEND_CSND) ? 1 : sound.channels;
    const int playbackBytes = sound.numFrames * targetChannels * sound.byteWidth;
    const int dataSize = alignUp(playbackBytes + 128, 0x80);
    void* data = linearAlloc(dataSize);
    if (data == NULL) {
        // Free active voices if linear RAM is tight and retry once.
        for (int i = 0; i < NUM_VOICES && data == NULL; i++) {
            int victim = (channel + 1 + i) % NUM_VOICES;
            if (voices[victim].data != NULL) {
                releaseVoice(victim);
                data = linearAlloc(dataSize);
            }
        }
        if (data == NULL) {
            LOGI("Sound allocation failed: %d bytes\n", dataSize);
            initVoice(channel);
            return;
        }
    }

    std::memset(data, 0, dataSize);
    if (backend == BACKEND_CSND && sound.channels == 2) {
        if (sound.byteWidth == 2) {
            const int16_t* src = reinterpret_cast<const int16_t*>(sound.frames);
            int16_t* dst = reinterpret_cast<int16_t*>(data);
            for (int i = 0; i < sound.numFrames; i++) {
                dst[i] = static_cast<int16_t>((static_cast<int32_t>(src[i * 2]) + static_cast<int32_t>(src[i * 2 + 1])) / 2);
            }
        } else {
            const int8_t* src = reinterpret_cast<const int8_t*>(sound.frames);
            int8_t* dst = reinterpret_cast<int8_t*>(data);
            for (int i = 0; i < sound.numFrames; i++) {
                dst[i] = static_cast<int8_t>((static_cast<int>(src[i * 2]) + static_cast<int>(src[i * 2 + 1])) / 2);
            }
        }
    } else {
        std::memcpy(data, sound.frames, playbackBytes);
    }

    if (backend == BACKEND_CSND) {
        GSPGPU_FlushDataCache(data, dataSize);

        Voice& voice = voices[channel];
        voice.data = data;
        voice.dataSize = dataSize;

        u32 flags = SOUND_ONE_SHOT | SOUND_LINEAR_INTERP |
                    (sound.byteWidth == 1 ? SOUND_FORMAT_8BIT : SOUND_FORMAT_16BIT);
        u32 rate = static_cast<u32>(sound.frameRate * pitch);
        if (rate < 4000) rate = 4000;
        if (rate > 96000) rate = 96000;

        csndPlaySound(csndChannelForVoice(channel), flags, rate, volume, 0.0f, data, data, playbackBytes);
        return;
    }

    DSP_FlushDataCache(data, dataSize);

    initVoice(channel);
    ndspChnSetRate(channel, sound.frameRate * pitch);
    ndspChnSetFormat(channel, formatFor(sound));

    float mix[12] = {};
    mix[0] = volume;
    mix[1] = volume;
    ndspChnSetMix(channel, mix);

    Voice& voice = voices[channel];
    voice.data = data;
    voice.dataSize = dataSize;
    std::memset(&voice.waveBuf, 0, sizeof(voice.waveBuf));
    voice.waveBuf.data_vaddr = data;
    voice.waveBuf.nsamples = sound.numFrames;
    voice.waveBuf.looping = false;

    ndspChnWaveBufAdd(channel, &voice.waveBuf);
}
