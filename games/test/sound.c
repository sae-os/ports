// SPDX-License-Identifier: AGPL-3.0-only
// Play tones through SDL and OpenAL. The QEMU test records and checks them.
#include <AL/al.h>
#include <AL/alc.h>
#include <SDL2/SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define RATE 44100
#define CHUNK 4096

#define CHECK(ok) \
    do { \
        if (!(ok)) { \
            printf("games-sound: line %d: %s failed: %s\n", __LINE__, #ok, SDL_GetError()); \
            exit(1); \
        } \
    } while (0)

struct tone {
    double frequency;
    int next, end, calls;
};

static short sample(double frequency, int at) {
    return (short)(9000 * sin(2 * M_PI * frequency * at / RATE));
}

static void SDLCALL fill(void *data, Uint8 *stream, int bytes) {
    struct tone *tone = data;
    short *out = (short *)stream;
    tone->calls++;
    for (int i = 0; i < bytes / 4; ++i, ++tone->next)
        out[2 * i] = out[2 * i + 1] =
            tone->next < tone->end ? sample(tone->frequency, tone->next) : 0;
}

// Open the card again for each tone, as a game does when its settings change.
static void sdl_tone(double frequency, double seconds) {
    struct tone tone = {frequency, 0, (int)(seconds * RATE), 0};
    SDL_AudioSpec want = {.freq = RATE, .format = AUDIO_S16SYS, .channels = 2, .samples = 1024,
        .callback = fill, .userdata = &tone}, have;
    SDL_AudioDeviceID device = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    CHECK(device);
    Uint64 start = SDL_GetTicks64();
    SDL_PauseAudioDevice(device, 0);
    SDL_Delay((Uint32)(seconds * 1000) + 100);
    SDL_LockAudioDevice(device);
    int played = tone.next, calls = tone.calls;
    SDL_UnlockAudioDevice(device);
    Uint64 took = SDL_GetTicks64() - start;
    SDL_CloseAudioDevice(device);
    // The rate shows how much sound waits in front of the speaker.
    long ahead = (long)played * 1000 / RATE - (long)took;
    printf("games-sound: %d Hz with %d callbacks, %ld ms ahead\n", (int)frequency, calls, ahead);
    CHECK(played >= tone.end);
    CHECK(ahead < 150);
}

static void queue(ALuint source, ALuint buffer, int *next) {
    static short data[CHUNK * 2];
    for (int i = 0; i < CHUNK; ++i, ++*next)
        data[2 * i] = data[2 * i + 1] = *next < RATE * 2 ? sample(660, *next) / 2 : 0;
    alBufferData(buffer, AL_FORMAT_STEREO16, data, sizeof data, RATE);
    alSourceQueueBuffers(source, 1, &buffer);
}

// Streamed music and an effect at the same time. Both have the same pitch and
// phase, so that a mistake in either one breaks the sum.
static void openal(void) {
    ALCdevice *device = alcOpenDevice(NULL);
    CHECK(device);
    ALCcontext *context = alcCreateContext(device, NULL);
    CHECK(context && alcMakeContextCurrent(context));
    ALuint sources[2], buffers[4], effect;
    alGenSources(2, sources);
    alGenBuffers(4, buffers);
    alGenBuffers(1, &effect);
    int next = 0;
    for (int i = 0; i < 4; ++i)
        queue(sources[0], buffers[i], &next);
    static short data[RATE];
    for (int i = 0; i < RATE; ++i)
        data[i] = sample(660, i) / 2;
    alBufferData(effect, AL_FORMAT_MONO16, data, sizeof data, RATE);
    alSourcei(sources[1], AL_BUFFER, (ALint)effect);
    alSourcePlayv(2, sources);
    CHECK(alGetError() == AL_NO_ERROR);
    int refills = 0;
    for (Uint64 start = SDL_GetTicks64(); SDL_GetTicks64() - start < 2200; SDL_Delay(5)) {
        ALint done, state;
        alGetSourcei(sources[0], AL_BUFFERS_PROCESSED, &done);
        for (; done > 0; --done, ++refills) {
            ALuint buffer;
            alSourceUnqueueBuffers(sources[0], 1, &buffer);
            queue(sources[0], buffer, &next);
        }
        alGetSourcei(sources[0], AL_SOURCE_STATE, &state);
        CHECK(state == AL_PLAYING);
    }
    ALint state;
    alGetSourcei(sources[1], AL_SOURCE_STATE, &state);
    CHECK(state == AL_STOPPED);
    CHECK(alGetError() == AL_NO_ERROR);
    printf("games-sound: OpenAL refilled %d buffers\n", refills);
    alSourceStopv(2, sources);
    alDeleteSources(2, sources);
    alDeleteBuffers(4, buffers);
    alDeleteBuffers(1, &effect);
    alcMakeContextCurrent(NULL);
    alcDestroyContext(context);
    CHECK(alcCloseDevice(device));
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    setenv("SDL_VIDEODRIVER", "dummy", 1);
    CHECK(SDL_Init(SDL_INIT_AUDIO) == 0);
    printf("games-sound: driver %s\n", SDL_GetCurrentAudioDriver());
    sdl_tone(440, 1);
    sdl_tone(1000, 0.5);
    openal();
    sdl_tone(880, 0.5);
    SDL_Quit();
    puts("games-sound: PASS");
    return 0;
}
