#include "bgm_player.h"
#include "switch_overlay.h"
#include <SDL2/SDL.h>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <mutex>
#include <vector>
#include <algorithm>

#define DR_MP3_IMPLEMENTATION
#include "dr_mp3.h"

#define STB_VORBIS_NO_PUSHDATA_API
#include "stb_vorbis.c"

extern void dbme_log(const char* fmt, ...);

namespace {
std::mutex g_bgm_mtx;
enum class BgmKind { None, Ogg, Mp3 };
BgmKind g_kind = BgmKind::None;
stb_vorbis* g_ogg = nullptr;
drmp3 g_mp3;
bool g_mp3_open = false;
int g_src_rate = 44100;
int g_src_ch = 2;
std::vector<uint8_t> g_file_buf; // Keep entire BGM file in RAM -> ZERO SD card stutter!
std::vector<int16_t> g_tmp_pcm;
}

BGMPlayer& BGMPlayer::instance() {
    static BGMPlayer inst;
    return inst;
}

BGMPlayer::~BGMPlayer() {
    stop();
}

void BGMPlayer::stop() {
    std::lock_guard<std::mutex> lk(g_bgm_mtx);
    if (g_ogg) { stb_vorbis_close(g_ogg); g_ogg = nullptr; }
    if (g_mp3_open) { drmp3_uninit(&g_mp3); g_mp3_open = false; }
    g_kind = BgmKind::None;
    g_file_buf.clear();
    current_path_.clear();
}

void BGMPlayer::set_paused(bool p) {
    std::lock_guard<std::mutex> lk(g_bgm_mtx);
    paused_ = p;
}

void BGMPlayer::set_volume(int vol) {
    if (vol < 0) vol = 0;
    if (vol > 100) vol = 100;
    volume_ = vol;
}

bool BGMPlayer::play(const std::string& path, bool loop) {
    std::string low = path;
    for (char& c : low) if (c >= 'A' && c <= 'Z') c += 32;

    // Read file into memory OUTSIDE the audio lock so audio thread never stalls!
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) return false;
    std::fseek(fp, 0, SEEK_END);
    long fsz = std::ftell(fp);
    std::fseek(fp, 0, SEEK_SET);
    if (fsz <= 0 || fsz > 64 * 1024 * 1024) { std::fclose(fp); return false; }
    std::vector<uint8_t> buf((size_t)fsz);
    size_t rd = std::fread(buf.data(), 1, (size_t)fsz, fp);
    std::fclose(fp);
    if (rd != (size_t)fsz) return false;

    bool is_ogg = (low.size() >= 4 && low.substr(low.size() - 4) == ".ogg");
    bool is_mp3 = (low.size() >= 4 && low.substr(low.size() - 4) == ".mp3");

    std::lock_guard<std::mutex> lk(g_bgm_mtx);
    if (g_ogg) { stb_vorbis_close(g_ogg); g_ogg = nullptr; }
    if (g_mp3_open) { drmp3_uninit(&g_mp3); g_mp3_open = false; }
    g_kind = BgmKind::None;
    g_file_buf = std::move(buf);
    loop_ = loop;
    current_path_ = path;

    if (is_ogg) {
        int err = 0;
        g_ogg = stb_vorbis_open_memory(g_file_buf.data(), (int)g_file_buf.size(), &err, nullptr);
        if (!g_ogg) { g_file_buf.clear(); return false; }
        stb_vorbis_info info = stb_vorbis_get_info(g_ogg);
        g_src_rate = info.sample_rate > 0 ? info.sample_rate : 44100;
        g_src_ch = info.channels > 0 ? info.channels : 2;
        g_kind = BgmKind::Ogg;
        dbme_log("[DBME2008-NX BGM] Playing OGG: %s (%dHz %dch)\n", path.c_str(), g_src_rate, g_src_ch);
        return true;
    } else if (is_mp3) {
        if (!drmp3_init_memory(&g_mp3, g_file_buf.data(), g_file_buf.size(), nullptr)) {
            g_file_buf.clear();
            return false;
        }
        g_mp3_open = true;
        g_src_rate = g_mp3.sampleRate > 0 ? (int)g_mp3.sampleRate : 44100;
        g_src_ch = g_mp3.channels > 0 ? (int)g_mp3.channels : 2;
        g_kind = BgmKind::Mp3;
        dbme_log("[DBME2008-NX BGM] Playing MP3: %s (%dHz %dch)\n", path.c_str(), g_src_rate, g_src_ch);
        return true;
    }
    g_file_buf.clear();
    return false;
}

void BGMPlayer::mix(int16_t* dst, int frames) {
    std::lock_guard<std::mutex> lk(g_bgm_mtx);
    if (paused_ || g_kind == BgmKind::None || volume_ <= 0) return;

    int src_frames = (int)((int64_t)frames * g_src_rate / 44100);
    if (src_frames < 1) src_frames = 1;
    if ((int)g_tmp_pcm.size() < src_frames * 2 + 16) g_tmp_pcm.resize(src_frames * 2 + 16);

    int got = 0;
    if (g_kind == BgmKind::Ogg && g_ogg) {
        got = stb_vorbis_get_samples_short_interleaved(g_ogg, 2, g_tmp_pcm.data(), src_frames * 2);
        if (got < src_frames && loop_) {
            stb_vorbis_seek_start(g_ogg);
            int got2 = stb_vorbis_get_samples_short_interleaved(g_ogg, 2, g_tmp_pcm.data() + got * 2, (src_frames - got) * 2);
            got += got2;
        }
    } else if (g_kind == BgmKind::Mp3 && g_mp3_open) {
        if (g_src_ch == 2) {
            got = (int)drmp3_read_pcm_frames_s16(&g_mp3, (drmp3_uint64)src_frames, g_tmp_pcm.data());
            if (got < src_frames && loop_) {
                drmp3_seek_to_pcm_frame(&g_mp3, 0);
                got += (int)drmp3_read_pcm_frames_s16(&g_mp3, (drmp3_uint64)(src_frames - got), g_tmp_pcm.data() + got * 2);
            }
        } else {
            std::vector<int16_t> mono(src_frames);
            got = (int)drmp3_read_pcm_frames_s16(&g_mp3, (drmp3_uint64)src_frames, mono.data());
            if (got < src_frames && loop_) {
                drmp3_seek_to_pcm_frame(&g_mp3, 0);
                got += (int)drmp3_read_pcm_frames_s16(&g_mp3, (drmp3_uint64)(src_frames - got), mono.data() + got);
            }
            for (int i = 0; i < got; i++) { g_tmp_pcm[i*2] = mono[i]; g_tmp_pcm[i*2+1] = mono[i]; }
        }
    }

    if (got <= 0) return;
    float gain = (float)volume_ / 100.0f * 0.40f;
    for (int i = 0; i < frames; i++) {
        int si = (int)((int64_t)i * got / frames);
        if (si >= got) si = got - 1;
        int32_t l = (int32_t)dst[i*2]     + (int32_t)(g_tmp_pcm[si*2]     * gain);
        int32_t r = (int32_t)dst[i*2 + 1] + (int32_t)(g_tmp_pcm[si*2 + 1] * gain);
        if (l > 32767) l = 32767; else if (l < -32768) l = -32768;
        if (r > 32767) r = 32767; else if (r < -32768) r = -32768;
        dst[i*2]     = (int16_t)l;
        dst[i*2 + 1] = (int16_t)r;
    }
}
