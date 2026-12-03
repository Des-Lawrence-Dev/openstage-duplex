// Type-check-only stand-in for <alsa/asoundlib.h>: declares just what device_alsa.cpp uses.
#pragma once
#include <cstdint>
#include <cstdlib>
typedef struct _snd_pcm snd_pcm_t;
typedef struct _snd_pcm_hw_params snd_pcm_hw_params_t;
typedef unsigned long snd_pcm_uframes_t;
typedef long snd_pcm_sframes_t;
typedef enum { SND_PCM_FORMAT_S16_LE = 2, SND_PCM_FORMAT_S32_LE = 10 } snd_pcm_format_t;
typedef enum { SND_PCM_STREAM_PLAYBACK = 0, SND_PCM_STREAM_CAPTURE = 1 } snd_pcm_stream_t;
typedef enum { SND_PCM_ACCESS_RW_INTERLEAVED = 3 } snd_pcm_access_t;
const char* snd_strerror(int);
int snd_card_next(int*);
int snd_card_get_name(int, char**);
int snd_pcm_open(snd_pcm_t**, const char*, snd_pcm_stream_t, int);
int snd_pcm_close(snd_pcm_t*);
int snd_pcm_link(snd_pcm_t*, snd_pcm_t*);
int snd_pcm_start(snd_pcm_t*);
int snd_pcm_drop(snd_pcm_t*);
int snd_pcm_recover(snd_pcm_t*, int, int);
snd_pcm_sframes_t snd_pcm_readi(snd_pcm_t*, void*, snd_pcm_uframes_t);
snd_pcm_sframes_t snd_pcm_writei(snd_pcm_t*, const void*, snd_pcm_uframes_t);
int snd_pcm_hw_params_malloc(snd_pcm_hw_params_t**);
int snd_pcm_hw_params_any(snd_pcm_t*, snd_pcm_hw_params_t*);
int snd_pcm_hw_params_set_access(snd_pcm_t*, snd_pcm_hw_params_t*, snd_pcm_access_t);
int snd_pcm_hw_params_set_format(snd_pcm_t*, snd_pcm_hw_params_t*, snd_pcm_format_t);
int snd_pcm_hw_params_get_channels_max(const snd_pcm_hw_params_t*, unsigned*);
int snd_pcm_hw_params_set_channels(snd_pcm_t*, snd_pcm_hw_params_t*, unsigned);
int snd_pcm_hw_params_set_rate_near(snd_pcm_t*, snd_pcm_hw_params_t*, unsigned*, int*);
int snd_pcm_hw_params_set_period_size_near(snd_pcm_t*, snd_pcm_hw_params_t*, snd_pcm_uframes_t*, int*);
int snd_pcm_hw_params_set_buffer_size_near(snd_pcm_t*, snd_pcm_hw_params_t*, snd_pcm_uframes_t*);
int snd_pcm_hw_params(snd_pcm_t*, snd_pcm_hw_params_t*);
int snd_pcm_hw_params_get_period_size(const snd_pcm_hw_params_t*, snd_pcm_uframes_t*, int*);
#define snd_pcm_hw_params_alloca(p) (*(p) = static_cast<snd_pcm_hw_params_t*>(alloca(1024)))
#include <alloca.h>
