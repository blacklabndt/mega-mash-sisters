#include "audio.h"
#include <stddef.h>

int sceAudioOutInit(void);
int sceAudioOutOpen(int32_t, int32_t, int32_t, uint32_t, uint32_t, uint32_t);
int sceAudioOutSetVolume(int, int32_t, int32_t *);
int sceAudioOutOutput(int, const void *);
int sceAudioOutClose(int);

int ps5_audio_open(void) {
    int rc = sceAudioOutInit();
    if (rc < 0 && (uint32_t)rc != 0x8026000eu) return rc;
    int port = sceAudioOutOpen(0xff, 0, 0, PS5_AUDIO_FRAMES, PS5_AUDIO_RATE, 1);
    if (port >= 0) {
        int32_t volume[8] = {32768, 32768};
        sceAudioOutSetVolume(port, 3, volume);
    }
    return port;
}
int ps5_audio_submit(int port, const int16_t *stereo) {
    return sceAudioOutOutput(port, stereo);
}
int ps5_audio_close(int port) {
    int drain = sceAudioOutOutput(port, NULL);
    int close = sceAudioOutClose(port);
    return drain < 0 ? drain : close;
}
