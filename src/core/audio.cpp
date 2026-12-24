#include "core/audio.hpp"
#include "assets_meta.hpp"
#include "core/save.hpp"
#include <aesndlib.h>
#include <algorithm>
#include <cstring>
#include <gccore.h>
#include <malloc.h>

AudioSystem g_audio;

namespace {

constexpr int VOICE_COUNT = 16;
constexpr int CH_BGM = 0;
constexpr int CH_FLAME = 1;
constexpr int CH_LASER = 2;
constexpr int CH_GRAPPLE = 3;
constexpr int CH_CICADA = 4;
constexpr int CH_RAIN = 5;
constexpr int CH_LAUGH = 6;
constexpr int CH_FIRST_ONESHOT = 7;

constexpr int PCM_BUF_SAMPLES = 2048; // 4096 bytes per double-buffer (32-byte aligned)

const int8_t IMA_INDEX_TABLE[16] = { -1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8 };
const int16_t IMA_STEP_TABLE[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230,
    253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
    1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327,
    3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487,
    12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

struct VoiceState {
    AESNDPB* pb = nullptr;
    int16_t* bufs[2] = { nullptr, nullptr };
    volatile int bufIdx = 0;
    volatile bool active = false;
    volatile bool loop = false;
    volatile uint32_t clipIdx = 0;
    volatile uint32_t samplePos = 0;
    volatile int32_t predictor = 0;
    volatile int32_t stepIndex = 0;
};

VoiceState s_voices[VOICE_COUNT];
int s_nextOneShot = CH_FIRST_ONESHOT;
uint32_t s_elapsedMs = 0;
uint32_t s_lastSfxMs[static_cast<int>(SfxId::COUNT)] = {};
uint32_t s_trackSamplePos[static_cast<int>(MusicTrack::None)] = {};

bool s_flameActive = false;
bool s_laserActive = false;
bool s_grappleActive = false;
bool s_cicadaActive = false;
bool s_rainActive = false;
bool s_rainAcid = false;
bool s_rainVoiceAcid = false;
int s_rainFadeMs = 0;
constexpr int RAIN_FADE_TOTAL_MS = 800;
bool s_laughActive = false;
int s_laughWaitMs = 0;

struct SfxMeta {
    Assets::AudioId clip;
    uint16_t vol; // x1000
    uint16_t debounceMs;
    bool sfxScaled;
};

SfxMeta sfxMeta(SfxId id) {
    using A = Assets::AudioId;
    switch (id) {
        case SfxId::Swing:         return { A::sfx_tone_swing,        140, 0,   true };
        case SfxId::Shoot:         return { A::sfx_tone_shoot,        90,  0,   true };
        case SfxId::EnemyShoot:    return { A::sfx_tone_enemy_shoot,  76,  45,  true };
        case SfxId::Hit:           return { A::sfx_tone_hit,          140, 0,   true };
        case SfxId::PlayerHurt:    return { A::sfx_tone_player_hurt,  200, 0,   true };
        case SfxId::Dodge:         return { A::sfx_tone_dodge,        120, 0,   true };
        case SfxId::Pickup:        return { A::sfx_tone_pickup,       140, 0,   true };
        case SfxId::BreakItem:     return { A::sfx_tone_break,        160, 0,   true };
        case SfxId::Unlock:        return { A::sfx_tone_unlock,       140, 0,   true };
        case SfxId::Heal:          return { A::sfx_tone_heal,         140, 0,   true };
        case SfxId::Explosion:     return { A::sfx_explosion,         380, 60,  true };
        case SfxId::Stomp:         return { A::sfx_stomp,             380, 80,  true };
        case SfxId::MeteorCrash:   return { A::sfx_meteor_crash,      400, 80,  true };
        case SfxId::GrappleHit:    return { A::sfx_grapple_hit,       360, 60,  true };
        case SfxId::ArrowHit:      return { A::sfx_arrow_hit,         320, 40,  true };
        case SfxId::BowDraw:       return { A::sfx_bow_draw,          340, 60,  true };
        case SfxId::BubblePop:     return { A::sfx_bubble_pop,        340, 45,  true };
        case SfxId::HeavySlam:     return { A::sfx_heavy_slam,        380, 70,  true };
        case SfxId::LaserPowerup:  return { A::sfx_laser_powerup,     300, 180, true };
        case SfxId::Lightning:     return { A::sfx_lightning,         360, 70,  true };
        case SfxId::MagicShoot:    return { A::sfx_magic_shoot,       300, 45,  true };
        case SfxId::MerchantBuy:   return { A::sfx_merchant_buy,      380, 80,  true };
        case SfxId::Necromancy:    return { A::sfx_necromancy,        360, 120, true };
        case SfxId::PuzzleSuccess: return { A::sfx_puzzle_success,    400, 200, true };
        case SfxId::SlimeJump:     return { A::sfx_slime_jump,        280, 110, true };
        case SfxId::SporePoof:     return { A::sfx_spore_poof,        300, 110, true };
        case SfxId::FloorSlam:     return { A::sfx_floor_slam,        360, 70,  true };
        case SfxId::Slash:         return { A::sfx_slash,             320, 45,  true };
        case SfxId::Stab:          return { A::sfx_stab,              320, 45,  true };
        case SfxId::Whip:          return { A::sfx_whip,              340, 60,  true };
        case SfxId::WindGust:      return { A::sfx_wind_gust,         360, 0,   true };
        case SfxId::BossAwaken:    return { A::sfx_boss_awaken,       400, 0,   false };
        case SfxId::BossSpawn:     return { A::sfx_boss_spawn,        420, 0,   false };
        case SfxId::EnemySpawn:    return { A::sfx_tone_enemy_spawn,  195, 0,   true };
        case SfxId::Squeak:        return { A::sfx_tone_squeak,       200, 0,   true };
        case SfxId::BossDead:      return { A::sfx_boss_dead,         450, 0,   false };
        case SfxId::BossLaugh:     return { A::sfx_boss_laugh,        320, 0,   false };
        case SfxId::GrappleReel:   return { A::sfx_grapple_reel,      240, 0,   true };
        case SfxId::Flamethrower:  return { A::sfx_flamethrower,      240, 0,   true };
        case SfxId::LaserLoop:     return { A::sfx_laser_loop,        220, 0,   true };
        case SfxId::RainLoop:      return { A::sfx_rain_loop,         220, 0,   true };
        case SfxId::CicadaLoop:    return { A::sfx_cicada_loop,       110, 0,   true };
        default:                   return { A::sfx_tone_swing,        140, 0,   true };
    }
}

inline int16_t decodeAdpcmNibble(uint8_t nibble, VoiceState& v) {
    int32_t step = IMA_STEP_TABLE[v.stepIndex];
    int32_t diff = step >> 3;
    if (nibble & 4) diff += step;
    if (nibble & 2) diff += (step >> 1);
    if (nibble & 1) diff += (step >> 2);
    int32_t pred = v.predictor + ((nibble & 8) ? -diff : diff);
    if (pred > 32767) pred = 32767;
    else if (pred < -32768) pred = -32768;
    v.predictor = pred;

    int32_t si = v.stepIndex + IMA_INDEX_TABLE[nibble & 0x0F];
    if (si < 0) si = 0;
    else if (si > 88) si = 88;
    v.stepIndex = si;
    return static_cast<int16_t>(pred);
}

int16_t* fillVoiceBuffer(VoiceState& v) {
    int b = v.bufIdx;
    v.bufIdx = b ^ 1;
    int16_t* out = v.bufs[b];
    if (!v.active || v.clipIdx >= static_cast<uint32_t>(Assets::AudioId::COUNT)) {
        std::memset(out, 0, PCM_BUF_SAMPLES * sizeof(int16_t));
        DCFlushRange(out, PCM_BUF_SAMPLES * sizeof(int16_t));
        return out;
    }

    const auto& meta = Assets::AUDIO_CLIPS[v.clipIdx];
    const uint8_t* adpcm = g_audio_adpcm_blob + meta.offset;
    uint32_t total = meta.numSamples;
    uint32_t pos = v.samplePos;

    for (int i = 0; i < PCM_BUF_SAMPLES; ++i) {
        if (pos >= total) {
            if (v.loop) {
                pos = 0;
                v.predictor = 0;
                v.stepIndex = 0;
            } else {
                out[i] = 0;
                v.active = false;
                continue;
            }
        }
        uint8_t byte = adpcm[pos >> 1];
        uint8_t nib = (pos & 1) ? ((byte >> 4) & 0x0F) : (byte & 0x0F);
        out[i] = decodeAdpcmNibble(nib, v);
        ++pos;
    }
    v.samplePos = pos;
    DCFlushRange(out, PCM_BUF_SAMPLES * sizeof(int16_t));
    return out;
}

void voiceCallback(AESNDPB* pb, u32 state, void* arg) {
    VoiceState* v = static_cast<VoiceState*>(arg);
    if (!v || !v->active) {
        AESND_SetVoiceStop(pb, true);
        return;
    }
    if (state == VOICE_STATE_STREAM) {
        int16_t* buf = fillVoiceBuffer(*v);
        AESND_SetVoiceBuffer(pb, buf, PCM_BUF_SAMPLES * sizeof(int16_t));
        if (!v->active && !v->loop) {
            // Buffer still contains trailing samples + zeros; will stop on next stream callback
        }
    }
}

void setChannelVol(int ch, float vol01) {
    VoiceState& v = s_voices[ch];
    if (!v.pb) return;
    if (vol01 < 0.0f) vol01 = 0.0f;
    if (vol01 > 1.0f) vol01 = 1.0f;
    u16 vv = static_cast<u16>(vol01 * 256.0f);
    AESND_SetVoiceVolume(v.pb, vv, vv);
}

void startClipOnChannel(int ch, Assets::AudioId clipId, float vol01, bool loop, uint32_t startSample = 0) {
    VoiceState& v = s_voices[ch];
    if (!v.pb) return;
    AESND_SetVoiceStop(v.pb, true);

    const auto& meta = Assets::AUDIO_CLIPS[static_cast<int>(clipId)];
    v.clipIdx = static_cast<uint32_t>(clipId);
    v.loop = loop;
    v.samplePos = 0;
    v.predictor = 0;
    v.stepIndex = 0;

    // Fast-forward ADPCM state if resuming BGM
    if (startSample > 0 && startSample < meta.numSamples) {
        const uint8_t* adpcm = g_audio_adpcm_blob + meta.offset;
        for (uint32_t p = 0; p < startSample; ++p) {
            uint8_t byte = adpcm[p >> 1];
            uint8_t nib = (p & 1) ? ((byte >> 4) & 0x0F) : (byte & 0x0F);
            (void)decodeAdpcmNibble(nib, v);
        }
        v.samplePos = startSample;
    }

    v.active = true;
    AESND_SetVoiceFormat(v.pb, VOICE_MONO16);
    AESND_SetVoiceFrequency(v.pb, static_cast<f32>(meta.rate));
    AESND_SetVoiceStream(v.pb, true);
    AESND_SetVoiceLoop(v.pb, false);
    setChannelVol(ch, vol01);

    int16_t* b0 = fillVoiceBuffer(v);
    AESND_SetVoiceBuffer(v.pb, b0, PCM_BUF_SAMPLES * sizeof(int16_t));
    AESND_SetVoiceStop(v.pb, false);
}

void stopChannel(int ch) {
    VoiceState& v = s_voices[ch];
    v.active = false;
    v.loop = false;
    if (v.pb) AESND_SetVoiceStop(v.pb, true);
}

float effectiveVol(const SfxMeta& m) {
    const auto& s = g_save.settings();
    if (s.muted) return 0.0f;
    float v = static_cast<float>(m.vol) / 1000.0f;
    if (m.sfxScaled) v *= static_cast<float>(s.sfxVolume) / 100.0f;
    return std::min(1.0f, v);
}

float rainVol() {
    const auto& s = g_save.settings();
    if (s.muted) return 0.0f;
    return (0.22f * static_cast<float>(s.sfxVolume) / 100.0f) *
           (static_cast<float>(s_rainFadeMs) / static_cast<float>(RAIN_FADE_TOTAL_MS));
}

float bgmVol() {
    const auto& s = g_save.settings();
    if (s.muted) return 0.0f;
    return 0.175f * (static_cast<float>(s.musicVolume) / 100.0f);
}

Assets::AudioId trackClip(MusicTrack t) {
    switch (t) {
        case MusicTrack::Menu:     return Assets::AudioId::bgm_menu;
        case MusicTrack::Normal:   return Assets::AudioId::bgm_normal;
        case MusicTrack::Boss:     return Assets::AudioId::bgm_boss;
        case MusicTrack::DarkCave: return Assets::AudioId::bgm_darkcave;
        case MusicTrack::NyarBoss: return Assets::AudioId::bgm_nyar_boss;
        case MusicTrack::Credits:  return Assets::AudioId::bgm_credits;
        default:                   return Assets::AudioId::bgm_menu;
    }
}

} // namespace

void AudioSystem::init() {
    AESND_Init();
    AESND_Pause(false);
    for (int i = 0; i < VOICE_COUNT; ++i) {
        s_voices[i].bufs[0] = static_cast<int16_t*>(memalign(32, PCM_BUF_SAMPLES * sizeof(int16_t)));
        s_voices[i].bufs[1] = static_cast<int16_t*>(memalign(32, PCM_BUF_SAMPLES * sizeof(int16_t)));
        std::memset(s_voices[i].bufs[0], 0, PCM_BUF_SAMPLES * sizeof(int16_t));
        std::memset(s_voices[i].bufs[1], 0, PCM_BUF_SAMPLES * sizeof(int16_t));
        DCFlushRange(s_voices[i].bufs[0], PCM_BUF_SAMPLES * sizeof(int16_t));
        DCFlushRange(s_voices[i].bufs[1], PCM_BUF_SAMPLES * sizeof(int16_t));
        s_voices[i].pb = AESND_AllocateVoiceWithArg(voiceCallback, &s_voices[i]);
    }
    ready_ = true;
    applySettings();
}

void AudioSystem::shutdown() {
    if (!ready_) return;
    ready_ = false;
    for (int i = 0; i < VOICE_COUNT; ++i) {
        stopChannel(i);
        if (s_voices[i].pb) {
            AESND_FreeVoice(s_voices[i].pb);
            s_voices[i].pb = nullptr;
        }
        std::free(s_voices[i].bufs[0]);
        std::free(s_voices[i].bufs[1]);
        s_voices[i].bufs[0] = s_voices[i].bufs[1] = nullptr;
    }
    AESND_Pause(true);
}

void AudioSystem::applySettings() {
    if (!ready_) return;
    if (s_voices[CH_BGM].active) setChannelVol(CH_BGM, bgmVol());
    if (s_voices[CH_FLAME].active) setChannelVol(CH_FLAME, effectiveVol(sfxMeta(SfxId::Flamethrower)));
    if (s_voices[CH_LASER].active) setChannelVol(CH_LASER, effectiveVol(sfxMeta(SfxId::LaserLoop)));
    if (s_voices[CH_GRAPPLE].active) setChannelVol(CH_GRAPPLE, effectiveVol(sfxMeta(SfxId::GrappleReel)));
    if (s_voices[CH_CICADA].active) setChannelVol(CH_CICADA, effectiveVol(sfxMeta(SfxId::CicadaLoop)));
    if (s_voices[CH_LAUGH].active) setChannelVol(CH_LAUGH, effectiveVol(sfxMeta(SfxId::BossLaugh)));
    if (s_voices[CH_RAIN].active) setChannelVol(CH_RAIN, rainVol());
}

void AudioSystem::setMusicTrack(MusicTrack track) {
    if (track == currentTrack_) return;
    if (currentTrack_ != MusicTrack::None && s_voices[CH_BGM].active) {
        s_trackSamplePos[static_cast<int>(currentTrack_)] = s_voices[CH_BGM].samplePos;
    }
    MusicTrack prev = currentTrack_;
    currentTrack_ = track;
    if (prev == MusicTrack::NyarBoss) stopBossLaughLoop();
    if (!ready_) return;

    if (track == MusicTrack::None) {
        stopChannel(CH_BGM);
        return;
    }
    bool restart = (track == MusicTrack::Boss || track == MusicTrack::NyarBoss || track == MusicTrack::Credits);
    uint32_t startPos = restart ? 0u : s_trackSamplePos[static_cast<int>(track)];
    startClipOnChannel(CH_BGM, trackClip(track), bgmVol(), true, startPos);
}

void AudioSystem::update(float deltaMs) {
    s_elapsedMs += static_cast<uint32_t>(std::max(1.0f, deltaMs));
    if (!ready_) return;

    // Rain fade 800ms
    int dMs = static_cast<int>(deltaMs);
    if (s_rainActive && s_rainFadeMs < RAIN_FADE_TOTAL_MS) {
        s_rainFadeMs = std::min(RAIN_FADE_TOTAL_MS, s_rainFadeMs + dMs);
    } else if (!s_rainActive && s_rainFadeMs > 0) {
        s_rainFadeMs = std::max(0, s_rainFadeMs - dMs);
    }
    if (s_rainActive || s_rainFadeMs > 0) {
        float v = rainVol();
        if (s_voices[CH_RAIN].active && s_rainVoiceAcid != s_rainAcid) stopChannel(CH_RAIN);
        if (!s_voices[CH_RAIN].active) {
            s_rainVoiceAcid = s_rainAcid;
            startClipOnChannel(CH_RAIN, s_rainAcid ? Assets::AudioId::sfx_acid_rain_loop : Assets::AudioId::sfx_rain_loop, v, true);
        } else {
            setChannelVol(CH_RAIN, v);
        }
    } else if (s_voices[CH_RAIN].active) {
        stopChannel(CH_RAIN);
    }

    // Boss evil laugh replays 1s after finishing
    if (s_laughActive && !s_voices[CH_LAUGH].active) {
        s_laughWaitMs += dMs;
        if (s_laughWaitMs >= 1000) {
            s_laughWaitMs = 0;
            SfxMeta m = sfxMeta(SfxId::BossLaugh);
            startClipOnChannel(CH_LAUGH, m.clip, effectiveVol(m), false);
        }
    }
}

void AudioSystem::playSfx(SfxId sfx) {
    if (!ready_ || g_save.settings().muted) return;
    if (sfx == SfxId::GrappleReel || sfx == SfxId::Flamethrower || sfx == SfxId::LaserLoop ||
        sfx == SfxId::RainLoop || sfx == SfxId::CicadaLoop || sfx == SfxId::BossLaugh) {
        return;
    }
    SfxMeta m = sfxMeta(sfx);
    if (m.sfxScaled && g_save.settings().sfxVolume == 0) return;

    int idx = static_cast<int>(sfx);
    if (m.debounceMs > 0) {
        if (s_lastSfxMs[idx] != 0 && (s_elapsedMs - s_lastSfxMs[idx]) < m.debounceMs) return;
        s_lastSfxMs[idx] = s_elapsedMs;
    }
    int ch = s_nextOneShot;
    s_nextOneShot = (ch + 1 >= VOICE_COUNT) ? CH_FIRST_ONESHOT : (ch + 1);
    startClipOnChannel(ch, m.clip, effectiveVol(m), false);
}

static void toggleSimpleLoop(int ch, SfxId sfx, bool& flag, bool active, bool ready) {
    if (!ready || flag == active) return;
    flag = active;
    if (active) {
        SfxMeta m = sfxMeta(sfx);
        startClipOnChannel(ch, m.clip, effectiveVol(m), true);
    } else {
        stopChannel(ch);
    }
}

void AudioSystem::setRainActive(bool active, bool acid) { if (!ready_) return; s_rainActive = active; if (active) s_rainAcid = acid; }
void AudioSystem::setCicadaActive(bool active) { toggleSimpleLoop(CH_CICADA, SfxId::CicadaLoop, s_cicadaActive, active, ready_); }
void AudioSystem::setFlamethrowerActive(bool active) { toggleSimpleLoop(CH_FLAME, SfxId::Flamethrower, s_flameActive, active, ready_); }
void AudioSystem::setLaserActive(bool active) { toggleSimpleLoop(CH_LASER, SfxId::LaserLoop, s_laserActive, active, ready_); }
void AudioSystem::setGrappleReelActive(bool active) { toggleSimpleLoop(CH_GRAPPLE, SfxId::GrappleReel, s_grappleActive, active, ready_); }

void AudioSystem::stopAllGameplayLoops() {
    setRainActive(false);
    setCicadaActive(false);
    setFlamethrowerActive(false);
    setLaserActive(false);
    setGrappleReelActive(false);
}

void AudioSystem::startBossLaughLoop() {
    if (!ready_ || s_laughActive) return;
    s_laughActive = true;
    s_laughWaitMs = 0;
    SfxMeta m = sfxMeta(SfxId::BossLaugh);
    startClipOnChannel(CH_LAUGH, m.clip, effectiveVol(m), false);
}

void AudioSystem::stopBossLaughLoop() {
    s_laughActive = false;
    s_laughWaitMs = 0;
    stopChannel(CH_LAUGH);
}
