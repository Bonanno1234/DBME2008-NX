#include "hle_runtime.h"
#include "iat_table.h"
#include "bgm_player.h"
#include "switch_overlay.h"
#include <SDL2/SDL.h>
#include <zlib.h>
#include <cstdio>
#include <cstdlib>
#include <cstdarg>
#include <cstring>
#include <cmath>
#include <ctime>
#include <string>
#include <vector>
#include <unordered_map>
#include <map>
#include <mutex>
#include <algorithm>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef __SWITCH__
#include <switch.h>
#endif

// ========================== Logging ==========================
static FILE* g_log_fp = nullptr;
static std::string g_base_dir = ".";

void dbme_log(const char* fmt, ...) {
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    std::fputs(buf, stderr);
    std::fflush(stderr);
    if (g_log_fp) {
        std::fputs(buf, g_log_fp);
        std::fflush(g_log_fp);
    }
}

// ========================== Case-Insensitive VFS + O(1) Cache ==========================
static std::unordered_map<std::string, std::string> g_path_cache;
static std::unordered_map<std::string, std::unordered_map<std::string, std::string>> g_dir_cache;

static std::string to_lower_str(const std::string& s) {
    std::string r = s;
    for (char& c : r) if (c >= 'A' && c <= 'Z') c += 32;
    return r;
}

static std::string resolve_path(const std::string& raw, bool for_write = false) {
    if (raw.empty()) return "";
    std::string key = to_lower_str(raw);
    for (char& c : key) if (c == '\\') c = '/';
    if (!for_write) {
        auto it = g_path_cache.find(key);
        if (it != g_path_cache.end()) return it->second;
    }

    // Strip leading ./ or drive letter
    std::string rel = raw;
    for (char& c : rel) if (c == '\\') c = '/';
    if (rel.size() >= 2 && rel[1] == ':') rel = rel.substr(2);
    while (!rel.empty() && rel[0] == '/') rel.erase(rel.begin());
    while (rel.size() >= 2 && rel[0] == '.' && rel[1] == '/') rel.erase(0, 2);

    // Split into components and resolve case-insensitively from g_base_dir
    std::string cur = g_base_dir;
    size_t pos = 0;
    while (pos < rel.size()) {
        size_t sl = rel.find('/', pos);
        std::string comp = (sl == std::string::npos) ? rel.substr(pos) : rel.substr(pos, sl - pos);
        pos = (sl == std::string::npos) ? rel.size() : sl + 1;
        if (comp.empty() || comp == ".") continue;
        if (comp == "..") {
            size_t last = cur.find_last_of('/');
            if (last != std::string::npos && last > g_base_dir.size()) cur.resize(last);
            continue;
        }
        auto& dmap = g_dir_cache[cur];
        if (dmap.empty()) {
            DIR* d = opendir(cur.c_str());
            if (d) {
                while (struct dirent* ent = readdir(d)) {
                    if (ent->d_name[0] == '.' && (ent->d_name[1] == '\0' || (ent->d_name[1] == '.' && ent->d_name[2] == '\0'))) continue;
                    dmap[to_lower_str(ent->d_name)] = ent->d_name;
                }
                closedir(d);
            }
        }
        std::string lc = to_lower_str(comp);
        auto dit = dmap.find(lc);
        if (dit != dmap.end()) {
            cur += "/" + dit->second;
        } else {
            cur += "/" + comp;
            if (for_write && pos == rel.size()) {
                dmap[lc] = comp;
            }
        }
    }
    if (!for_write) g_path_cache[key] = cur;
    return cur;
}

// ========================== Guest Memory Allocator (Coalescing Best-Fit Free-List) ==========================
static CPU* g_cpu = nullptr;
static uint32_t g_heap_base = 0x02000000u;
static uint32_t g_heap_ptr  = 0x02000000u;
static uint32_t g_heap_end  = 0;

static constexpr uint32_t kAllocMagic = 0x44424D45u;
static std::map<uint32_t, uint32_t> g_free_by_addr;
static std::multimap<uint32_t, uint32_t> g_free_by_size;
static std::map<uint32_t, std::pair<uint32_t, uint32_t>> g_valloc_regions;

static void free_list_remove(uint32_t addr, uint32_t sz) {
    g_free_by_addr.erase(addr);
    auto range = g_free_by_size.equal_range(sz);
    for (auto it = range.first; it != range.second; ++it) {
        if (it->second == addr) { g_free_by_size.erase(it); break; }
    }
}

static void free_list_insert(uint32_t addr, uint32_t sz) {
    g_free_by_addr[addr] = sz;
    g_free_by_size.emplace(sz, addr);
}

static uint32_t guest_alloc(uint32_t sz, bool zero = false) {
    if (sz > 0x3F000000u) return 0;
    if (sz == 0) sz = 16;
    constexpr uint32_t kTailGuard = 32u; // protect next block header from PCX RLE slight overrun
    uint32_t payload = ((sz + 15u) & ~15u) + kTailGuard;
    uint32_t need = payload + 16u;

    auto sit = g_free_by_size.lower_bound(need);
    if (sit != g_free_by_size.end()) {
        uint32_t fsz = sit->first;
        uint32_t addr = sit->second;
        g_free_by_size.erase(sit);
        g_free_by_addr.erase(addr);
        uint32_t used_sz = fsz;
        if (fsz >= need + 32u) {
            used_sz = need;
            free_list_insert(addr + need, fsz - need);
        }
        uint32_t ptr = addr + 16u;
        g_cpu->w32(ptr - 8, used_sz);
        g_cpu->w32(ptr - 4, kAllocMagic);
        uint32_t pay = (used_sz > 16u) ? (used_sz - 16u) : 0u;
        if (pay && ptr + pay <= g_cpu->mem_size) std::memset(g_cpu->mem + ptr, 0, pay);
        return ptr;
    }

    uint32_t addr = (g_heap_ptr + 15u) & ~15u;
    if (addr + need > g_heap_end) {
        dbme_log("[DBME2008-NX] OOM guest_alloc(%u) heap_ptr=0x%08X end=0x%08X free_blocks=%zu\n",
                 sz, g_heap_ptr, g_heap_end, g_free_by_addr.size());
        return 0;
    }
    g_heap_ptr = addr + need;
    uint32_t ptr = addr + 16u;
    g_cpu->w32(ptr - 8, need);
    g_cpu->w32(ptr - 4, kAllocMagic);
    if (payload && ptr + payload <= g_cpu->mem_size) std::memset(g_cpu->mem + ptr, 0, payload);
    return ptr;
}

static void guest_free(uint32_t ptr) {
    if (!ptr || ptr < g_heap_base + 16u || ptr >= g_heap_end) return;
    if (g_cpu->r32(ptr - 4) != kAllocMagic) return;
    uint32_t sz = g_cpu->r32(ptr - 8);
    if (sz < 16u) return;
    g_cpu->w32(ptr - 4, 0xDEADFEEDu);
    uint32_t addr = ptr - 16u;

    auto it = g_free_by_addr.lower_bound(addr);
    if (it != g_free_by_addr.end() && it->first == addr + sz) {
        uint32_t raddr = it->first, rsz = it->second;
        free_list_remove(raddr, rsz);
        sz += rsz;
        it = g_free_by_addr.lower_bound(addr);
    }
    if (it != g_free_by_addr.begin()) {
        auto prev = std::prev(it);
        if (prev->first + prev->second == addr) {
            uint32_t laddr = prev->first, lsz = prev->second;
            free_list_remove(laddr, lsz);
            addr = laddr;
            sz += lsz;
        }
    }
    if (addr + sz == g_heap_ptr) {
        g_heap_ptr = addr;
    } else {
        free_list_insert(addr, sz);
    }
}

static uint32_t guest_realloc(uint32_t ptr, uint32_t new_sz, bool zero = false) {
    if (!ptr) return guest_alloc(new_sz, zero);
    if (new_sz > 0x3F000000u) return 0;
    uint32_t old_payload = 0;
    if (ptr >= g_heap_base + 16u && ptr < g_heap_end && g_cpu->r32(ptr - 4) == kAllocMagic) {
        constexpr uint32_t kTailGuard = 32u;
        uint32_t old_total = g_cpu->r32(ptr - 8);
        old_payload = (old_total > 16u + kTailGuard) ? (old_total - 16u - kTailGuard) : 0u;
        if (new_sz <= old_payload) return ptr;

        // Try in-place expansion at top of heap or into adjacent free block
        uint32_t new_payload = ((new_sz + 15u) & ~15u) + kTailGuard;
        uint32_t new_total = new_payload + 16u;
        uint32_t addr = ptr - 16u;
        if (addr + old_total == g_heap_ptr && addr + new_total <= g_heap_end) {
            g_heap_ptr = addr + new_total;
            g_cpu->w32(ptr - 8, new_total);
            if (new_payload > old_payload) {
                std::memset(g_cpu->mem + ptr + old_payload, 0, new_payload - old_payload);
            }
            return ptr;
        }
        auto it = g_free_by_addr.find(addr + old_total);
        if (it != g_free_by_addr.end() && old_total + it->second >= new_total) {
            uint32_t raddr = it->first, rsz = it->second;
            free_list_remove(raddr, rsz);
            uint32_t comb = old_total + rsz;
            uint32_t used_sz = comb;
            if (comb >= new_total + 32u) {
                used_sz = new_total;
                free_list_insert(addr + new_total, comb - new_total);
            }
            g_cpu->w32(ptr - 8, used_sz);
            uint32_t pay = (used_sz > 16u) ? (used_sz - 16u) : 0u;
            if (pay > old_payload) {
                std::memset(g_cpu->mem + ptr + old_payload, 0, pay - old_payload);
            }
            return ptr;
        }
    }
    uint32_t np = guest_alloc(new_sz, zero);
    if (!np) return 0; // Per Win32 HeapReAlloc/C realloc: keep original block valid on OOM!
    if (old_payload) {
        uint32_t cp = std::min(old_payload, new_sz);
        std::memcpy(g_cpu->mem + np, g_cpu->mem + ptr, cp);
    }
    guest_free(ptr);
    return np;
}

static std::string read_guest_str(uint32_t va, size_t max_len = 1024) {
    if (!va || va >= g_cpu->mem_size) return "";
    size_t avail = std::min(max_len, (size_t)(g_cpu->mem_size - va));
    const char* p = (const char*)(g_cpu->mem + va);
    size_t n = 0;
    while (n < avail && p[n] != '\0') n++;
    return std::string(p, n);
}

static void write_guest_str(uint32_t va, const std::string& s, size_t max_len) {
    if (!va || va >= g_cpu->mem_size || max_len == 0) return;
    size_t n = std::min(s.size(), max_len - 1);
    if (va + n + 1 > g_cpu->mem_size) return;
    std::memcpy(g_cpu->mem + va, s.data(), n);
    g_cpu->mem[va + n] = '\0';
}

// ========================== RAM-Slurped File Handles (Fast Switch SD I/O!) ==========================
struct FileHandle {
    FILE* fp = nullptr;
    std::vector<uint8_t> mem_buf; // Non-empty for read-only slurped files (0 fseek SD syscalls!)
    size_t mem_pos = 0;
    bool is_mem = false;
    bool writable = false;
    std::string path;
};

static std::unordered_map<uint32_t, FileHandle> g_files;
static uint32_t g_next_handle = 0x1000u;

static uint32_t open_host_file(const std::string& raw_path, bool want_write, uint32_t disp) {
    std::string low = to_lower_str(raw_path);
    // Fast boot intro skip (keeps data/intro.sff intact on SD, toggleable in + menu!)
    if (!want_write && g_overlay.skip_intro && (low.find("data/title.def") != std::string::npos || low == "title.def" || low.find("data/intro.def") != std::string::npos)) {
        static const char kEmptyIntro[] = "[SceneDef]\nspr =\nstartscene = 0\n[Scene 0]\nend.time = 1\n";
        FileHandle fh;
        fh.path = raw_path;
        fh.is_mem = true;
        fh.mem_pos = 0;
        fh.mem_buf.assign(kEmptyIntro, kEmptyIntro + sizeof(kEmptyIntro) - 1);
        uint32_t h = g_next_handle++;
        g_files[h] = std::move(fh);
        return h;
    }

    std::string real = resolve_path(raw_path, want_write);
    g_overlay.notify_char_loaded(real);

    FileHandle fh;
    fh.path = real;
    fh.writable = want_write;

    if (!want_write) {
        FILE* fp = std::fopen(real.c_str(), "rb");
        if (!fp) return 0xFFFFFFFFu;
        std::fseek(fp, 0, SEEK_END);
        long sz = std::ftell(fp);
        std::fseek(fp, 0, SEEK_SET);
        // Slurp any read-only file <= 16 MB into RAM in ONE single fread -> 0 SD fseek thrashing!
        if (sz >= 0 && sz <= 64 * 1024 * 1024) {
            fh.mem_buf.resize((size_t)sz);
            if (sz > 0) {
                size_t rd = std::fread(fh.mem_buf.data(), 1, (size_t)sz, fp);
                fh.mem_buf.resize(rd);
            }
            std::fclose(fp);
            fh.is_mem = true;
            fh.mem_pos = 0;
        } else {
            std::setvbuf(fp, nullptr, _IOFBF, 256 * 1024);
            fh.fp = fp;
            fh.is_mem = false;
        }
    } else {
        dbme_log("[DBME2008-NX FILE WRITE] %s (disp=%u)\n", real.c_str(), disp);
        const char* mode = "r+b";
        if (disp == 2 /*CREATE_ALWAYS*/ || disp == 1 /*CREATE_NEW*/ || disp == 5 /*TRUNCATE_EXISTING*/) mode = "w+b";
        else if (disp == 4 /*OPEN_ALWAYS*/) {
            FILE* t = std::fopen(real.c_str(), "rb");
            if (t) { std::fclose(t); mode = "r+b"; } else mode = "w+b";
        }
        FILE* fp = std::fopen(real.c_str(), mode);
        if (!fp && std::strcmp(mode, "r+b") == 0) fp = std::fopen(real.c_str(), "w+b");
        if (!fp) return 0xFFFFFFFFu;
        fh.fp = fp;
        fh.is_mem = false;
    }

    uint32_t h = g_next_handle++;
    g_files[h] = std::move(fh);
    return h;
}

// ========================== SDL2 Video, Audio, Input & Allegro 4.0 ==========================
static SDL_Window* g_win = nullptr;
static SDL_Renderer* g_ren = nullptr;
static SDL_Texture* g_tex = nullptr;
static SDL_AudioDeviceID g_aud = 0;
static std::vector<SDL_GameController*> g_pads;
static uint32_t g_rgb565_lut[65536];
static std::vector<uint32_t> g_argb_fb;

static uint32_t g_alleg_key_va = 0;         // 128 bytes: key[scancode]
static uint32_t g_alleg_joy_va = 0;         // JOYSTICK_INFO array
static uint32_t g_alleg_num_joy_va = 0;
static uint32_t g_alleg_screen_ptr_va = 0;  // BITMAP** screen
static uint32_t g_alleg_gfx_caps_va = 0;
static uint32_t g_alleg_kbd_cb_va = 0;      // void (*keyboard_lowlevel_callback)(int)
static uint32_t g_alleg_sys_drv_va = 0;
static uint32_t g_alleg_digi_drv_va = 0;
static uint32_t g_alleg_led_flag_va = 0;
static uint32_t g_alleg_r16_va = 0, g_alleg_g16_va = 0, g_alleg_b16_va = 0;
static uint32_t g_alleg_r24_va = 0, g_alleg_g24_va = 0, g_alleg_b24_va = 0;
static uint32_t g_alleg_vtable_va = 0;
static uint32_t g_screen_bmp_va = 0;
static int g_screen_w = 320, g_screen_h = 240, g_color_depth = 16;

