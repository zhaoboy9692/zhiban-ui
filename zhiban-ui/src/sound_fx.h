#ifndef SOUND_FX_H
#define SOUND_FX_H

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SFX_MUYU = 0,
    SFX_DING,
    SFX_ALARM,
    SFX_DICE,
    SFX_KEY_CLICK
} SfxKind;

void sound_fx_play(SfxKind kind);
void sound_fx_play_mp3_url(const char *url, const char *cache_path);
void sound_fx_play_mp3_url_fb(const char *url, const char *fallback_url, const char *cache_path);
int  sound_fx_fetch_mp3(const char *url, const char *cache_path);
void sound_fx_stop(void);
int  sound_fx_is_busy(void);
int  sound_fx_is_playing_pcm(void);
int  sound_fx_last_failed(void);

#ifdef __cplusplus
}
#endif

#endif
