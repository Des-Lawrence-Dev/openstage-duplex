// Fake libasound for tests/alsa_smoke.cpp: capture produces a counting ramp, playback records what it is given.
#include <alsa/asoundlib.h>
#include <cstring>
#include <vector>
#include <unistd.h>
struct _snd_pcm { bool capture; };
struct _snd_pcm_hw_params { int x; };
std::vector<int32_t> g_played;
static int g_ch = 2;
static long g_counter = 0;
const char* snd_strerror(int) { return "fake"; }
int snd_card_next(int* c) { *c = (*c < 0) ? 0 : -1; return 0; }
int snd_card_get_name(int, char** n) { *n = static_cast<char*>(std::malloc(16)); std::strcpy(*n, "Fake USB Card"); return 0; }
int snd_pcm_open(snd_pcm_t** h, const char*, snd_pcm_stream_t s, int) { *h = new _snd_pcm{s == SND_PCM_STREAM_CAPTURE}; return 0; }
int snd_pcm_close(snd_pcm_t* h) { delete h; return 0; }
int snd_pcm_link(snd_pcm_t*, snd_pcm_t*) { return 0; }
int snd_pcm_start(snd_pcm_t*) { return 0; }
int snd_pcm_drop(snd_pcm_t*) { return 0; }
int snd_pcm_recover(snd_pcm_t*, int e, int) { return e; }
snd_pcm_sframes_t snd_pcm_readi(snd_pcm_t*, void* buf, snd_pcm_uframes_t n) {
  usleep(1000);
  auto* p = static_cast<int32_t*>(buf);
  for (snd_pcm_uframes_t i = 0; i < n; ++i, ++g_counter)
    for (int c = 0; c < g_ch; ++c) p[i * g_ch + c] = (c == 0) ? (g_counter % 1000) * 1000000 : 0;
  return static_cast<snd_pcm_sframes_t>(n);
}
snd_pcm_sframes_t snd_pcm_writei(snd_pcm_t*, const void* buf, snd_pcm_uframes_t n) {
  const auto* p = static_cast<const int32_t*>(buf);
  for (snd_pcm_uframes_t i = 0; i < n; ++i) g_played.push_back(p[i * g_ch]);
  return static_cast<snd_pcm_sframes_t>(n);
}
int snd_pcm_hw_params_any(snd_pcm_t*, snd_pcm_hw_params_t*) { return 0; }
int snd_pcm_hw_params_set_access(snd_pcm_t*, snd_pcm_hw_params_t*, snd_pcm_access_t) { return 0; }
int snd_pcm_hw_params_set_format(snd_pcm_t*, snd_pcm_hw_params_t*, snd_pcm_format_t f) { return f == SND_PCM_FORMAT_S32_LE ? 0 : -1; }
int snd_pcm_hw_params_get_channels_max(const snd_pcm_hw_params_t*, unsigned* m) { *m = 2; return 0; }
int snd_pcm_hw_params_set_channels(snd_pcm_t*, snd_pcm_hw_params_t*, unsigned c) { g_ch = static_cast<int>(c); return 0; }
int snd_pcm_hw_params_set_rate_near(snd_pcm_t*, snd_pcm_hw_params_t*, unsigned*, int*) { return 0; }
int snd_pcm_hw_params_set_period_size_near(snd_pcm_t*, snd_pcm_hw_params_t*, snd_pcm_uframes_t*, int*) { return 0; }
int snd_pcm_hw_params_set_buffer_size_near(snd_pcm_t*, snd_pcm_hw_params_t*, snd_pcm_uframes_t*) { return 0; }
int snd_pcm_hw_params(snd_pcm_t*, snd_pcm_hw_params_t*) { return 0; }
int snd_pcm_hw_params_get_period_size(const snd_pcm_hw_params_t*, snd_pcm_uframes_t*, int*) { return 0; }