// Thunk table (0x7F000000 + idx*4)
static std::unordered_map<uint32_t, std::string> g_thunk_names;
static uint32_t g_next_thunk = 0x7F000100u;

static uint32_t reg_thunk(const std::string& name) {
    uint32_t va = g_next_thunk;
    g_next_thunk += 4;
    g_thunk_names[va] = name;
    return va;
}

// Timers
struct AllegTimer {
    uint32_t proc_va = 0;
    double interval_ms = 16.666;
    double accum_ms = 0.0;
};
static std::vector<AllegTimer> g_timers;
static uint64_t g_last_pump_us = 0;
static uint32_t g_last_present_ms = 0;

// SFX voices
struct Voice {
    bool allocated = false;
    bool playing = false;
    bool loop = false;
    uint32_t sample_va = 0;
    uint32_t data_va = 0;
    uint32_t len = 0;
    int bits = 8;
    int stereo = 0;
    int freq = 22050;
    int vol = 255;
    int pan = 128;
    double pos = 0.0;
};
static Voice g_voices[64];
static std::mutex g_sfx_mtx;
static uint32_t g_aud_cb_cnt = 0;
static int g_digi_vol = 200; // Allegro master digital SFX volume (0..255)

static inline float read_voice_sample(const Voice& vc, uint32_t idx, int ch) {
    if (vc.bits == 8) {
        uint32_t off = vc.stereo ? (idx * 2u + (uint32_t)ch) : idx;
        return ((float)g_cpu->r8(vc.data_va + off) - 128.0f) * (1.0f / 128.0f);
    } else {
        uint32_t off = vc.stereo ? (idx * 4u + (uint32_t)ch * 2u) : (idx * 2u);
        return ((float)g_cpu->r16(vc.data_va + off) - 32768.0f) * (1.0f / 32768.0f);
    }
}

static inline int16_t soft_limit_s16(float x) {
    // Transparent linear up to 0.80, smooth hyperbolic soft-clipping above so stacked supers never buzz
    float ax = std::fabs(x);
    if (ax > 0.80f) {
        float sign = (x < 0.0f) ? -1.0f : 1.0f;
        x = sign * (0.80f + 0.18f * std::tanh((ax - 0.80f) / 0.36f));
    }
    int32_t v = (int32_t)(x * 32767.0f);
    if (v > 32767) v = 32767; else if (v < -32768) v = -32768;
    return (int16_t)v;
}

static void sdl_audio_cb(void*, Uint8* stream, int len) {
    g_aud_cb_cnt++;
    int frames = len / 4; // S16 stereo
    int16_t* out = (int16_t*)stream;
    std::memset(out, 0, (size_t)len);

    // 1. Mix BGM into temp S16 out buffer
    BGMPlayer::instance().mix(out, frames);

    // Convert BGM to float headroom buffer (zero per-voice hard clipping)
    static std::vector<float> mix_l, mix_r;
    if ((int)mix_l.size() < frames) { mix_l.resize((size_t)frames); mix_r.resize((size_t)frames); }
    for (int i = 0; i < frames; i++) {
        mix_l[i] = (float)out[i * 2]     * (1.0f / 32768.0f);
        mix_r[i] = (float)out[i * 2 + 1] * (1.0f / 32768.0f);
    }

    // 2. Mix Allegro SFX voices in float with clamped volume + linear interpolation
    float master_sfx = (float)std::clamp(g_digi_vol, 0, 255) / 255.0f;
    // Keep SFX audible even if mugen.cfg sets a low WavVolume, while capping headroom cleanly
    float sfx_scale = (0.50f + 0.50f * master_sfx) * 1.45f * ((float)g_overlay.sfx_volume / 100.0f);
    {
        std::lock_guard<std::mutex> lk(g_sfx_mtx);
        for (int v = 0; v < 64; v++) {
            Voice& vc = g_voices[v];
            if (!vc.playing || !vc.data_va || vc.len == 0) continue;
            int f = vc.freq > 0 ? vc.freq : 22050;
            double step = (double)f / 44100.0;
            int cv = std::clamp(vc.vol, 0, 255);
            int cp = std::clamp(vc.pan, 0, 255);
            float gain = ((float)cv / 255.0f) * sfx_scale;
            float lg = gain * (cp <= 128 ? 1.0f : (255.0f - (float)cp) / 127.0f);
            float rg = gain * (cp >= 128 ? 1.0f : (float)cp / 128.0f);

            for (int i = 0; i < frames; i++) {
                uint32_t idx = (uint32_t)vc.pos;
                if (idx >= vc.len) {
                    if (vc.loop) { vc.pos = std::fmod(vc.pos, (double)vc.len); idx = (uint32_t)vc.pos; }
                    else { vc.playing = false; break; }
                }
                uint32_t idx1 = idx + 1u;
                if (idx1 >= vc.len) idx1 = vc.loop ? 0u : (vc.len - 1u);
                float frac = (float)(vc.pos - (double)idx);

                float sl = read_voice_sample(vc, idx, 0);
                float sl1 = read_voice_sample(vc, idx1, 0);
                float fl = sl + (sl1 - sl) * frac;
                float fr = fl;
                if (vc.stereo) {
                    float sr = read_voice_sample(vc, idx, 1);
                    float sr1 = read_voice_sample(vc, idx1, 1);
                    fr = sr + (sr1 - sr) * frac;
                }
                mix_l[i] += fl * lg;
                mix_r[i] += fr * rg;
                vc.pos += step;
            }
        }
    }

    // 3. Final soft-limited float -> S16 conversion
    for (int i = 0; i < frames; i++) {
        out[i * 2]     = soft_limit_s16(mix_l[i]);
        out[i * 2 + 1] = soft_limit_s16(mix_r[i]);
    }
}

// Helper: Invoke guest callback safely preserving CPU flags + FPU state!
static void call_guest_isr_1arg(uint32_t fn_va, uint32_t arg0) {
    if (!fn_va || fn_va >= g_cpu->mem_size) return;
    CPU& c = *g_cpu;
    uint32_t s_eax = c.eax, s_ecx = c.ecx, s_edx = c.edx, s_ebx = c.ebx;
    uint32_t s_ebp = c.ebp, s_esi = c.esi, s_edi = c.edi;
    bool s_cf = c.cf, s_zf = c.zf, s_sf = c.sf, s_of = c.of, s_pf = c.pf, s_df = c.df;
    int s_ftop = c.fpu_top; uint16_t s_fsw = c.fpu_sw;
    double s_fregs[8]; std::memcpy(s_fregs, c.fpu_regs, sizeof(s_fregs));

    c.df = false;
    c.push32(arg0);
    c.push32(0xDEAD0001u);
    dispatch_call(c, fn_va);
    c.esp += 4; // cdecl caller cleanup

    c.eax = s_eax; c.ecx = s_ecx; c.edx = s_edx; c.ebx = s_ebx;
    c.ebp = s_ebp; c.esi = s_esi; c.edi = s_edi;
    c.cf = s_cf; c.zf = s_zf; c.sf = s_sf; c.of = s_of; c.pf = s_pf; c.df = s_df;
    c.fpu_top = s_ftop; c.fpu_sw = s_fsw;
    std::memcpy(c.fpu_regs, s_fregs, sizeof(s_fregs));
}

static void call_guest_isr_0arg(uint32_t fn_va) {
    if (!fn_va || fn_va >= g_cpu->mem_size) return;
    CPU& c = *g_cpu;
    uint32_t s_eax = c.eax, s_ecx = c.ecx, s_edx = c.edx, s_ebx = c.ebx;
    uint32_t s_ebp = c.ebp, s_esi = c.esi, s_edi = c.edi;
    bool s_cf = c.cf, s_zf = c.zf, s_sf = c.sf, s_of = c.of, s_pf = c.pf, s_df = c.df;
    int s_ftop = c.fpu_top; uint16_t s_fsw = c.fpu_sw;
    double s_fregs[8]; std::memcpy(s_fregs, c.fpu_regs, sizeof(s_fregs));

    c.df = false;
    c.push32(0xDEAD0002u);
    dispatch_call(c, fn_va);

    c.eax = s_eax; c.ecx = s_ecx; c.edx = s_edx; c.ebx = s_ebx;
    c.ebp = s_ebp; c.esi = s_esi; c.edi = s_edi;
    c.cf = s_cf; c.zf = s_zf; c.sf = s_sf; c.of = s_of; c.pf = s_pf; c.df = s_df;
    c.fpu_top = s_ftop; c.fpu_sw = s_fsw;
    std::memcpy(c.fpu_regs, s_fregs, sizeof(s_fregs));
}

static void set_alleg_key(int sc, bool down) {
    if (sc <= 0 || sc >= 128) return;
    uint8_t prev = g_cpu->r8(g_alleg_key_va + sc);
    uint8_t nv = down ? 1 : 0;
    if (prev != nv) {
        g_cpu->w8(g_alleg_key_va + sc, nv);
        uint32_t cb = g_cpu->r32(g_alleg_kbd_cb_va);
        if (cb) call_guest_isr_1arg(cb, down ? (uint32_t)sc : ((uint32_t)sc | 0x80u));
    }
}

// Allegro 4.0 scancodes (verified directly against DBME2008.exe DIK->Allegro table & data/mugen.cfg)
enum {
    AK_A=1, AK_B=2, AK_C=3, AK_D=4, AK_E=5, AK_F=6, AK_G=7, AK_H=8, AK_I=9, AK_J=10,
    AK_K=11, AK_L=12, AK_M=13, AK_N=14, AK_O=15, AK_P=16, AK_Q=17, AK_R=18, AK_S=19,
    AK_T=20, AK_U=21, AK_V=22, AK_W=23, AK_X=24, AK_Y=25, AK_Z=26,
    AK_1=28, AK_2=29,
    // P2 Numpad keys matching data/mugen.cfg [P2 Keys]:
    // Jump=76(42), Crouch=80(39), Left=79(38), Right=81(40)
    // A=82(37), B=75(41), C=71(44), X=83(90), Y=77(43), Z=73(46), Start=3(29)
    AK_P2_A=37, AK_P2_LEFT=38, AK_P2_DOWN=39, AK_P2_RIGHT=40,
    AK_P2_B=41, AK_P2_UP=42, AK_P2_Y=43, AK_P2_C=44, AK_P2_Z=46, AK_P2_X=90, AK_P2_START=29,
    AK_ESC=59, AK_ENTER=67, AK_SPACE=75,
    AK_LEFT=82, AK_RIGHT=83, AK_UP=84, AK_DOWN=85,
    AK_F1=47, AK_F2=48, AK_F3=49, AK_F4=50, AK_F5=51
};

struct MacroStep {
    uint8_t keys[4];
    int count;
    uint32_t dur_us;
};

struct PlayerInput {
    uint8_t k_up, k_down, k_left, k_right;
    uint8_t k_x, k_y, k_z; // Punch L/M/H  (Switch B / A / L-SL)
    uint8_t k_a, k_b, k_c; // Kick  L/M/H  (Switch Y / X / R-SR)
    uint8_t k_start;
    bool dpad[4]  = {false, false, false, false}; // U, D, L, R
    bool stick[4] = {false, false, false, false}; // U, D, L, R
    bool zl_held = false;
    bool zr_held = false;
    bool facing_right = true;
    uint64_t last_down_rel_us = 0;
    uint64_t diag_down_until_us = 0;
    MacroStep macro_steps[12]{};
    int macro_len = 0;
    int macro_idx = 0;
    bool macro_active = false;
    uint64_t macro_step_end_us = 0;
};

static PlayerInput g_players[2] = {
    { AK_UP, AK_DOWN, AK_LEFT, AK_RIGHT, AK_A, AK_S, AK_D, AK_Z, AK_X, AK_C, AK_1,
      {false,false,false,false}, {false,false,false,false}, false, false, true, 0, 0 },
    { AK_P2_UP, AK_P2_DOWN, AK_P2_LEFT, AK_P2_RIGHT, AK_P2_X, AK_P2_Y, AK_P2_Z, AK_P2_A, AK_P2_B, AK_P2_C, AK_P2_START,
      {false,false,false,false}, {false,false,false,false}, false, false, false, 0, 0 }
};

static bool is_single_joycon(int player_idx) {
#ifdef __SWITCH__
    HidNpadIdType id = (player_idx == 0) ? HidNpadIdType_No1 : HidNpadIdType_No2;
    u32 style = hidGetNpadStyleSet(id);
    return (style & (HidNpadStyleTag_NpadJoyLeft | HidNpadStyleTag_NpadJoyRight)) != 0;
#else
    (void)player_idx;
    return false;
#endif
}

static int find_player_for_joy_id(SDL_JoystickID jid) {
    for (size_t i = 0; i < g_pads.size(); i++) {
        SDL_Joystick* js = SDL_GameControllerGetJoystick(g_pads[i]);
        if (js && SDL_JoystickInstanceID(js) == jid) {
#ifdef __SWITCH__
            int pi = SDL_GameControllerGetPlayerIndex(g_pads[i]);
            if (pi == 0 || pi == 1) return pi;
#endif
            return (i == 0) ? 0 : ((i == 1) ? 1 : -1);
        }
    }
    return -1;
}

static void open_pad_unique(int dev_idx) {
    if (!SDL_IsGameController(dev_idx)) return;
    SDL_JoystickID jid = SDL_JoystickGetDeviceInstanceID(dev_idx);
    for (auto* gc : g_pads) {
        SDL_Joystick* js = SDL_GameControllerGetJoystick(gc);
        if (js && SDL_JoystickInstanceID(js) == jid) return;
    }
    if (SDL_GameController* gc = SDL_GameControllerOpen(dev_idx)) {
        g_pads.push_back(gc);
    }
}

static void remove_pad_by_id(SDL_JoystickID jid) {
    for (auto it = g_pads.begin(); it != g_pads.end(); ++it) {
        SDL_Joystick* js = SDL_GameControllerGetJoystick(*it);
        if (js && SDL_JoystickInstanceID(js) == jid) {
            SDL_GameControllerClose(*it);
            g_pads.erase(it);
            return;
        }
    }
}

static uint64_t get_now_us() {
    return SDL_GetPerformanceCounter() * 1000000ULL / SDL_GetPerformanceFrequency();
}

static void sync_player_dirs(PlayerInput& p) {
    if (p.macro_active) return;
    bool diag_down = (p.diag_down_until_us != 0 && get_now_us() < p.diag_down_until_us);
    set_alleg_key(p.k_up,    p.dpad[0] || p.stick[0]);
    set_alleg_key(p.k_down,  p.dpad[1] || p.stick[1] || diag_down);
    set_alleg_key(p.k_left,  p.dpad[2] || p.stick[2]);
    set_alleg_key(p.k_right, p.dpad[3] || p.stick[3]);
}

static void macro_release_cur(PlayerInput& p) {
    if (!p.macro_active || p.macro_idx < 0 || p.macro_idx >= p.macro_len) return;
    const auto& st = p.macro_steps[p.macro_idx];
    for (int i = 0; i < st.count; i++) set_alleg_key(st.keys[i], false);
}

static void stop_macro(PlayerInput& p) {
    if (p.macro_active) {
        macro_release_cur(p);
        p.macro_active = false;
        p.macro_len = 0;
        p.macro_idx = 0;
    }
}

static void start_macro(PlayerInput& p, const MacroStep* steps, int len) {
    stop_macro(p);
    if (len <= 0 || len > 12) return;
    set_alleg_key(p.k_up, false); set_alleg_key(p.k_down, false);
    set_alleg_key(p.k_left, false); set_alleg_key(p.k_right, false);
    for (int i = 0; i < len; i++) p.macro_steps[i] = steps[i];
    p.macro_len = len;
    p.macro_idx = 0;
    p.macro_active = true;
    const auto& st = p.macro_steps[0];
    for (int i = 0; i < st.count; i++) set_alleg_key(st.keys[i], true);
    p.macro_step_end_us = get_now_us() + st.dur_us;
}

