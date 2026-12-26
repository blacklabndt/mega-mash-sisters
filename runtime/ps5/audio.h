#pragma once
#include <stdint.h>
enum { PS5_AUDIO_FRAMES = 256, PS5_AUDIO_RATE = 48000 };
int ps5_audio_open(void);
int ps5_audio_submit(int port, const int16_t *stereo);
int ps5_audio_close(int port);