static uint8_t player_fwd_key(const PlayerInput& p) {
    if (p.dpad[3] || p.stick[3]) return p.k_right;
    if (p.dpad[2] || p.stick[2]) return p.k_left;
    return p.facing_right ? p.k_right : p.k_left;
}
static uint8_t player_back_key(const PlayerInput& p) {
    return (player_fwd_key(p) == p.k_right) ? p.k_left : p.k_right;
}

static void trigger_macro_qcf(PlayerInput& p, uint8_t btn) {
    uint8_t f = player_fwd_key(p);
    MacroStep s[] = {
        {{p.k_down}, 1, 34000},
        {{p.k_down, f}, 2, 34000},
        {{f}, 1, 34000},
        {{f, btn}, 2, 68000},
        {{}, 0, 17000}
    };
    start_macro(p, s, 5);
}
static void trigger_macro_qcf2(PlayerInput& p, uint8_t btn) {
    uint8_t f = player_fwd_key(p);
    MacroStep s[] = {
        {{p.k_down}, 1, 34000},
        {{p.k_down, f}, 2, 34000},
        {{f}, 1, 34000},
        {{p.k_down}, 1, 34000},
        {{p.k_down, f}, 2, 34000},
        {{f}, 1, 34000},
        {{f, btn}, 2, 68000},
        {{}, 0, 17000}
    };
    start_macro(p, s, 8);
}
static void trigger_macro_qcb(PlayerInput& p, uint8_t btn) {
    uint8_t b = player_back_key(p);
    MacroStep s[] = {
        {{p.k_down}, 1, 34000},
        {{p.k_down, b}, 2, 34000},
        {{b}, 1, 34000},
        {{b, btn}, 2, 68000},
        {{}, 0, 17000}
    };
    start_macro(p, s, 5);
}
static void trigger_macro_combo(PlayerInput& p, uint8_t k1, uint8_t k2, uint8_t k3) {
    int cnt = k3 ? 3 : 2;
    MacroStep s[] = {
        {{k1, k2, k3}, cnt, 85000},
        {{}, 0, 17000}
    };
    start_macro(p, s, 2);
}

static void clear_all_alleg_keys() {
    for (int pi = 0; pi < 2; pi++) {
        stop_macro(g_players[pi]);
        g_players[pi].diag_down_until_us = 0;
        for (int i = 0; i < 4; i++) { g_players[pi].dpad[i] = false; g_players[pi].stick[i] = false; }
        g_players[pi].zl_held = false;
        g_players[pi].zr_held = false;
    }
    for (int i = 1; i < 128; i++) set_alleg_key(i, false);
}

static int sdl_to_alleg(SDL_Scancode sc) {
    switch (sc) {
        case SDL_SCANCODE_A: return AK_A; case SDL_SCANCODE_B: return AK_B;
        case SDL_SCANCODE_C: return AK_C; case SDL_SCANCODE_D: return AK_D;
        case SDL_SCANCODE_E: return AK_E; case SDL_SCANCODE_F: return AK_F;
        case SDL_SCANCODE_G: return AK_G; case SDL_SCANCODE_H: return AK_H;
        case SDL_SCANCODE_I: return AK_I; case SDL_SCANCODE_J: return AK_J;
        case SDL_SCANCODE_K: return AK_K; case SDL_SCANCODE_L: return AK_L;
        case SDL_SCANCODE_M: return AK_M; case SDL_SCANCODE_N: return AK_N;
        case SDL_SCANCODE_O: return AK_O; case SDL_SCANCODE_P: return AK_P;
        case SDL_SCANCODE_Q: return AK_Q; case SDL_SCANCODE_R: return AK_R;
        case SDL_SCANCODE_S: return AK_S; case SDL_SCANCODE_T: return AK_T;
        case SDL_SCANCODE_U: return AK_U; case SDL_SCANCODE_V: return AK_V;
        case SDL_SCANCODE_W: return AK_W; case SDL_SCANCODE_X: return AK_X;
        case SDL_SCANCODE_Y: return AK_Y; case SDL_SCANCODE_Z: return AK_Z;
        case SDL_SCANCODE_ESCAPE: return AK_ESC;
        case SDL_SCANCODE_RETURN: return AK_ENTER;
        case SDL_SCANCODE_SPACE: return AK_SPACE;
        case SDL_SCANCODE_LEFT: return AK_LEFT;
        case SDL_SCANCODE_RIGHT: return AK_RIGHT;
        case SDL_SCANCODE_UP: return AK_UP;
        case SDL_SCANCODE_DOWN: return AK_DOWN;
        default: return 0;
    }
}

static void present_bitmap(uint32_t bmp_va);
static void render_game_frame();
static void hle_clean_exit(int code) {
    if (g_cpu) g_cpu->running = false;
    hle_shutdown();
#ifdef __SWITCH__
    appletSetCpuBoostMode(ApmCpuBoostMode_Normal);
    romfsExit();
#endif
    std::exit(code);
}

static bool g_in_pump = false;

static void pump_events_and_timers() {
    if (g_in_pump) return;
    g_in_pump = true;
#ifdef __SWITCH__
    if (!appletMainLoop()) { hle_clean_exit(0); }
#endif

    // Poll SDL events
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT) { hle_clean_exit(0); }
        if (ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) {
            bool dn = (ev.type == SDL_KEYDOWN);
            if (dn && ev.key.keysym.scancode == SDL_SCANCODE_TAB) { g_overlay.toggle(); clear_all_alleg_keys(); continue; }
            if (!g_overlay.active) {
                int ak = sdl_to_alleg(ev.key.keysym.scancode);
                if (ak) set_alleg_key(ak, dn);
            }
        }
        if (ev.type == SDL_CONTROLLERDEVICEADDED) {
            open_pad_unique(ev.cdevice.which);
        }
        if (ev.type == SDL_CONTROLLERDEVICEREMOVED) {
            remove_pad_by_id(ev.cdevice.which);
            clear_all_alleg_keys();
        }
        if (ev.type == SDL_CONTROLLERBUTTONDOWN || ev.type == SDL_CONTROLLERBUTTONUP) {
            bool dn = (ev.type == SDL_CONTROLLERBUTTONDOWN);
            int b = ev.cbutton.button;
            int pi = find_player_for_joy_id(ev.cbutton.which);
            if (pi < 0 || pi > 1) continue;
            PlayerInput& p = g_players[pi];
            bool single_jc = is_single_joycon(pi);

            // Overlay toggle: R3 on Dual/Pro/Handheld, or Stick Click (mapped to START b10 by devkitPro SDL2) on Single Joy-Con (P1)
            if (pi == 0 && dn && (b == SDL_CONTROLLER_BUTTON_RIGHTSTICK || (single_jc && (b == SDL_CONTROLLER_BUTTON_LEFTSTICK || b == SDL_CONTROLLER_BUTTON_START)))) {
                g_overlay.toggle();
                clear_all_alleg_keys();
                continue;
            }
            if (g_overlay.active && pi == 0 && dn) {
                if (b == SDL_CONTROLLER_BUTTON_DPAD_UP) g_overlay.handle_button(0);
                else if (b == SDL_CONTROLLER_BUTTON_DPAD_DOWN) g_overlay.handle_button(1);
                else if (b == SDL_CONTROLLER_BUTTON_DPAD_LEFT) g_overlay.handle_button(2);
                else if (b == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) g_overlay.handle_button(3);
                else if (b == SDL_CONTROLLER_BUTTON_A) g_overlay.handle_button(4);
                else if (b == SDL_CONTROLLER_BUTTON_B) g_overlay.handle_button(5);
                else if (b == SDL_CONTROLLER_BUTTON_LEFTSHOULDER) g_overlay.handle_button(6);
                else if (b == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) g_overlay.handle_button(7);
                else if (b == SDL_CONTROLLER_BUTTON_X) g_overlay.handle_button(9); // Fallback tab switch for Single Joy-Con
                continue;
            }
            if (!g_overlay.active) {
                // Easy Skill shortcuts (ZR = Forward Special/Super, ZL = Back Special/Multi-Button) for BOTH P1 & P2
                if (dn && !single_jc && g_overlay.easy_skill && (p.zr_held || p.zl_held)) {
                    if (p.zr_held) {
                        if (b == SDL_CONTROLLER_BUTTON_Y) { trigger_macro_qcf(p, p.k_a); continue; }
                        if (b == SDL_CONTROLLER_BUTTON_X) { trigger_macro_qcf(p, p.k_b); continue; }
                        if (b == SDL_CONTROLLER_BUTTON_B) { trigger_macro_qcf(p, p.k_x); continue; }
                        if (b == SDL_CONTROLLER_BUTTON_A) { trigger_macro_qcf(p, p.k_y); continue; }
                        if (b == SDL_CONTROLLER_BUTTON_LEFTSHOULDER)  { trigger_macro_qcf2(p, p.k_z); continue; }
                        if (b == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) { trigger_macro_qcf2(p, p.k_c); continue; }
                    } else if (p.zl_held) {
                        if (b == SDL_CONTROLLER_BUTTON_Y) { trigger_macro_qcb(p, p.k_a); continue; }
                        if (b == SDL_CONTROLLER_BUTTON_X) { trigger_macro_qcb(p, p.k_b); continue; }
                        if (b == SDL_CONTROLLER_BUTTON_B) { trigger_macro_qcb(p, p.k_x); continue; }
                        if (b == SDL_CONTROLLER_BUTTON_A) { trigger_macro_combo(p, p.k_a, p.k_b, 0); continue; }
                        if (b == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) { trigger_macro_combo(p, p.k_b, p.k_c, 0); continue; }
                        if (b == SDL_CONTROLLER_BUTTON_LEFTSHOULDER)  { trigger_macro_combo(p, p.k_a, p.k_b, p.k_c); continue; }
                    }
                }
                // Directions (D-Pad with diagonal assist for both P1 & P2)
                if (b == SDL_CONTROLLER_BUTTON_DPAD_UP)    { p.dpad[0] = dn; sync_player_dirs(p); }
                if (b == SDL_CONTROLLER_BUTTON_DPAD_DOWN)  {
                    if (!dn && p.dpad[1]) p.last_down_rel_us = get_now_us();
                    p.dpad[1] = dn;
                    sync_player_dirs(p);
                }
                if (b == SDL_CONTROLLER_BUTTON_DPAD_LEFT)  {
                    if (dn) {
                        p.facing_right = false;
                        if (g_overlay.easy_skill && !p.dpad[1] && (get_now_us() - p.last_down_rel_us) <= 110000ULL) {
                            p.diag_down_until_us = get_now_us() + 34000ULL;
                        }
                    }
                    p.dpad[2] = dn; sync_player_dirs(p);
                }
                if (b == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) {
                    if (dn) {
                        p.facing_right = true;
                        if (g_overlay.easy_skill && !p.dpad[1] && (get_now_us() - p.last_down_rel_us) <= 110000ULL) {
                            p.diag_down_until_us = get_now_us() + 34000ULL;
                        }
                    }
                    p.dpad[3] = dn; sync_player_dirs(p);
                }
                // 6 Attack buttons (identical layout for P1 & P2, including Single Joy-Con SL/SR!)
                if (b == SDL_CONTROLLER_BUTTON_B)             set_alleg_key(p.k_x, dn); // Punch L (x)
                if (b == SDL_CONTROLLER_BUTTON_A)             set_alleg_key(p.k_y, dn); // Punch M (y)
                if (b == SDL_CONTROLLER_BUTTON_LEFTSHOULDER)  set_alleg_key(p.k_z, dn); // Punch H (z) / SL
                if (b == SDL_CONTROLLER_BUTTON_Y)             set_alleg_key(p.k_a, dn); // Kick  L (a)
                if (b == SDL_CONTROLLER_BUTTON_X)             set_alleg_key(p.k_b, dn); // Kick  M (b)
                if (b == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) set_alleg_key(p.k_c, dn); // Kick  H (c) / SR

                // Start / Back:
                // P1: + = Menu Enter + Start(28); - = Back(ESC)
                // P2: + OR - = P2 Start(29) so both Left Joy-Con (-) and Right Joy-Con (+) work as P2 Start!
                if (pi == 0) {
                    if (b == SDL_CONTROLLER_BUTTON_START) { set_alleg_key(AK_ENTER, dn); set_alleg_key(p.k_start, dn); }
                    if (b == SDL_CONTROLLER_BUTTON_BACK)  set_alleg_key(AK_ESC, dn);
                } else {
                    if (b == SDL_CONTROLLER_BUTTON_START || b == SDL_CONTROLLER_BUTTON_BACK) {
                        set_alleg_key(p.k_start, dn);
                    }
                }
            }
        }
        if (ev.type == SDL_CONTROLLERAXISMOTION) {
            int pi = find_player_for_joy_id(ev.caxis.which);
            if (pi < 0 || pi > 1) continue;
            PlayerInput& p = g_players[pi];

            bool single_jc = is_single_joycon(pi);
            if (ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT) {
                bool pressed = ev.caxis.value > 14000;
                if (single_jc) {
                    // On Single Joy-Con, devkitPro SDL2 maps SL -> TRIGGERLEFT (b8): map directly to Heavy Punch (L / k_z)!
                    if (pi == 0 && g_overlay.active) {
                        if (pressed && !p.zl_held) g_overlay.handle_button(6);
                    } else if (!g_overlay.active) {
                        set_alleg_key(p.k_z, pressed);
                    }
                    p.zl_held = pressed;
                } else {
                    if (pi == 0 && g_overlay.active && pressed && !p.zl_held) g_overlay.handle_button(8);
                    p.zl_held = pressed;
                }
            }
            if (ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT) {
                bool pressed = ev.caxis.value > 14000;
                if (single_jc) {
                    // On Single Joy-Con, devkitPro SDL2 maps SR -> TRIGGERRIGHT (b9): map directly to Heavy Kick (R / k_c)!
                    if (pi == 0 && g_overlay.active) {
                        if (pressed && !p.zr_held) g_overlay.handle_button(7);
                    } else if (!g_overlay.active) {
                        set_alleg_key(p.k_c, pressed);
                    }
                    p.zr_held = pressed;
                } else {
                    if (pi == 0 && g_overlay.active && pressed && !p.zr_held) g_overlay.handle_button(9);
                    p.zr_held = pressed;
                }
            }
            if (g_overlay.active && pi == 0) {
                // Allow Analog Stick navigation in Overlay (essential for Single Joy-Con!)
                if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX) {
                    bool nl = (ev.caxis.value < -18000);
                    bool nr = (ev.caxis.value > 18000);
                    if (nl && !p.stick[2]) g_overlay.handle_button(2);
                    if (nr && !p.stick[3]) g_overlay.handle_button(3);
                    p.stick[2] = nl; p.stick[3] = nr;
                } else if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
                    bool nu = (ev.caxis.value < -18000);
                    bool nd = (ev.caxis.value > 18000);
                    if (nu && !p.stick[0]) g_overlay.handle_button(0);
                    if (nd && !p.stick[1]) g_overlay.handle_button(1);
                    p.stick[0] = nu; p.stick[1] = nd;
                }
            } else if (!g_overlay.active) {
                // Analog Stick movement for BOTH P1 and P2 (essential for 2 Single Joy-Cons!)
                if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX) {
                    bool nl = (ev.caxis.value < -15000);
                    bool nr = (ev.caxis.value > 15000);
                    if (nl && !p.stick[2]) p.facing_right = false;
                    if (nr && !p.stick[3]) p.facing_right = true;
                    p.stick[2] = nl;
                    p.stick[3] = nr;
                    sync_player_dirs(p);
                } else if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
                    p.stick[0] = (ev.caxis.value < -15000);
                    p.stick[1] = (ev.caxis.value > 15000);
                    sync_player_dirs(p);
                }
            }
        }
    }

    uint64_t now_us = get_now_us();

    // Advance active Easy Skill macros & diagonal assist for BOTH P1 and P2
    for (int pi = 0; pi < 2; pi++) {
        PlayerInput& p = g_players[pi];
        if (p.macro_active && now_us >= p.macro_step_end_us) {
            macro_release_cur(p);
            p.macro_idx++;
            if (p.macro_idx < p.macro_len) {
                const auto& st = p.macro_steps[p.macro_idx];
                for (int i = 0; i < st.count; i++) set_alleg_key(st.keys[i], true);
                p.macro_step_end_us = now_us + st.dur_us;
            } else {
                p.macro_active = false;
                p.macro_len = 0;
                p.macro_idx = 0;
                sync_player_dirs(p);
            }
        }
        if (p.diag_down_until_us != 0 && now_us >= p.diag_down_until_us) {
            p.diag_down_until_us = 0;
            sync_player_dirs(p);
        }
    }

    static int g_esc_pulse_ticks = 0;
    static int g_f4_pulse_ticks = 0;
    if (g_overlay.request_fix_freeze) {
        g_overlay.request_fix_freeze = false;
        clear_all_alleg_keys();
        g_players[0].facing_right = true;
        g_players[1].facing_right = false;
        set_alleg_key(AK_F4, true);
        g_f4_pulse_ticks = 6; // Hold F4 briefly so WinMUGEN resets round & unfreezes fighters cleanly
    } else if (g_f4_pulse_ticks > 0) {
        g_f4_pulse_ticks--;
        if (g_f4_pulse_ticks == 0) set_alleg_key(AK_F4, false);
    }

    if (g_overlay.request_fix_movecmd) {
        g_overlay.request_fix_movecmd = false;
        g_overlay.restore_move_command();
        // Live fallback: if P1 or P2 is still missing, scan WinMUGEN guest RAM for active "chars/<folder>/*.cmd" strings
        if ((g_overlay.active_p1_idx < 0 || g_overlay.active_p2_idx < 0) && g_cpu && g_cpu->mem) {
            uint32_t scan_end = std::min(g_heap_ptr, g_cpu->mem_size);
            if (scan_end > 0x02000000u) {
                int found[2] = { g_overlay.active_p1_idx, g_overlay.active_p2_idx };
                const uint8_t* m = g_cpu->mem;
                // Scan from most-recent heap allocations backward for "chars/" or "chars\" followed by folder + ".cmd"
                for (uint32_t p = scan_end - 12; p >= 0x02000000u && (found[0] < 0 || found[1] < 0); p--) {
                    if ((m[p] == 'c' || m[p] == 'C') && (m[p+1] == 'h' || m[p+1] == 'H') &&
                        (m[p+2] == 'a' || m[p+2] == 'A') && (m[p+3] == 'r' || m[p+3] == 'R') &&
                        (m[p+4] == 's' || m[p+4] == 'S') && (m[p+5] == '/' || m[p+5] == '\\')) {
                        char buf[128];
                        int bl = 0;
                        while (bl < 120 && p + 6 + bl < scan_end) {
                            uint8_t ch = m[p + 6 + bl];
                            if (ch < 32 || ch > 126) break;
                            buf[bl++] = (char)ch;
                        }
                        buf[bl] = 0;
                        std::string s(buf);
                        std::string sl = s;
                        for (char& ch : sl) { if (ch == '\\') ch = '/'; else if (ch >= 'A' && ch <= 'Z') ch += 32; }
                        size_t sl_pos = sl.find('/');
                        if (sl_pos != std::string::npos && sl.find(".cmd", sl_pos) != std::string::npos) {
                            int idx = g_overlay.match_folder_to_idx(sl.substr(0, sl_pos));
                            if (idx >= 0) {
                                if (found[1] < 0 && idx != found[0]) found[1] = idx;
                                else if (found[0] < 0) found[0] = idx;
                            }
                        }
                    }
                    if (p == 0x02000000u) break;
                }
                if (found[0] < 0 && found[1] >= 0) { found[0] = found[1]; found[1] = -1; }
                g_overlay.active_p1_idx = found[0];
                g_overlay.active_p2_idx = found[1];
                if (found[0] >= 0) g_overlay.last_valid_p1_idx = found[0];
                if (found[1] >= 0) g_overlay.last_valid_p2_idx = found[1];
                g_overlay.scroll_p1 = 0;
                g_overlay.scroll_p2 = 0;
            }
        }
    }

    if (g_overlay.request_char_select) {
        g_overlay.request_char_select = false;
        clear_all_alleg_keys();
        g_players[0].facing_right = true;
        g_players[1].facing_right = false;
        g_overlay.reset_match_chars();
        set_alleg_key(AK_ESC, true);
        g_esc_pulse_ticks = 6; // Hold ESC briefly so MUGEN registers it cleanly, then auto-release
    } else if (g_esc_pulse_ticks > 0) {
        g_esc_pulse_ticks--;
        if (g_esc_pulse_ticks == 0) set_alleg_key(AK_ESC, false);
    }
    if (g_overlay.request_exit) { hle_clean_exit(0); }

    // Fire Allegro timers based on real elapsed time
    if (g_last_pump_us == 0) g_last_pump_us = now_us;
    double dt_ms = (double)(now_us - g_last_pump_us) / 1000.0;
    if (dt_ms > 50.0) dt_ms = 50.0;
    g_last_pump_us = now_us;

    if (g_overlay.active && g_ren) {
        static uint32_t s_last_ov_ms = 0;
        uint32_t now_ms = SDL_GetTicks();
        if (now_ms - s_last_ov_ms >= 16) {
            s_last_ov_ms = now_ms;
            render_game_frame();
        }
    }

    if (!g_overlay.active && dt_ms > 0.0) {
        for (size_t i = 0; i < g_timers.size(); i++) {
            g_timers[i].accum_ms += dt_ms;
            int max_ticks = 4;
            while (g_timers[i].accum_ms >= g_timers[i].interval_ms && max_ticks-- > 0) {
                g_timers[i].accum_ms -= g_timers[i].interval_ms;
                uint32_t proc = g_timers[i].proc_va;
                call_guest_isr_0arg(proc);
            }
        }
    }
    g_in_pump = false;
}

void CPU::watchdog_tick(uint32_t pc) {
    loop_ticks = 0;
    if (pc == 0x00482B60u) {
        pump_events_and_timers();
        if (r32(0x4B68B8u) == 0) SDL_Delay(1);
        return;
    }
    static uint32_t last_pc = 0;
    static int hits = 0;
    if (pc == last_pc) hits++; else { last_pc = pc; hits = 1; }
    if (hits <= 5 || (hits % 20 == 0)) {
        dbme_log("[DBME2008-NX WATCHDOG] Tight loop at 0x%08X (hits=%d eax=0x%X ecx=0x%X edx=0x%X)\n",
                 pc, hits, eax, ecx, edx);
    }
    pump_events_and_timers();
}

// ========================== Allegro BITMAP & Drawing ==========================
// Allegro 4.0 BITMAP struct layout (x86 32-bit):
// 0x00: int w, 0x04: int h, 0x08: int clip, 0x0C: int cl, 0x10: int cr, 0x14: int ct, 0x18: int cb
// 0x1C: GFX_VTABLE* vtable, 0x20..0x3B: bank/extra, 0x3C: void* dat, 0x40: uint32_t id, 0x44: void* extra
// 0x48: int x_ofs, 0x4C: int y_ofs, 0x50: int seg, 0x54: unsigned char* line[h]
static uint32_t alloc_alleg_bitmap(int w, int h, int bpp) {
    if (w <= 0) w = 1;
    if (h <= 0) h = 1;
    int bytes_pp = (bpp <= 8) ? 1 : ((bpp <= 16) ? 2 : 4);
    uint32_t struct_sz = 0x40u + (uint32_t)h * 4u;
    uint32_t bmp = guest_alloc(struct_sz, true);
    uint32_t pix = guest_alloc((uint32_t)(w * h * bytes_pp), true);
    if (!bmp || !pix) {
        if (bmp) guest_free(bmp);
        if (pix) guest_free(pix);
        return 0;
    }
    g_cpu->w32(bmp + 0x00, (uint32_t)w);
    g_cpu->w32(bmp + 0x04, (uint32_t)h);
    g_cpu->w32(bmp + 0x08, 1); // clip
    g_cpu->w32(bmp + 0x0C, 0); // cl
    g_cpu->w32(bmp + 0x10, (uint32_t)w); // cr
    g_cpu->w32(bmp + 0x14, 0); // ct
    g_cpu->w32(bmp + 0x18, (uint32_t)h); // cb
    g_cpu->w32(bmp + 0x1C, g_alleg_vtable_va);
    g_cpu->w32(bmp + 0x28, pix);
    g_cpu->w32(bmp + 0x30, (uint32_t)bytes_pp);
    for (int y = 0; y < h; y++) {
        g_cpu->w32(bmp + 0x40 + (uint32_t)y * 4u, pix + (uint32_t)(y * w * bytes_pp));
    }
    return bmp;
}

static uint32_t g_tex_bpp = 0;

static void present_bitmap(uint32_t bmp_va) {
    if (!g_ren || !bmp_va) return;
    int w = (int)g_cpu->r32(bmp_va + 0x00);
    int h = (int)g_cpu->r32(bmp_va + 0x04);
    if (w <= 0 || h <= 0 || w > 1280 || h > 960) return;

    uint32_t bpp = g_cpu->r32(bmp_va + 0x30);
    if (bpp == 0) bpp = 2;
    if (!g_tex || g_screen_w != w || g_screen_h != h || g_tex_bpp != bpp) {
        if (g_tex) SDL_DestroyTexture(g_tex);
        g_screen_w = w; g_screen_h = h; g_tex_bpp = bpp;
        Uint32 fmt = (bpp == 2) ? SDL_PIXELFORMAT_RGB565 : SDL_PIXELFORMAT_ARGB8888;
        g_tex = SDL_CreateTexture(g_ren, fmt, SDL_TEXTUREACCESS_STREAMING, w, h);
        if (bpp != 2) g_argb_fb.resize((size_t)(w * h));
    }
    uint32_t pix_va = g_cpu->r32(bmp_va + 0x28);
    if (bpp == 2 && pix_va && pix_va + (uint32_t)(w * h * 2) <= g_cpu->mem_size) {
        SDL_UpdateTexture(g_tex, nullptr, g_cpu->mem + pix_va, w * 2);
    } else if (bpp == 4) {
        for (int y = 0; y < h; y++) {
            uint32_t line_va = g_cpu->r32(bmp_va + 0x40 + (uint32_t)y * 4u);
            uint32_t* dst = g_argb_fb.data() + y * w;
            if (line_va + (uint32_t)(w * 4) <= g_cpu->mem_size) {
                const uint32_t* src = (const uint32_t*)(g_cpu->mem + line_va);
                for (int x = 0; x < w; x++) dst[x] = src[x] | 0xFF000000u;
            }
        }
        SDL_UpdateTexture(g_tex, nullptr, g_argb_fb.data(), w * 4);
    }
    render_game_frame();
    g_last_present_ms = SDL_GetTicks();
}

static void render_game_frame() {
    if (!g_ren) return;
    SDL_SetRenderDrawColor(g_ren, 0, 0, 0, 255);
    SDL_RenderClear(g_ren);
    SDL_Rect scan_r{0, 0, 1280, 720};
    if (g_tex) {
        SDL_SetTextureScaleMode(g_tex, g_overlay.smooth_filter ? SDL_ScaleModeLinear : SDL_ScaleModeNearest);
        int dm = g_overlay.display_mode & 3;
        if (dm == 0) {
            // 16:9 FULL (STRETCH): 100% fullscreen, 0% crop
            SDL_Rect dst_r{0, 0, 1280, 720};
            SDL_RenderCopy(g_ren, g_tex, nullptr, &dst_r);
            scan_r = dst_r;
        } else if (dm == 1) {
            // 16:9 SMART ZOOM: 0px top crop (HUD 100% intact), 20px bottom crop -> less stretch
            int crop_h = (g_screen_h > 20) ? (g_screen_h - 20) : g_screen_h;
            SDL_Rect src_r{0, 0, g_screen_w, crop_h};
            SDL_Rect dst_r{0, 0, 1280, 720};
            SDL_RenderCopy(g_ren, g_tex, &src_r, &dst_r);
            scan_r = dst_r;
        } else if (dm == 2) {
            // 4:3 AMBIENT FILL: live dimmed 16:9 ambient background + crisp 3x3 4:3 center
            SDL_Rect bg_r{0, 0, 1280, 720};
            SDL_SetTextureColorMod(g_tex, 64, 64, 80);
            SDL_RenderCopy(g_ren, g_tex, nullptr, &bg_r);
            SDL_SetTextureColorMod(g_tex, 255, 255, 255);
            SDL_Rect dst_r{160, 0, 960, 720};
            SDL_RenderCopy(g_ren, g_tex, nullptr, &dst_r);
            // Subtle gold/dark side trim lines
            SDL_SetRenderDrawColor(g_ren, 210, 150, 30, 255);
            SDL_Rect lbar{158, 0, 2, 720};
            SDL_Rect rbar{1120, 0, 2, 720};
            SDL_RenderFillRect(g_ren, &lbar);
            SDL_RenderFillRect(g_ren, &rbar);
            scan_r = dst_r;
        } else {
            // 4:3 CLASSIC: crisp 3x3 square pixels with black sidebars
            SDL_Rect dst_r{160, 0, 960, 720};
            SDL_RenderCopy(g_ren, g_tex, nullptr, &dst_r);
            scan_r = dst_r;
        }
    }
    if (g_overlay.scanlines) {
        SDL_SetRenderDrawBlendMode(g_ren, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(g_ren, 0, 0, 0, 55);
        for (int y = 0; y < 720; y += 3) SDL_RenderDrawLine(g_ren, scan_r.x, y, scan_r.x + scan_r.w, y);
    }
    g_overlay.render(g_ren);
    SDL_RenderPresent(g_ren);
}

static void alleg_blit(uint32_t src_bmp, uint32_t dst_bmp, int sx, int sy, int dx, int dy, int w, int h) {
    if (!src_bmp || !dst_bmp || w <= 0 || h <= 0) return;
    int sw = (int)g_cpu->r32(src_bmp + 0x00), sh = (int)g_cpu->r32(src_bmp + 0x04);
    int dw = (int)g_cpu->r32(dst_bmp + 0x00), dh = (int)g_cpu->r32(dst_bmp + 0x04);
    uint32_t sbpp = g_cpu->r32(src_bmp + 0x30); if (sbpp == 0) sbpp = 2;
    uint32_t bpp  = g_cpu->r32(dst_bmp + 0x30); if (bpp  == 0) bpp  = 2;
    if (sx < 0) { dx -= sx; w += sx; sx = 0; }
    if (sy < 0) { dy -= sy; h += sy; sy = 0; }
    if (dx < 0) { sx -= dx; w += dx; dx = 0; }
    if (dy < 0) { sy -= dy; h += dy; dy = 0; }
    if (sx + w > sw) w = sw - sx;
    if (sy + h > sh) h = sh - sy;
    if (dx + w > dw) w = dw - dx;
    if (dy + h > dh) h = dh - dy;
    if (w <= 0 || h <= 0) return;
    for (int y = 0; y < h; y++) {
        uint32_t sl = g_cpu->r32(src_bmp + 0x40 + (uint32_t)(sy + y) * 4u) + (uint32_t)(sx * sbpp);
        uint32_t dl = g_cpu->r32(dst_bmp + 0x40 + (uint32_t)(dy + y) * 4u) + (uint32_t)(dx * bpp);
        if (sbpp == bpp) {
            uint32_t nb = (uint32_t)w * bpp;
            if (sl + nb <= g_cpu->mem_size && dl + nb <= g_cpu->mem_size)
                std::memmove(g_cpu->mem + dl, g_cpu->mem + sl, nb);
        } else if (sbpp == 2 && bpp == 4 && sl + (uint32_t)(w*2) <= g_cpu->mem_size && dl + (uint32_t)(w*4) <= g_cpu->mem_size) {
            const uint16_t* sp = (const uint16_t*)(g_cpu->mem + sl);
            uint32_t* dp = (uint32_t*)(g_cpu->mem + dl);
            for (int x = 0; x < w; x++) dp[x] = g_rgb565_lut[sp[x]];
        }
    }
    if (dst_bmp == g_screen_bmp_va) {
        present_bitmap(g_screen_bmp_va);
        pump_events_and_timers();
    }
}

static void alleg_stretch_blit(uint32_t src_bmp, uint32_t dst_bmp, int sx, int sy, int sw, int sh, int dx, int dy, int dw, int dh) {
    if (!src_bmp || !dst_bmp || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return;
    int sbw = (int)g_cpu->r32(src_bmp + 0x00), sbh = (int)g_cpu->r32(src_bmp + 0x04);
    int dbw = (int)g_cpu->r32(dst_bmp + 0x00), dbh = (int)g_cpu->r32(dst_bmp + 0x04);
    uint32_t sbpp = g_cpu->r32(src_bmp + 0x30); if (sbpp == 0) sbpp = 2;
    uint32_t bpp = g_cpu->r32(dst_bmp + 0x30); if (bpp == 0) bpp = 2;
    for (int y = 0; y < dh; y++) {
        int ty = dy + y;
        if (ty < 0 || ty >= dbh) continue;
        int src_y = sy + (y * sh) / dh;
        if (src_y < 0 || src_y >= sbh) continue;
        uint32_t sl = g_cpu->r32(src_bmp + 0x40 + (uint32_t)src_y * 4u);
        uint32_t dl = g_cpu->r32(dst_bmp + 0x40 + (uint32_t)ty * 4u);
        for (int x = 0; x < dw; x++) {
            int tx = dx + x;
            if (tx < 0 || tx >= dbw) continue;
            int src_x = sx + (x * sw) / dw;
            if (src_x < 0 || src_x >= sbw) continue;
            if (sbpp == 2 && bpp == 4) g_cpu->w32(dl + (uint32_t)tx * 4u, g_rgb565_lut[g_cpu->r16(sl + (uint32_t)src_x * 2u)]);
            else if (bpp == 2) g_cpu->w16(dl + (uint32_t)tx * 2u, g_cpu->r16(sl + (uint32_t)src_x * 2u));
            else if (bpp == 1) g_cpu->w8(dl + (uint32_t)tx, g_cpu->r8(sl + (uint32_t)src_x));
            else g_cpu->w32(dl + (uint32_t)tx * 4u, g_cpu->r32(sl + (uint32_t)src_x * 4u));
        }
    }
    if (dst_bmp == g_screen_bmp_va) {
        present_bitmap(g_screen_bmp_va);
        pump_events_and_timers();
    }
}

// ========================== zlib HLE (Guest z_stream -> Host z_stream) ==========================
static std::unordered_map<uint32_t, z_stream> g_zstreams;

// ========================== TLS & Win32 State ==========================
static uint32_t g_tls_slots[64] = {0};
static uint32_t g_next_tls = 1;
static uint32_t g_last_error = 0;
static uint32_t g_cmdline_va = 0;
static uint32_t g_env_va = 0;
static uint32_t g_envw_va = 0;

// ========================== HLE Call Dispatcher ==========================
static void handle_hle(CPU& cpu, const std::string& fn) {
    // Helper to read stack args (esp points to return address!)
    auto arg = [&](int i) -> uint32_t { return cpu.r32(cpu.esp + 4u + (uint32_t)i * 4u); };
    auto ret_std = [&](int n_args, uint32_t rv) { cpu.eax = rv; cpu.esp += 4u + (uint32_t)n_args * 4u; };
    auto ret_cdecl = [&](uint32_t rv) { cpu.eax = rv; cpu.esp += 4u; };

    // ---------------- KERNEL32 ----------------
    if (fn == "GetVersion") { ret_std(0, 0x0A280105u); return; }
    if (fn == "GetVersionExA") {
        uint32_t p = arg(0);
        if (p) { cpu.w32(p+4, 5); cpu.w32(p+8, 1); cpu.w32(p+12, 2600); cpu.w32(p+16, 2); }
        ret_std(1, 1); return;
    }
    if (fn == "GetCommandLineA") { ret_std(0, g_cmdline_va); return; }
    if (fn == "GetStartupInfoA") {
        uint32_t p = arg(0);
        if (p) { std::memset(cpu.mem + p, 0, 68); cpu.w32(p, 68); }
        ret_std(1, 0); return;
    }
    if (fn == "GetModuleHandleA") { ret_std(1, 0x00400000u); return; }
    if (fn == "GetModuleFileNameA") {
        std::string s = g_base_dir + "/DBME2008.exe";
        write_guest_str(arg(1), s, arg(2));
        ret_std(3, (uint32_t)std::min(s.size(), (size_t)arg(2))); return;
    }
    if (fn == "GetCurrentDirectoryA") {
        write_guest_str(arg(1), g_base_dir, arg(0));
        ret_std(2, (uint32_t)g_base_dir.size()); return;
    }
    if (fn == "SetCurrentDirectoryA") { ret_std(1, 1); return; }
    if (fn == "GetFullPathNameA") {
        std::string s = read_guest_str(arg(0));
        write_guest_str(arg(2), s, arg(1));
        if (arg(3)) cpu.w32(arg(3), arg(2));
        ret_std(4, (uint32_t)s.size()); return;
    }
    if (fn == "GetDriveTypeA") { ret_std(1, 3); return; } // DRIVE_FIXED
    if (fn == "GetEnvironmentStrings") { ret_std(0, g_env_va); return; }
    if (fn == "GetEnvironmentStringsW") { ret_std(0, g_envw_va); return; }
    if (fn == "FreeEnvironmentStringsA" || fn == "FreeEnvironmentStringsW") { ret_std(1, 1); return; }
    if (fn == "GetEnvironmentVariableA") { ret_std(3, 0); return; }
    if (fn == "SetEnvironmentVariableA") { ret_std(2, 1); return; }
    if (fn == "GetACP" || fn == "GetOEMCP") { ret_std(0, 1252); return; }
    if (fn == "GetCPInfo") {
        uint32_t p = arg(1);
        if (p) { std::memset(cpu.mem + p, 0, 20); cpu.w32(p, 1); cpu.w8(p+4, '?'); }
        ret_std(2, 1); return;
    }
    if (fn == "GetStdHandle") { ret_std(1, arg(0)); return; }
    if (fn == "SetStdHandle") { ret_std(2, 1); return; }
    if (fn == "GetFileType") { ret_std(1, 1); return; } // FILE_TYPE_DISK
    if (fn == "SetHandleCount") { ret_std(1, arg(0)); return; }
    if (fn == "GetCurrentProcess") { ret_std(0, 0xFFFFFFFFu); return; }
    if (fn == "GetCurrentThreadId") { ret_std(0, 1); return; }
    if (fn == "GetLastError") { ret_std(0, g_last_error); return; }
    if (fn == "SetLastError") { g_last_error = arg(0); ret_std(1, 0); return; }
    if (fn == "TlsAlloc") { ret_std(0, g_next_tls < 64 ? g_next_tls++ : 0xFFFFFFFFu); return; }
    if (fn == "TlsGetValue") { uint32_t i = arg(0); ret_std(1, i < 64 ? g_tls_slots[i] : 0); return; }
    if (fn == "TlsSetValue") { uint32_t i = arg(0); if (i < 64) g_tls_slots[i] = arg(1); ret_std(2, 1); return; }
    if (fn == "InitializeCriticalSection" || fn == "DeleteCriticalSection" ||
        fn == "EnterCriticalSection" || fn == "LeaveCriticalSection") { ret_std(1, 0); return; }
    if (fn == "CreateMutexA") { ret_std(3, 0x2000u); return; }
    if (fn == "ReleaseMutex") { ret_std(1, 1); return; }
    if (fn == "WaitForSingleObject") { pump_events_and_timers(); ret_std(2, 0); return; }
    if (fn == "InterlockedIncrement") { uint32_t p = arg(0); uint32_t v = cpu.r32(p) + 1; cpu.w32(p, v); ret_std(1, v); return; }
    if (fn == "InterlockedDecrement") { uint32_t p = arg(0); uint32_t v = cpu.r32(p) - 1; cpu.w32(p, v); ret_std(1, v); return; }
    if (fn == "HeapCreate") { ret_std(3, 0x3000u); return; }
    if (fn == "HeapDestroy") { ret_std(1, 1); return; }
    if (fn == "HeapAlloc") { ret_std(3, guest_alloc(arg(2), (arg(1) & 8u) != 0)); return; }
    if (fn == "HeapReAlloc") { ret_std(4, guest_realloc(arg(2), arg(3), (arg(1) & 8u) != 0)); return; }
    if (fn == "HeapFree") { guest_free(arg(2)); ret_std(3, 1); return; }
    if (fn == "HeapSize") {
        uint32_t p = arg(2);
        uint32_t sz = (p >= g_heap_base + 16u && p < g_heap_end && cpu.r32(p - 4) == kAllocMagic && cpu.r32(p - 8) > 48u)
                      ? (cpu.r32(p - 8) - 48u) : 0u;
        ret_std(3, sz); return;
    }
    if (fn == "VirtualAlloc") {
        uint32_t lpAddr = arg(0), dwSize = arg(1), flType = arg(2);
        constexpr uint32_t kMemCommit  = 0x1000u;
        constexpr uint32_t kMemReserve = 0x2000u;
        // Committing pages inside an already-reserved region (MSVC CRT Small-Block Heap)
        // Do NOT zero here: Win32 MEM_COMMIT on already-committed pages preserves contents;
        // zeroing is handled on MEM_DECOMMIT in VirtualFree (and initial reservation is already zeroed).
        if (lpAddr != 0 && (flType & kMemCommit) && !(flType & kMemReserve)) {
            if (lpAddr >= g_heap_base && lpAddr < g_heap_end && dwSize <= g_heap_end - lpAddr) {
                ret_std(4, lpAddr);
                return;
            }
            ret_std(4, 0);
            return;
        }
        // New region reservation/allocation: 64 KB aligned (Win32 allocation granularity)
        uint32_t alloc_sz = (dwSize == 0) ? 0x1000u : ((dwSize + 0xFFFu) & ~0xFFFu);
        if (alloc_sz > 0x3F000000u) { ret_std(4, 0); return; }
        uint32_t raw = guest_alloc(alloc_sz + 0x10000u, true);
        if (!raw) { ret_std(4, 0); return; }
        uint32_t aligned = (raw + 0xFFFFu) & ~0xFFFFu;
        g_valloc_regions[aligned] = {raw, alloc_sz};
        ret_std(4, aligned);
        return;
    }
    if (fn == "VirtualFree") {
        uint32_t lpAddr = arg(0), dwSize = arg(1), dwFreeType = arg(2);
        constexpr uint32_t kMemDecommit = 0x4000u;
        constexpr uint32_t kMemRelease  = 0x8000u;
        if (dwFreeType & kMemRelease) {
            auto it = g_valloc_regions.find(lpAddr);
            if (it != g_valloc_regions.end()) {
                uint32_t raw = it->second.first;
                g_valloc_regions.erase(it);
                guest_free(raw);
            } else {
                guest_free(lpAddr);
            }
        } else if (dwFreeType & kMemDecommit) {
            // MEM_DECOMMIT (0x4000): zero decommitted pages while keeping the reserved region intact
            if (lpAddr >= g_heap_base && lpAddr < g_heap_end && dwSize > 0 && dwSize <= g_heap_end - lpAddr) {
                std::memset(cpu.mem + lpAddr, 0, dwSize);
            }
        }
        ret_std(3, 1);
        return;
    }
    if (fn == "Sleep") {
        uint32_t ms = arg(0);
        pump_events_and_timers();
        if (ms > 0) SDL_Delay(ms > 30 ? 30 : ms);
        ret_std(1, 0); return;
    }
    if (fn == "CreateFileA") {
        std::string p = read_guest_str(arg(0));
        uint32_t access = arg(1);
        uint32_t disp = arg(4);
        bool want_write = (access & 0x40000000u) != 0 || disp == 2 || disp == 1 || disp == 5;
        uint32_t h = open_host_file(p, want_write, disp);
        if (h == 0xFFFFFFFFu) g_last_error = 2;
        ret_std(7, h); return;
    }
    if (fn == "ReadFile") {
        uint32_t h = arg(0), buf = arg(1), n = arg(2), out_n = arg(3);
        auto it = g_files.find(h);
        if (it == g_files.end()) { if (out_n) cpu.w32(out_n, 0); ret_std(5, 0); return; }
        FileHandle& fh = it->second;
        uint32_t got = 0;
        if (fh.is_mem) {
            size_t avail = fh.mem_pos < fh.mem_buf.size() ? fh.mem_buf.size() - fh.mem_pos : 0;
            got = (uint32_t)std::min((size_t)n, avail);
            if (got > 0 && buf + got <= cpu.mem_size) {
                std::memcpy(cpu.mem + buf, fh.mem_buf.data() + fh.mem_pos, got);
                fh.mem_pos += got;
            }
        } else if (fh.fp && buf + n <= cpu.mem_size) {
            got = (uint32_t)std::fread(cpu.mem + buf, 1, n, fh.fp);
        }
        if (out_n) cpu.w32(out_n, got);
        ret_std(5, 1); return;
    }
    if (fn == "WriteFile") {
        uint32_t h = arg(0), buf = arg(1), n = arg(2), out_n = arg(3);
        if (h == 0xFFFFFFF5u || h == 0xFFFFFFF4u) { // stdout/stderr
            if (out_n) cpu.w32(out_n, n);
            ret_std(5, 1); return;
        }
        auto it = g_files.find(h);
        if (it == g_files.end() || !it->second.fp) { if (out_n) cpu.w32(out_n, 0); ret_std(5, 0); return; }
        uint32_t wr = 0;
        if (buf + n <= cpu.mem_size) wr = (uint32_t)std::fwrite(cpu.mem + buf, 1, n, it->second.fp);
        if (out_n) cpu.w32(out_n, wr);
        ret_std(5, 1); return;
    }
    if (fn == "SetFilePointer") {
        uint32_t h = arg(0); int32_t dist = (int32_t)arg(1); uint32_t method = arg(3);
        auto it = g_files.find(h);
        if (it == g_files.end()) { ret_std(4, 0xFFFFFFFFu); return; }
        FileHandle& fh = it->second;
        if (fh.is_mem) {
            int64_t np = (method == 0) ? dist : ((method == 1) ? (int64_t)fh.mem_pos + dist : (int64_t)fh.mem_buf.size() + dist);
            if (np < 0) np = 0;
            fh.mem_pos = (size_t)np;
            ret_std(4, (uint32_t)fh.mem_pos); return;
        }
        int whence = (method == 0) ? SEEK_SET : ((method == 1) ? SEEK_CUR : SEEK_END);
        std::fseek(fh.fp, dist, whence);
        ret_std(4, (uint32_t)std::ftell(fh.fp)); return;
    }
    if (fn == "SetEndOfFile" || fn == "FlushFileBuffers") {
        auto it = g_files.find(arg(0));
        if (it != g_files.end() && it->second.fp) std::fflush(it->second.fp);
        ret_std(1, 1); return;
    }
    if (fn == "CloseHandle") {
        auto it = g_files.find(arg(0));
        if (it != g_files.end()) {
            if (it->second.fp) std::fclose(it->second.fp);
            g_files.erase(it);
        }
        ret_std(1, 1); return;
    }
    if (fn == "DeleteFileA") {
        std::string p = resolve_path(read_guest_str(arg(0)), true);
        int ok = (std::remove(p.c_str()) == 0) ? 1 : 0;
        ret_std(1, (uint32_t)ok); return;
    }
    if (fn == "GetLocalTime" || fn == "GetSystemTime") {
        uint32_t p = arg(0);
        std::time_t t = std::time(nullptr);
        std::tm* tm = std::localtime(&t);
        if (p && tm) {
            cpu.w16(p+0, (uint16_t)(tm->tm_year + 1900)); cpu.w16(p+2, (uint16_t)(tm->tm_mon + 1));
            cpu.w16(p+4, (uint16_t)tm->tm_wday); cpu.w16(p+6, (uint16_t)tm->tm_mday);
            cpu.w16(p+8, (uint16_t)tm->tm_hour); cpu.w16(p+10, (uint16_t)tm->tm_min);
            cpu.w16(p+12, (uint16_t)tm->tm_sec); cpu.w16(p+14, 0);
        }
        ret_std(1, 0); return;
    }
    if (fn == "GetTimeZoneInformation") { ret_std(1, 0); return; }
    if (fn == "MultiByteToWideChar") {
        uint32_t src = arg(2); int slen = (int)arg(3); uint32_t dst = arg(4); int dlen = (int)arg(5);
        std::string s = (slen < 0) ? read_guest_str(src) : read_guest_str(src, (size_t)slen);
        int need = (int)s.size() + (slen < 0 ? 1 : 0);
        if (dst && dlen > 0) {
            int cp = std::min(need, dlen);
            for (int i = 0; i < cp; i++) cpu.w16(dst + (uint32_t)i*2u, i < (int)s.size() ? (uint8_t)s[i] : 0);
            ret_std(6, (uint32_t)cp); return;
        }
        ret_std(6, (uint32_t)need); return;
    }
    if (fn == "WideCharToMultiByte") {
        uint32_t src = arg(2); int slen = (int)arg(3); uint32_t dst = arg(4); int dlen = (int)arg(5);
        int cnt = 0;
        while ((slen < 0 && cpu.r16(src + (uint32_t)cnt*2u) != 0) || (slen >= 0 && cnt < slen)) cnt++;
        int need = cnt + (slen < 0 ? 1 : 0);
        if (dst && dlen > 0) {
            int cp = std::min(need, dlen);
            for (int i = 0; i < cp; i++) cpu.w8(dst + (uint32_t)i, (uint8_t)cpu.r16(src + (uint32_t)i*2u));
            ret_std(8, (uint32_t)cp); return;
        }
        ret_std(8, (uint32_t)need); return;
    }
    if (fn == "CompareStringA" || fn == "CompareStringW") { ret_std(6, 2); return; }
    if (fn == "LCMapStringA" || fn == "LCMapStringW") { ret_std(6, 0); return; }
    if (fn == "GetStringTypeA") { ret_std(5, 1); return; }
    if (fn == "GetStringTypeW") { ret_std(4, 1); return; }
    if (fn == "LoadLibraryA") {
        std::string dll = to_lower_str(read_guest_str(arg(0)));
        if (dll.find("bass") != std::string::npos) { ret_std(1, 0x55BA5500u); return; }
        ret_std(1, 0x55000000u); return;
    }
    if (fn == "FreeLibrary") { ret_std(1, 1); return; }
    if (fn == "GetProcAddress") {
        std::string name = read_guest_str(arg(1));
        ret_std(2, reg_thunk("DYN_" + name)); return;
    }
    if (fn == "CreateThread") { ret_std(6, 0u); return; } // Force synchronous single-threaded fallback (prevents preload thread deadlock!)
    if (fn == "ResumeThread") { ret_std(1, 0); return; }
    if (fn == "ExitThread" || fn == "ExitProcess" || fn == "TerminateProcess") {
        dbme_log("[DBME2008-NX] %s(code=%u)\n", fn.c_str(), arg(0));
        hle_clean_exit((int)arg(0));
    }
    if (fn == "RaiseException" || fn == "RtlUnwind") { ret_std(4, 0); return; }
    if (fn == "UnhandledExceptionFilter") { ret_std(1, 1); return; }

    // ---------------- USER32 & WINMM ----------------
    if (fn == "MessageBoxA") {
        std::string text = read_guest_str(arg(1));
        std::string cap  = read_guest_str(arg(2));
        dbme_log("[DBME2008-NX] MessageBoxA [%s]: %s\n", cap.c_str(), text.c_str());
        SwitchOverlay::show_error_screen(g_ren, cap.c_str(), text.c_str());
        {
            SDL_Event ev;
            while (true) {
#ifdef __SWITCH__
                if (!appletMainLoop()) break;
#endif
                while (SDL_PollEvent(&ev)) {
                    if (ev.type == SDL_QUIT || ev.type == SDL_KEYDOWN || ev.type == SDL_CONTROLLERBUTTONDOWN) goto done_mb;
                }
                SDL_Delay(16);
            }
        }
done_mb:
        ret_std(4, 1); return;
    }
    if (fn == "SetWindowLongA") { ret_std(3, 0x11111111u); return; }
    if (fn == "DYN_IsProcessorFeaturePresent") { ret_std(1, 0); return; }
    if (fn == "CallWindowProcA") { ret_std(5, 0); return; }
    if (fn == "mciSendCommandA") { ret_std(4, 0); return; }

    if (fn == "DYN_winampGetInModule2") {
        static uint32_t s_inmod = 0;
        if (!s_inmod) {
            s_inmod = guest_alloc(128, true);
            uint32_t desc = guest_alloc(32, true);
            write_guest_str(desc, "DBME2008-NX BGM", 32);
            uint32_t exts = guest_alloc(64, true);
            static const char kExts[] = "MP3;OGG\0Audio Files\0\0";
            std::memcpy(cpu.mem + exts, kExts, sizeof(kExts));
            cpu.w32(s_inmod + 0x00, 0x100u); // version
            cpu.w32(s_inmod + 0x04, desc);
            cpu.w32(s_inmod + 0x08, 0x12345678u); // hMainWindow
            cpu.w32(s_inmod + 0x0C, 0x55000000u); // hDllInstance
            cpu.w32(s_inmod + 0x10, exts);
            cpu.w32(s_inmod + 0x14, 1); // is_seekable
            cpu.w32(s_inmod + 0x18, 1); // UsesOutputPlug
            cpu.w32(s_inmod + 0x1C, reg_thunk("WA_NOOP"));      // Config
            cpu.w32(s_inmod + 0x20, reg_thunk("WA_NOOP"));      // About
            cpu.w32(s_inmod + 0x24, reg_thunk("WA_NOOP"));      // Init
            cpu.w32(s_inmod + 0x28, reg_thunk("WA_NOOP"));      // Quit
            cpu.w32(s_inmod + 0x2C, reg_thunk("WA_NOOP"));      // GetFileInfo
            cpu.w32(s_inmod + 0x30, reg_thunk("WA_NOOP"));      // InfoBox
            cpu.w32(s_inmod + 0x34, reg_thunk("WA_IsOurFile")); // IsOurFile
            cpu.w32(s_inmod + 0x38, reg_thunk("WA_Play"));      // Play
            cpu.w32(s_inmod + 0x3C, reg_thunk("WA_Pause"));     // Pause
            cpu.w32(s_inmod + 0x40, reg_thunk("WA_UnPause"));   // UnPause
            cpu.w32(s_inmod + 0x44, reg_thunk("WA_IsPaused"));  // IsPaused
            cpu.w32(s_inmod + 0x48, reg_thunk("WA_Stop"));      // Stop
            cpu.w32(s_inmod + 0x4C, reg_thunk("WA_GetLength")); // GetLength
            cpu.w32(s_inmod + 0x50, reg_thunk("WA_GetOutTime"));// GetOutputTime
            cpu.w32(s_inmod + 0x54, reg_thunk("WA_NOOP"));      // SetOutputTime
            cpu.w32(s_inmod + 0x58, reg_thunk("WA_SetVolume")); // SetVolume
            cpu.w32(s_inmod + 0x5C, reg_thunk("WA_NOOP"));      // SetPan
        }
        ret_cdecl(s_inmod); return;
    }
    if (fn == "WA_NOOP") { ret_cdecl(0); return; }
    if (fn == "WA_IsOurFile") {
        std::string p = to_lower_str(read_guest_str(arg(0)));
        bool ok = (p.find(".mp3") != std::string::npos || p.find(".ogg") != std::string::npos);
        ret_cdecl(ok ? 1 : 0); return;
    }
    if (fn == "WA_Play") {
        std::string raw = read_guest_str(arg(0));
        std::string real = resolve_path(raw);
        std::string low = real; for (char& c : low) c = (char)std::tolower((unsigned char)c);
        if (low.find("select.") != std::string::npos || low.find("title.") != std::string::npos) {
            uint32_t now_ms = SDL_GetTicks();
            if (g_overlay.last_stage_load_ms == 0 || (now_ms - g_overlay.last_stage_load_ms) > 12000u) {
                g_overlay.reset_match_chars();
            }
        }
        BGMPlayer::instance().play(real, true);
        ret_cdecl(0); return;
    }
    if (fn == "WA_Stop") { BGMPlayer::instance().stop(); ret_cdecl(0); return; }
    if (fn == "WA_Pause") { BGMPlayer::instance().set_paused(true); ret_cdecl(0); return; }
    if (fn == "WA_UnPause") { BGMPlayer::instance().set_paused(false); ret_cdecl(0); return; }
    if (fn == "WA_IsPaused") { ret_cdecl(0); return; }
    if (fn == "WA_GetLength") { ret_cdecl(180000); return; }
    if (fn == "WA_GetOutTime") { ret_cdecl(1000); return; }
    if (fn == "WA_SetVolume") { BGMPlayer::instance().set_volume(((int)arg(0) * g_overlay.bgm_volume) / 255); ret_cdecl(0); return; }

    // ---------------- BASS.DLL Dynamic BGM Thunks ----------------
    if (fn == "DYN_BASS_Init") { ret_std(5, 1); return; }
    if (fn == "DYN_BASS_Free" || fn == "DYN_BASS_Start" || fn == "DYN_BASS_Stop") { ret_std(0, 1); return; }
    if (fn == "DYN_BASS_SetVolume" || fn == "DYN_BASS_Pause") { ret_std(1, 1); return; }
    if (fn == "DYN_BASS_StreamCreateFile") {
        std::string p = resolve_path(read_guest_str(arg(1)));
        std::string low = p; for (char& c : low) c = (char)std::tolower((unsigned char)c);
        if (low.find("select.") != std::string::npos || low.find("title.") != std::string::npos) {
            uint32_t now_ms = SDL_GetTicks();
            if (g_overlay.last_stage_load_ms == 0 || (now_ms - g_overlay.last_stage_load_ms) > 12000u) {
                g_overlay.reset_match_chars();
            }
        }
        bool loop = (arg(4) & 4u) != 0;
        if (BGMPlayer::instance().play(p, loop)) { ret_std(5, 0x77000001u); return; }
        ret_std(5, 0); return;
    }
    if (fn == "DYN_BASS_StreamPlay" || fn == "DYN_BASS_ChannelPlay") { ret_std(3, 1); return; }
    if (fn == "DYN_BASS_StreamFree" || fn == "DYN_BASS_ChannelStop") { BGMPlayer::instance().stop(); ret_std(1, 1); return; }
    if (fn == "DYN_BASS_ChannelPause") { BGMPlayer::instance().set_paused(true); ret_std(1, 1); return; }
    if (fn == "DYN_BASS_ChannelResume") { BGMPlayer::instance().set_paused(false); ret_std(1, 1); return; }
    if (fn == "DYN_BASS_ChannelSetAttributes") { ret_std(4, 1); return; }
    if (fn == "DYN_BASS_ChannelIsActive") { ret_std(1, 1); return; }
    if (fn.rfind("DYN_BASS_", 0) == 0) { ret_std(1, 1); return; }

    // ---------------- ZLIB (cdecl!) ----------------
    if (fn == "crc32") {
        uint32_t crc = arg(0), buf = arg(1), len = arg(2);
        if (!buf) { ret_cdecl((uint32_t)crc32(0, nullptr, 0)); return; }
        uint32_t res = (buf + len <= cpu.mem_size) ? (uint32_t)crc32(crc, cpu.mem + buf, len) : crc;
        ret_cdecl(res); return;
    }
    if (fn == "inflateInit2_") {
        uint32_t zs_va = arg(0); int wbits = (int)arg(1);
        z_stream zs{};
        int r = inflateInit2(&zs, wbits);
        g_zstreams[zs_va] = zs;
        ret_cdecl((uint32_t)r); return;
    }
    if (fn == "inflate") {
        uint32_t zs_va = arg(0); int flush = (int)arg(1);
        auto it = g_zstreams.find(zs_va);
        if (it == g_zstreams.end()) { ret_cdecl((uint32_t)Z_STREAM_ERROR); return; }
        z_stream& zs = it->second;
        uint32_t ni = cpu.r32(zs_va + 0), ai = cpu.r32(zs_va + 4);
        uint32_t no = cpu.r32(zs_va + 12), ao = cpu.r32(zs_va + 16);
        zs.next_in = (ni < cpu.mem_size) ? cpu.mem + ni : nullptr;
        zs.avail_in = ai;
        zs.next_out = (no < cpu.mem_size) ? cpu.mem + no : nullptr;
        zs.avail_out = ao;
        int r = inflate(&zs, flush);
        cpu.w32(zs_va + 0, zs.next_in ? (uint32_t)(zs.next_in - cpu.mem) : ni);
        cpu.w32(zs_va + 4, zs.avail_in);
        cpu.w32(zs_va + 8, (uint32_t)zs.total_in);
        cpu.w32(zs_va + 12, zs.next_out ? (uint32_t)(zs.next_out - cpu.mem) : no);
        cpu.w32(zs_va + 16, zs.avail_out);
        cpu.w32(zs_va + 20, (uint32_t)zs.total_out);
        ret_cdecl((uint32_t)r); return;
    }
    if (fn == "inflateEnd") {
        uint32_t zs_va = arg(0);
        auto it = g_zstreams.find(zs_va);
        int r = Z_OK;
        if (it != g_zstreams.end()) { r = inflateEnd(&it->second); g_zstreams.erase(it); }
        ret_cdecl((uint32_t)r); return;
    }

    // ---------------- ALLEGRO 4.0 (cdecl!) ----------------
    if (fn == "_WinMain") {
        // Allegro _WinMain(void* main_fn, hInst, hPrev, cmdline, show) -> calls main_fn(argc, argv)
        uint32_t main_va = arg(0);
        uint32_t argv_va = guest_alloc(16, true);
        uint32_t arg0_va = guest_alloc(64, true);
        write_guest_str(arg0_va, "DBME2008.exe", 64);
        cpu.w32(argv_va, arg0_va);
        cpu.push32(argv_va);
        cpu.push32(1);
        cpu.push32(0xDEAD0003u);
        dispatch_call(cpu, main_va);
        cpu.esp += 8;
        ret_cdecl(cpu.eax); return;
    }
    if (fn == "install_allegro" || fn == "allegro_exit" || fn == "install_timer" || fn == "remove_timer" ||
        fn == "install_keyboard" || fn == "remove_keyboard" || fn == "set_keyboard_rate" || fn == "set_leds" ||
        fn == "install_joystick" || fn == "remove_joystick" || fn == "poll_joystick" ||
        fn == "install_sound" || fn == "remove_sound" || fn == "reserve_voices" ||
        fn == "set_display_switch_mode" || fn == "set_display_switch_callback" || fn == "remove_display_switch_callback" ||
        fn == "override_config_data" || fn == "register_datafile_object" || fn == "lock_sample" ||
        fn == "save_pcx" || fn == "stop_midi" || fn == "destroy_midi" || fn == "midi_pause" ||
        fn == "midi_resume" || fn == "midi_seek" || fn == "play_midi" || fn == "play_looped_midi") {
        if (fn == "install_keyboard") pump_events_and_timers();
        ret_cdecl(0); return;
    }
    if (fn == "set_volume") {
        int dv = (int)arg(0);
        if (dv >= 0) g_digi_vol = std::clamp(dv, 0, 255);
        ret_cdecl(0); return;
    }
    if (fn == "detect_digi_driver" || fn == "detect_midi_driver") { ret_cdecl(32); return; }
    if (fn == "get_dx_ver") { ret_cdecl(0x0700u); return; }
    if (fn == "win_get_window") { ret_cdecl(0x12345678u); return; }
    if (fn == "load_midi") { ret_cdecl(0); return; }
    if (fn == "set_color_depth") { g_color_depth = (int)arg(0); ret_cdecl(0); return; }
    if (fn == "set_gfx_mode") {
        int card = (int)arg(0), w = (int)arg(1), h = (int)arg(2);
        if (card == 0 /*GFX_TEXT*/ || w <= 0 || h <= 0) { ret_cdecl(0); return; }
        g_screen_bmp_va = alloc_alleg_bitmap(w, h, g_color_depth);
        cpu.w32(g_alleg_screen_ptr_va, g_screen_bmp_va);
        dbme_log("[DBME2008-NX] set_gfx_mode(%dx%dx%d) OK\n", w, h, g_color_depth);
        ret_cdecl(0); return;
    }
    if (fn == "create_bitmap_ex") { ret_cdecl(alloc_alleg_bitmap((int)arg(1), (int)arg(2), (int)arg(0))); return; }
    if (fn == "create_video_bitmap") { ret_cdecl(alloc_alleg_bitmap((int)arg(0), (int)arg(1), g_color_depth)); return; }
    if (fn == "destroy_bitmap") {
        uint32_t bmp = arg(0);
        if (bmp && bmp != g_screen_bmp_va) { guest_free(cpu.r32(bmp + 0x28)); guest_free(bmp); }
        ret_cdecl(0); return;
    }
    if (fn == "clear_bitmap") {
        uint32_t bmp = arg(0);
        if (bmp) {
            int w = (int)cpu.r32(bmp+0), h = (int)cpu.r32(bmp+4);
            uint32_t bpp = cpu.r32(bmp+0x30); if (!bpp) bpp = 2;
            uint32_t pix = cpu.r32(bmp+0x28);
            if (pix && pix + (uint32_t)(w*h*bpp) <= cpu.mem_size) std::memset(cpu.mem + pix, 0, (size_t)(w*h*bpp));
        }
        ret_cdecl(0); return;
    }
    if (fn == "set_clip") {
        uint32_t bmp = arg(0);
        if (bmp) {
            cpu.w32(bmp+0x0C, arg(1)); cpu.w32(bmp+0x14, arg(2));
            cpu.w32(bmp+0x10, arg(3) + 1); cpu.w32(bmp+0x18, arg(4) + 1);
        }
        ret_cdecl(0); return;
    }
    if (fn == "blit") {
        alleg_blit(arg(0), arg(1), (int)arg(2), (int)arg(3), (int)arg(4), (int)arg(5), (int)arg(6), (int)arg(7));
        ret_cdecl(0); return;
    }
    if (fn == "stretch_blit") {
        alleg_stretch_blit(arg(0), arg(1), (int)arg(2), (int)arg(3), (int)arg(4), (int)arg(5), (int)arg(6), (int)arg(7), (int)arg(8), (int)arg(9));
        ret_cdecl(0); return;
    }
    if (fn == "show_video_bitmap") { present_bitmap(arg(0)); pump_events_and_timers(); ret_cdecl(0); return; }
    if (fn == "vsync") {
        pump_events_and_timers();
        ret_cdecl(0); return;
    }
    if (fn == "rest") {
        uint32_t ms = arg(0);
        pump_events_and_timers();
        if (ms > 0) SDL_Delay(ms > 20 ? 20 : ms);
        ret_cdecl(0); return;
    }
    if (fn == "rect") { ret_cdecl(0); return; }
    if (fn == "makecol") {
        uint32_t r = arg(0) & 0xFFu, g = arg(1) & 0xFFu, b = arg(2) & 0xFFu;
        uint32_t c = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
        ret_cdecl(c); return;
    }
    if (fn == "install_int_ex") {
        uint32_t proc = arg(0), speed = arg(1);
        double ms = (double)speed / 1193.181;
        if (ms < 1.0) ms = 1.0;
        for (auto& t : g_timers) {
            if (t.proc_va == proc) { t.interval_ms = ms; ret_cdecl(0); return; }
        }
        g_timers.push_back({proc, ms, 0.0});
        ret_cdecl(0); return;
    }
    if (fn == "remove_int") {
        uint32_t proc = arg(0);
        g_timers.erase(std::remove_if(g_timers.begin(), g_timers.end(),
            [&](const AllegTimer& t){ return t.proc_va == proc; }), g_timers.end());
        ret_cdecl(0); return;
    }

    // Allegro SFX Voices & Samples
    // SAMPLE struct: 0x00: bits, 0x04: stereo, 0x08: freq, 0x0C: priority, 0x10: len, 0x14: loop_start, 0x18: loop_end, 0x1C: param, 0x20: void* data
    if (fn == "create_sample") {
        int bits = (int)arg(0), stereo = (int)arg(1), freq = (int)arg(2), len = (int)arg(3);
        uint32_t smp = guest_alloc(0x28, true);
        uint32_t dsz = (uint32_t)(std::max(len, 1) * (bits <= 8 ? 1 : 2) * (stereo ? 2 : 1));
        uint32_t dat = guest_alloc(dsz, true);
        cpu.w32(smp + 0x00, (uint32_t)bits);
        cpu.w32(smp + 0x04, (uint32_t)stereo);
        cpu.w32(smp + 0x08, (uint32_t)(freq > 0 ? freq : 22050));
        cpu.w32(smp + 0x0C, 128);
        cpu.w32(smp + 0x10, (uint32_t)len);
        cpu.w32(smp + 0x18, (uint32_t)len);
        cpu.w32(smp + 0x20, dat);
        ret_cdecl(smp); return;
    }
    if (fn == "destroy_sample") {
        uint32_t smp = arg(0);
        if (smp) {
            std::lock_guard<std::mutex> lk(g_sfx_mtx);
            for (int i = 0; i < 64; i++) if (g_voices[i].sample_va == smp) { g_voices[i].playing = false; g_voices[i].sample_va = 0; g_voices[i].data_va = 0; }
            guest_free(cpu.r32(smp + 0x20));
            guest_free(smp);
        }
        ret_cdecl(0); return;
    }
    if (fn == "allocate_voice") {
        uint32_t smp = arg(0);
        std::lock_guard<std::mutex> lk(g_sfx_mtx);
        for (int i = 0; i < 64; i++) {
            if (!g_voices[i].allocated) {
                Voice& vc = g_voices[i];
                vc = Voice{};
                vc.allocated = true; vc.sample_va = smp;
                if (smp) {
                    vc.bits = (int)cpu.r32(smp + 0x00);
                    vc.stereo = (int)cpu.r32(smp + 0x04);
                    vc.freq = (int)cpu.r32(smp + 0x08);
                    vc.len = cpu.r32(smp + 0x10);
                    vc.data_va = cpu.r32(smp + 0x20);
                }
                ret_cdecl((uint32_t)i); return;
            }
        }
        ret_cdecl(0xFFFFFFFFu); return;
    }
    if (fn == "reallocate_voice") {
        int v = (int)arg(0); uint32_t smp = arg(1);
        std::lock_guard<std::mutex> lk(g_sfx_mtx);
        if (v >= 0 && v < 64) {
            Voice& vc = g_voices[v];
            vc.playing = false; vc.pos = 0; vc.sample_va = smp;
            if (smp) {
                vc.bits = (int)cpu.r32(smp + 0x00); vc.stereo = (int)cpu.r32(smp + 0x04);
                vc.freq = (int)cpu.r32(smp + 0x08); vc.len = cpu.r32(smp + 0x10); vc.data_va = cpu.r32(smp + 0x20);
            }
        }
        ret_cdecl(0); return;
    }
    if (fn == "deallocate_voice") {
        int v = (int)arg(0);
        std::lock_guard<std::mutex> lk(g_sfx_mtx);
        if (v >= 0 && v < 64) g_voices[v] = Voice{};
        ret_cdecl(0); return;
    }
    if (fn == "voice_start") {
        int v = (int)arg(0);
        std::lock_guard<std::mutex> lk(g_sfx_mtx);
        if (v >= 0 && v < 64 && g_voices[v].allocated) g_voices[v].playing = true;
        ret_cdecl(0); return;
    }
    if (fn == "voice_stop") {
        int v = (int)arg(0);
        std::lock_guard<std::mutex> lk(g_sfx_mtx);
        if (v >= 0 && v < 64) g_voices[v].playing = false;
        ret_cdecl(0); return;
    }
    if (fn == "voice_set_volume") { int v=(int)arg(0); std::lock_guard<std::mutex> lk(g_sfx_mtx); if(v>=0&&v<64) g_voices[v].vol=std::clamp((int)arg(1), 0, 255); ret_cdecl(0); return; }
    if (fn == "voice_get_volume") { int v=(int)arg(0); std::lock_guard<std::mutex> lk(g_sfx_mtx); ret_cdecl((v>=0&&v<64)?(uint32_t)g_voices[v].vol:0); return; }
    if (fn == "voice_set_pan") { int v=(int)arg(0); std::lock_guard<std::mutex> lk(g_sfx_mtx); if(v>=0&&v<64) g_voices[v].pan=std::clamp((int)arg(1), 0, 255); ret_cdecl(0); return; }
    if (fn == "voice_get_pan") { int v=(int)arg(0); std::lock_guard<std::mutex> lk(g_sfx_mtx); ret_cdecl((v>=0&&v<64)?(uint32_t)g_voices[v].pan:128); return; }
    if (fn == "voice_set_frequency") { int v=(int)arg(0); std::lock_guard<std::mutex> lk(g_sfx_mtx); if(v>=0&&v<64) g_voices[v].freq=(int)arg(1); ret_cdecl(0); return; }
    if (fn == "voice_get_frequency") { int v=(int)arg(0); std::lock_guard<std::mutex> lk(g_sfx_mtx); ret_cdecl((v>=0&&v<64)?(uint32_t)g_voices[v].freq:22050); return; }
    if (fn == "voice_set_playmode") { int v=(int)arg(0); std::lock_guard<std::mutex> lk(g_sfx_mtx); if(v>=0&&v<64) g_voices[v].loop=(arg(1)&1u)!=0; ret_cdecl(0); return; }
    if (fn == "voice_set_position") { int v=(int)arg(0); std::lock_guard<std::mutex> lk(g_sfx_mtx); if(v>=0&&v<64) g_voices[v].pos=(double)arg(1); ret_cdecl(0); return; }
    if (fn == "voice_get_position") {
        int v = (int)arg(0);
        std::lock_guard<std::mutex> lk(g_sfx_mtx);
        if (v < 0 || v >= 64 || !g_voices[v].playing) { ret_cdecl(0xFFFFFFFFu); return; }
        ret_cdecl((uint32_t)g_voices[v].pos); return;
    }
    if (fn == "voice_check") {
        int v = (int)arg(0);
        std::lock_guard<std::mutex> lk(g_sfx_mtx);
        ret_cdecl((v >= 0 && v < 64 && g_voices[v].playing) ? g_voices[v].sample_va : 0); return;
    }
    if (fn == "play_sample") {
        uint32_t smp = arg(0); int vol = (int)arg(1), pan = (int)arg(2), freq = (int)arg(3), loop = (int)arg(4);
        std::lock_guard<std::mutex> lk(g_sfx_mtx);
        for (int i = 0; i < 64; i++) {
            if (!g_voices[i].playing && !g_voices[i].allocated) {
                Voice& vc = g_voices[i];
                vc = Voice{}; vc.playing = true; vc.loop = (loop != 0); vc.sample_va = smp;
                if (smp) {
                    vc.bits = (int)cpu.r32(smp + 0x00); vc.stereo = (int)cpu.r32(smp + 0x04);
                    int sf = (int)cpu.r32(smp + 0x08);
                    vc.freq = (sf > 0 ? sf : 22050) * (freq > 0 ? freq : 1000) / 1000;
                    vc.len = cpu.r32(smp + 0x10); vc.data_va = cpu.r32(smp + 0x20);
                }
                vc.vol = std::clamp(vol, 0, 255); vc.pan = std::clamp(pan, 0, 255);
                ret_cdecl((uint32_t)i); return;
            }
        }
        ret_cdecl(0xFFFFFFFFu); return;
    }

    // Allegro PACKFILE (uses same RAM-slurped FileHandle!)
    if (fn == "pack_fopen") {
        std::string p = read_guest_str(arg(0));
        std::string m = read_guest_str(arg(1));
        bool wr = (m.find('w') != std::string::npos);
        uint32_t h = open_host_file(p, wr, wr ? 2 : 3);
        if (h == 0xFFFFFFFFu) { ret_cdecl(0); return; }
        uint32_t pf = guest_alloc(64, true);
        cpu.w32(pf + 0x00, h);
        ret_cdecl(pf); return;
    }
    if (fn == "pack_fclose") {
        uint32_t pf = arg(0);
        if (pf) {
            uint32_t h = cpu.r32(pf);
            auto it = g_files.find(h);
            if (it != g_files.end()) { if (it->second.fp) std::fclose(it->second.fp); g_files.erase(it); }
            guest_free(pf);
        }
        ret_cdecl(0); return;
    }
    if (fn == "pack_fread") {
        uint32_t buf = arg(0), n = arg(1), pf = arg(2);
        auto it = g_files.find(cpu.r32(pf));
        if (it == g_files.end()) { ret_cdecl(0); return; }
        FileHandle& fh = it->second;
        uint32_t got = 0;
        if (fh.is_mem) {
            size_t avail = fh.mem_pos < fh.mem_buf.size() ? fh.mem_buf.size() - fh.mem_pos : 0;
            got = (uint32_t)std::min((size_t)n, avail);
            if (got > 0 && buf + got <= cpu.mem_size) { std::memcpy(cpu.mem + buf, fh.mem_buf.data() + fh.mem_pos, got); fh.mem_pos += got; }
        } else if (fh.fp && buf + n <= cpu.mem_size) {
            got = (uint32_t)std::fread(cpu.mem + buf, 1, n, fh.fp);
        }
        ret_cdecl(got); return;
    }
    if (fn == "pack_fwrite") {
        uint32_t buf = arg(0), n = arg(1), pf = arg(2);
        auto it = g_files.find(cpu.r32(pf));
        if (it == g_files.end() || !it->second.fp) { ret_cdecl(0); return; }
        uint32_t wr = (buf + n <= cpu.mem_size) ? (uint32_t)std::fwrite(cpu.mem + buf, 1, n, it->second.fp) : 0;
        ret_cdecl(wr); return;
    }
    if (fn == "pack_fseek") {
        uint32_t pf = arg(0); int32_t off = (int32_t)arg(1);
        auto it = g_files.find(cpu.r32(pf));
        if (it == g_files.end()) { ret_cdecl(0xFFFFFFFFu); return; }
        FileHandle& fh = it->second;
        if (fh.is_mem) { fh.mem_pos = (size_t)std::max<int64_t>(0, (int64_t)fh.mem_pos + off); ret_cdecl(0); return; }
        std::fseek(fh.fp, off, SEEK_CUR);
        ret_cdecl(0); return;
    }
    if (fn == "_sort_out_getc") {
        uint32_t pf = arg(0);
        auto it = g_files.find(cpu.r32(pf));
        if (it == g_files.end()) { ret_cdecl(0xFFFFFFFFu); return; }
        FileHandle& fh = it->second;
        if (fh.is_mem) {
            if (fh.mem_pos < fh.mem_buf.size()) { ret_cdecl(fh.mem_buf[fh.mem_pos++]); return; }
            ret_cdecl(0xFFFFFFFFu); return;
        }
        int c = fh.fp ? std::fgetc(fh.fp) : EOF;
        ret_cdecl(c == EOF ? 0xFFFFFFFFu : (uint32_t)c); return;
    }
    if (fn == "_sort_out_putc") {
        int c = (int)arg(0); uint32_t pf = arg(1);
        auto it = g_files.find(cpu.r32(pf));
        if (it != g_files.end() && it->second.fp) std::fputc(c, it->second.fp);
        ret_cdecl((uint32_t)c); return;
    }

    // Allegro GFX_VTABLE thunks
    if (fn == "VTABLE_NOOP") { ret_cdecl(0); return; }
    if (fn == "VTABLE_BLIT") {
        alleg_blit(arg(0), arg(1), (int)arg(2), (int)arg(3), (int)arg(4), (int)arg(5), (int)arg(6), (int)arg(7));
        ret_cdecl(0); return;
    }
    if (fn == "VTABLE_CLEAR_TO_COLOR") {
        uint32_t bmp = arg(0); uint32_t col = arg(1);
        if (bmp) {
            int w = (int)cpu.r32(bmp+0), h = (int)cpu.r32(bmp+4);
            uint32_t bpp = cpu.r32(bmp+0x30); if (!bpp) bpp = 2;
            if (w > 0 && h > 0 && h <= 2048) {
                for (int y = 0; y < h; y++) {
                    uint32_t ln = cpu.r32(bmp + 0x40 + (uint32_t)y * 4u);
                    if (!ln || ln + (uint32_t)w * bpp > cpu.mem_size) continue;
                    if (bpp == 2) {
                        uint16_t* p = (uint16_t*)(cpu.mem + ln);
                        uint16_t c16 = (uint16_t)col;
                        for (int x = 0; x < w; x++) p[x] = c16;
                    } else if (bpp == 1) {
                        std::memset(cpu.mem + ln, (int)(col & 0xFFu), (size_t)w);
                    } else if (bpp == 4) {
                        uint32_t* p = (uint32_t*)(cpu.mem + ln);
                        for (int x = 0; x < w; x++) p[x] = col;
                    }
                }
            }
        }
        ret_cdecl(0); return;
    }
    if (fn == "VTABLE_PUTPIXEL") {
        uint32_t bmp = arg(0); int x = (int)arg(1); int y = (int)arg(2); uint32_t col = arg(3);
        if (bmp) {
            int w = (int)cpu.r32(bmp+0), h = (int)cpu.r32(bmp+4);
            if (x >= 0 && x < w && y >= 0 && y < h) {
                uint32_t bpp = cpu.r32(bmp+0x30); if (!bpp) bpp = 2;
                uint32_t ln = cpu.r32(bmp + 0x40 + (uint32_t)y * 4u);
                uint32_t off = ln + (uint32_t)x * bpp;
                if (ln && off + bpp <= cpu.mem_size) {
                    if (bpp == 2) *(uint16_t*)(cpu.mem + off) = (uint16_t)col;
                    else if (bpp == 1) cpu.mem[off] = (uint8_t)col;
                    else if (bpp == 4) *(uint32_t*)(cpu.mem + off) = col;
                }
            }
        }
        ret_cdecl(0); return;
    }

    dbme_log("[DBME2008-NX] Unhandled HLE: %s\n", fn.c_str());
    ret_cdecl(0);
}

void dispatch_call(CPU& cpu, uint32_t target) {
    cpu.loop_ticks = 0;
    if (target >= 0x7F000000u && target < 0x80000000u) {
        auto it = g_thunk_names.find(target);
        if (it != g_thunk_names.end()) { handle_hle(cpu, it->second); return; }
    }
    if (auto fn = lookup_recomp_func(target)) { fn(cpu); return; }
    dbme_log("[DBME2008-NX] Unmapped dispatch_call target=0x%08X ret=0x%08X\n", target, cpu.r32(cpu.esp));
    cpu.esp += 4;
}

// ========================== Init & PE Loader ==========================
bool hle_init(CPU& cpu, const std::string& base_dir) {
    g_cpu = &cpu;
    g_base_dir = base_dir;
    g_log_fp = std::fopen((base_dir + "/dbme2008_nx.log").c_str(), "w");
    dbme_log("[DBME2008-NX v1.2.0] Booting from: %s\n", base_dir.c_str());
#ifdef __SWITCH__
    appletSetCpuBoostMode(ApmCpuBoostMode_FastLoad);
    std::atexit([]() { appletSetCpuBoostMode(ApmCpuBoostMode_Normal); });
#endif

    // Build RGB565 -> ARGB8888 LUT
    for (int i = 0; i < 65536; i++) {
        uint32_t r = ((i >> 11) & 31) * 255 / 31;
        uint32_t g = ((i >> 5)  & 63) * 255 / 63;
        uint32_t b = ( i        & 31) * 255 / 31;
        g_rgb565_lut[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
    }

    // Use physical Nintendo Switch button labels (A=Right, B=Bottom, X=Top, Y=Left)
    SDL_SetHint(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, "1");
    // Init SDL2
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
        dbme_log("[DBME2008-NX] SDL_Init failed: %s\n", SDL_GetError());
        return false;
    }
#ifdef __SWITCH__
    g_win = SDL_CreateWindow("DBME2008-NX", 0, 0, 1280, 720, SDL_WINDOW_FULLSCREEN);
#else
    g_win = SDL_CreateWindow("DBME2008-NX", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1280, 720, 0);
#endif
    g_ren = SDL_CreateRenderer(g_win, -1, SDL_RENDERER_ACCELERATED);
    if (!g_ren) g_ren = SDL_CreateRenderer(g_win, -1, SDL_RENDERER_SOFTWARE);
    SDL_RenderSetLogicalSize(g_ren, 1280, 720);

    // Instant 720p loading screen (no black screen!)
    SwitchOverlay::show_loading_screen(g_ren, "LOADING GAME DATA...");
    g_overlay.load_ini(base_dir);

    for (int i = 0; i < SDL_NumJoysticks(); i++) {
        open_pad_unique(i);
    }

    SDL_AudioSpec want{}, have{};
    want.freq = 44100; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = 1024;
    want.callback = sdl_audio_cb;
    g_aud = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (g_aud) SDL_PauseAudioDevice(g_aud, 0);
    dbme_log("[DBME2008-NX] SDL2 OK: win=%p ren=%p aud=%u pads=%zu\n", (void*)g_win, (void*)g_ren, g_aud, g_pads.size());

    // Allocate guest RAM (1024 MB -> 768 MB -> 512 MB -> 384 MB -> 256 MB -> 192 MB fallback for Switch Applet Mode)
    const uint32_t sizes[] = { 1024u * 1024u * 1024u, 768u * 1024u * 1024u, 512u * 1024u * 1024u, 384u * 1024u * 1024u, 256u * 1024u * 1024u, 192u * 1024u * 1024u };
    for (uint32_t s : sizes) {
        cpu.mem = (uint8_t*)std::malloc(s);
        if (cpu.mem) {
            cpu.mem_size = s;
            std::memset(cpu.mem, 0, 0x02000000u); // Zero PE image + BSS (32 MB)
            std::memset(cpu.mem + s - 0x00400000u, 0, 0x00400000u); // Zero top 4 MB stack
            break;
        }
    }
    if (!cpu.mem) { dbme_log("[DBME2008-NX] OOM allocating guest RAM\n"); return false; }

    g_heap_base = 0x02000000u;
    g_heap_ptr  = 0x02000000u;
    g_heap_end  = cpu.mem_size - 0x00400000u; // reserve top 4 MB for stack

    // Load DBME2008.exe (try romfs first on Switch, then base_dir)
    std::string exe_path = base_dir + "/DBME2008.exe";
#ifdef __SWITCH__
    FILE* fexe = std::fopen("romfs:/DBME2008.exe", "rb");
    if (!fexe) fexe = std::fopen(exe_path.c_str(), "rb");
#else
    FILE* fexe = std::fopen(exe_path.c_str(), "rb");
#endif
    if (!fexe) { dbme_log("[DBME2008-NX] Could not load %s\n", exe_path.c_str()); return false; }
    std::fseek(fexe, 0, SEEK_END);
    size_t esz = (size_t)std::ftell(fexe);
    std::fseek(fexe, 0, SEEK_SET);
    std::vector<uint8_t> pe(esz);
    std::fread(pe.data(), 1, esz, fexe);
    std::fclose(fexe);

    uint32_t pe_off = *(uint32_t*)(pe.data() + 0x3C);
    uint16_t nsec   = *(uint16_t*)(pe.data() + pe_off + 6);
    uint16_t optsz  = *(uint16_t*)(pe.data() + pe_off + 20);
    uint32_t img_base = *(uint32_t*)(pe.data() + pe_off + 24 + 28);
    std::memcpy(cpu.mem + img_base, pe.data(), 0x1000);
    for (int i = 0; i < nsec; i++) {
        uint32_t o = pe_off + 24 + optsz + i * 40;
        uint32_t va = *(uint32_t*)(pe.data() + o + 12);
        uint32_t rs = *(uint32_t*)(pe.data() + o + 16);
        uint32_t rp = *(uint32_t*)(pe.data() + o + 20);
        if (rs > 0 && rp + rs <= pe.size()) std::memcpy(cpu.mem + img_base + va, pe.data() + rp, rs);
    }

    // Allocate Allegro global variables & GFX_VTABLE
    g_alleg_key_va       = guest_alloc(256, true);
    g_alleg_joy_va       = guest_alloc(1024, true);
    g_alleg_num_joy_va   = guest_alloc(16, true);
    g_alleg_screen_ptr_va= guest_alloc(16, true);
    g_alleg_gfx_caps_va  = guest_alloc(16, true);
    g_alleg_kbd_cb_va    = guest_alloc(16, true);
    g_alleg_sys_drv_va   = guest_alloc(256, true);
    g_alleg_digi_drv_va  = guest_alloc(256, true);
    g_alleg_led_flag_va  = guest_alloc(16, true);
    g_alleg_r16_va       = guest_alloc(16, true); cpu.w32(g_alleg_r16_va, 11);
    g_alleg_g16_va       = guest_alloc(16, true); cpu.w32(g_alleg_g16_va, 5);
    g_alleg_b16_va       = guest_alloc(16, true); cpu.w32(g_alleg_b16_va, 0);
    g_alleg_r24_va       = guest_alloc(16, true); cpu.w32(g_alleg_r24_va, 16);
    g_alleg_g24_va       = guest_alloc(16, true); cpu.w32(g_alleg_g24_va, 8);
    g_alleg_b24_va       = guest_alloc(16, true); cpu.w32(g_alleg_b24_va, 0);

    // Populate ALL GFX_VTABLE slots 0x08..0xC0 with VTABLE_NOOP first, then specific hooks!
    g_alleg_vtable_va = guest_alloc(256, true);
    cpu.w32(g_alleg_vtable_va + 0x00, 16);     // color_depth
    cpu.w32(g_alleg_vtable_va + 0x04, 0xF81F); // mask_color
    uint32_t vt_noop = reg_thunk("VTABLE_NOOP");
    for (uint32_t off = 0x08; off <= 0xC0; off += 4) cpu.w32(g_alleg_vtable_va + off, vt_noop);
    cpu.w32(g_alleg_vtable_va + 0x24, reg_thunk("VTABLE_PUTPIXEL"));
    cpu.w32(g_alleg_vtable_va + 0x6C, reg_thunk("VTABLE_BLIT"));
    cpu.w32(g_alleg_vtable_va + 0x70, reg_thunk("VTABLE_BLIT"));
    cpu.w32(g_alleg_vtable_va + 0x74, reg_thunk("VTABLE_BLIT"));
    cpu.w32(g_alleg_vtable_va + 0x78, reg_thunk("VTABLE_BLIT"));
    uint32_t vt_clear = reg_thunk("VTABLE_CLEAR_TO_COLOR");
    cpu.w32(g_alleg_vtable_va + 0x9C, vt_clear);
    cpu.w32(g_alleg_vtable_va + 0xAC, vt_clear);

    // Wire all 177 IAT entries
    for (int i = 0; i < kIATCount; i++) {
        const std::string fn = kIATTable[i].name;
        uint32_t va = kIATTable[i].va;
        if (fn == "key") cpu.w32(va, g_alleg_key_va);
        else if (fn == "joy") cpu.w32(va, g_alleg_joy_va);
        else if (fn == "num_joysticks") cpu.w32(va, g_alleg_num_joy_va);
        else if (fn == "screen") cpu.w32(va, g_alleg_screen_ptr_va);
        else if (fn == "gfx_capabilities") cpu.w32(va, g_alleg_gfx_caps_va);
        else if (fn == "keyboard_lowlevel_callback") cpu.w32(va, g_alleg_kbd_cb_va);
        else if (fn == "system_driver") cpu.w32(va, g_alleg_sys_drv_va);
        else if (fn == "digi_driver") cpu.w32(va, g_alleg_digi_drv_va);
        else if (fn == "key_led_flag") cpu.w32(va, g_alleg_led_flag_va);
        else if (fn == "_rgb_r_shift_16") cpu.w32(va, g_alleg_r16_va);
        else if (fn == "_rgb_g_shift_16") cpu.w32(va, g_alleg_g16_va);
        else if (fn == "_rgb_b_shift_16") cpu.w32(va, g_alleg_b16_va);
        else if (fn == "_rgb_r_shift_24") cpu.w32(va, g_alleg_r24_va);
        else if (fn == "_rgb_g_shift_24") cpu.w32(va, g_alleg_g24_va);
        else if (fn == "_rgb_b_shift_24") cpu.w32(va, g_alleg_b24_va);
        else cpu.w32(va, reg_thunk(fn));
    }

    // Setup Win32 strings, TIB (FS), and stack
    g_cmdline_va = guest_alloc(128, true); write_guest_str(g_cmdline_va, "DBME2008.exe", 128);
    g_env_va     = guest_alloc(64, true);
    g_envw_va    = guest_alloc(64, true);
    cpu.fs_base  = guest_alloc(256, true);
    cpu.w32(cpu.fs_base + 0x00, 0xFFFFFFFFu); // SEH chain end
    cpu.w32(cpu.fs_base + 0x18, cpu.fs_base); // Self pointer
    cpu.esp = cpu.mem_size - 0x00010000u;
    cpu.ebp = cpu.esp;
    cpu.fpu_init();

    dbme_log("[DBME2008-NX] Starting recompiled DBME2008.exe (RAM=%u MB, Entry=0x00494A80)...\n", cpu.mem_size / (1024*1024));
    return true;
}

void hle_shutdown() {
    BGMPlayer::instance().stop();
    if (g_aud) { SDL_CloseAudioDevice(g_aud); g_aud = 0; }
    for (auto* gc : g_pads) SDL_GameControllerClose(gc);
    g_pads.clear();
    if (g_tex) { SDL_DestroyTexture(g_tex); g_tex = nullptr; }
    if (g_ren) { SDL_DestroyRenderer(g_ren); g_ren = nullptr; }
    if (g_win) { SDL_DestroyWindow(g_win); g_win = nullptr; }
    SDL_Quit();
    if (g_cpu && g_cpu->mem) { std::free(g_cpu->mem); g_cpu->mem = nullptr; }
    if (g_log_fp) { std::fclose(g_log_fp); g_log_fp = nullptr; }
}
