#include "switch_overlay.h"
#include "movelist_db.h"
#include "bgm_player.h"
#include <cstdio>
#include <cstring>
#include <cctype>
#include <algorithm>

SwitchOverlay g_overlay;

// Minimal 5x7 uppercase/ASCII bitmap font (chars 32..95)
static const uint8_t kFont5x7[64][5] = {
    {0x00,0x00,0x00,0x00,0x00}, // ' '
    {0x00,0x00,0x5F,0x00,0x00}, // '!'
    {0x00,0x07,0x00,0x07,0x00}, // '"'
    {0x14,0x7F,0x14,0x7F,0x14}, // '#'
    {0x24,0x2A,0x7F,0x2A,0x12}, // '$'
    {0x23,0x13,0x08,0x64,0x62}, // '%'
    {0x36,0x49,0x55,0x22,0x50}, // '&'
    {0x00,0x05,0x03,0x00,0x00}, // '''
    {0x00,0x1C,0x22,0x41,0x00}, // '('
    {0x00,0x41,0x22,0x1C,0x00}, // ')'
    {0x14,0x08,0x3E,0x08,0x14}, // '*'
    {0x08,0x08,0x3E,0x08,0x08}, // '+'
    {0x00,0x50,0x30,0x00,0x00}, // ','
    {0x08,0x08,0x08,0x08,0x08}, // '-'
    {0x00,0x60,0x60,0x00,0x00}, // '.'
    {0x20,0x10,0x08,0x04,0x02}, // '/'
    {0x3E,0x51,0x49,0x45,0x3E}, // '0'
    {0x00,0x42,0x7F,0x40,0x00}, // '1'
    {0x42,0x61,0x51,0x49,0x46}, // '2'
    {0x21,0x41,0x45,0x4B,0x31}, // '3'
    {0x18,0x14,0x12,0x7F,0x10}, // '4'
    {0x27,0x45,0x45,0x45,0x39}, // '5'
    {0x3C,0x4A,0x49,0x49,0x30}, // '6'
    {0x01,0x71,0x09,0x05,0x03}, // '7'
    {0x36,0x49,0x49,0x49,0x36}, // '8'
    {0x06,0x49,0x49,0x29,0x1E}, // '9'
    {0x00,0x36,0x36,0x00,0x00}, // ':'
    {0x00,0x56,0x36,0x00,0x00}, // ';'
    {0x08,0x14,0x22,0x41,0x00}, // '<'
    {0x14,0x14,0x14,0x14,0x14}, // '='
    {0x00,0x41,0x22,0x14,0x08}, // '>'
    {0x02,0x01,0x51,0x09,0x06}, // '?'
    {0x32,0x49,0x79,0x41,0x3E}, // '@'
    {0x7E,0x11,0x11,0x11,0x7E}, // 'A'
    {0x7F,0x49,0x49,0x49,0x36}, // 'B'
    {0x3E,0x41,0x41,0x41,0x22}, // 'C'
    {0x7F,0x41,0x41,0x22,0x1C}, // 'D'
    {0x7F,0x49,0x49,0x49,0x41}, // 'E'
    {0x7F,0x09,0x09,0x09,0x01}, // 'F'
    {0x3E,0x41,0x49,0x49,0x7A}, // 'G'
    {0x7F,0x08,0x08,0x08,0x7F}, // 'H'
    {0x00,0x41,0x7F,0x41,0x00}, // 'I'
    {0x20,0x40,0x41,0x3F,0x01}, // 'J'
    {0x7F,0x08,0x14,0x22,0x41}, // 'K'
    {0x7F,0x40,0x40,0x40,0x40}, // 'L'
    {0x7F,0x02,0x0C,0x02,0x7F}, // 'M'
    {0x7F,0x04,0x08,0x10,0x7F}, // 'N'
    {0x3E,0x41,0x41,0x41,0x3E}, // 'O'
    {0x7F,0x09,0x09,0x09,0x06}, // 'P'
    {0x3E,0x41,0x51,0x21,0x5E}, // 'Q'
    {0x7F,0x09,0x19,0x29,0x46}, // 'R'
    {0x46,0x49,0x49,0x49,0x31}, // 'S'
    {0x01,0x01,0x7F,0x01,0x01}, // 'T'
    {0x3F,0x40,0x40,0x40,0x3F}, // 'U'
    {0x1F,0x20,0x40,0x20,0x1F}, // 'V'
    {0x3F,0x40,0x38,0x40,0x3F}, // 'W'
    {0x63,0x14,0x08,0x14,0x63}, // 'X'
    {0x07,0x08,0x70,0x08,0x07}, // 'Y'
    {0x61,0x51,0x49,0x45,0x43}, // 'Z'
    {0x00,0x7F,0x41,0x41,0x00}, // '['
    {0x02,0x04,0x08,0x10,0x20}, // '\'
    {0x00,0x41,0x41,0x7F,0x00}, // ']'
    {0x04,0x02,0x01,0x02,0x04}, // '^'
    {0x40,0x40,0x40,0x40,0x40}, // '_'
};

void SwitchOverlay::draw_text(SDL_Renderer* ren, int x, int y, const char* s, int scale, SDL_Color col) {
    if (!ren || !s) return;
    SDL_SetRenderDrawColor(ren, col.r, col.g, col.b, col.a);
    int cx = x;
    for (const char* p = s; *p; ++p) {
        unsigned char c = (unsigned char)*p;
        if (c == '\n') { y += 9 * scale; cx = x; continue; }
        if (c >= 'a' && c <= 'z') c -= 32;
        static const uint8_t kArrows5x7[8][5] = {
            {0x04,0x02,0x7F,0x02,0x04}, // 1: UP
            {0x10,0x20,0x7F,0x20,0x10}, // 2: DOWN
            {0x08,0x1C,0x2A,0x08,0x08}, // 3: LEFT
            {0x08,0x08,0x2A,0x1C,0x08}, // 4: RIGHT
            {0x78,0x50,0x48,0x44,0x02}, // 5: DOWN-LEFT
            {0x02,0x44,0x48,0x50,0x78}, // 6: DOWN-RIGHT
            {0x1F,0x0A,0x12,0x22,0x40}, // 7: UP-LEFT
            {0x40,0x22,0x12,0x0A,0x1F}, // 8: UP-RIGHT
        };
        const uint8_t* g = nullptr;
        if (c >= 1 && c <= 8) g = kArrows5x7[c - 1];
        else if (c >= 32 && c < 96) g = kFont5x7[c - 32];
        if (g) {
            for (int col_i = 0; col_i < 5; col_i++) {
                uint8_t bits = g[col_i];
                for (int row_i = 0; row_i < 7; row_i++) {
                    if (bits & (1u << row_i)) {
                        SDL_Rect r{cx + col_i * scale, y + row_i * scale, scale, scale};
                        SDL_RenderFillRect(ren, &r);
                    }
                }
            }
        }
        cx += 6 * scale;
    }
}

void SwitchOverlay::load_ini(const std::string& base_dir) {
    ini_path_ = base_dir + "/dbme2008_nx.ini";
    FILE* f = std::fopen(ini_path_.c_str(), "r");
    if (!f) { BGMPlayer::instance().set_volume(bgm_volume); return; }
    char line[256];
    bool has_dm = false;
    while (std::fgets(line, sizeof(line), f)) {
        int val = 0;
        if (std::sscanf(line, "display_mode=%d", &val) == 1) {
            if (val < 0) val = 0;
            if (val > 3) val = 3;
            display_mode = val;
            has_dm = true;
        } else if (std::sscanf(line, "widescreen=%d", &val) == 1 && !has_dm) {
            display_mode = (val != 0) ? 0 : 3;
        } else if (std::sscanf(line, "smooth_filter=%d", &val) == 1) {
            smooth_filter = (val != 0);
        } else if (std::sscanf(line, "scanlines=%d", &val) == 1) {
            scanlines = (val != 0);
        } else if (std::sscanf(line, "skip_intro=%d", &val) == 1) {
            skip_intro = (val != 0);
        } else if (std::sscanf(line, "easy_skill=%d", &val) == 1) {
            easy_skill = (val != 0);
        } else if (std::sscanf(line, "bgm_volume=%d", &val) == 1) {
            if (val < 0) val = 0;
            if (val > 100) val = 100;
            bgm_volume = val;
        } else if (std::sscanf(line, "sfx_volume=%d", &val) == 1) {
            if (val < 0) val = 0;
            if (val > 150) val = 150;
            sfx_volume = val;
        }
    }
    std::fclose(f);
    BGMPlayer::instance().set_volume(bgm_volume);
}

void SwitchOverlay::save_ini() {
    if (ini_path_.empty()) return;
    FILE* f = std::fopen(ini_path_.c_str(), "w");
    if (!f) return;
    std::fprintf(f, "display_mode=%d\nsmooth_filter=%d\nscanlines=%d\nskip_intro=%d\neasy_skill=%d\nbgm_volume=%d\nsfx_volume=%d\n",
                 display_mode, smooth_filter ? 1 : 0, scanlines ? 1 : 0, skip_intro ? 1 : 0, easy_skill ? 1 : 0, bgm_volume, sfx_volume);
    std::fclose(f);
}

void SwitchOverlay::reset_match_chars() {
    if (active_p1_idx >= 0) last_valid_p1_idx = active_p1_idx;
    if (active_p2_idx >= 0) last_valid_p2_idx = active_p2_idx;
    match_p1_locked = false; saw_non_cmd_after_p1 = false;
    p1_sff_seen = false;
    active_p1_idx = -1;
    active_p2_idx = -1;
    scroll_p1 = 0;
    scroll_p2 = 0;
}

int SwitchOverlay::match_folder_to_idx(const std::string& folder) const {
    std::string fl = folder;
    for (char& ch : fl) if (ch >= 'A' && ch <= 'Z') ch += 32;
    for (int i = 0; i < kCharMovelistCount; i++) {
        std::string cf = kCharMovelists[i].folder;
        for (char& ch : cf) if (ch >= 'A' && ch <= 'Z') ch += 32;
        if (cf == fl) return i;
    }
    return -1;
}

void SwitchOverlay::restore_move_command() {
    if (active_p1_idx < 0 && last_valid_p1_idx >= 0) active_p1_idx = last_valid_p1_idx;
    if (active_p2_idx < 0 && last_valid_p2_idx >= 0) active_p2_idx = last_valid_p2_idx;
    scroll_p1 = 0;
    scroll_p2 = 0;
}

void SwitchOverlay::notify_stage_loaded() {
    last_stage_load_ms = SDL_GetTicks();
}

void SwitchOverlay::notify_char_loaded(const std::string& path) {
    std::string low = path;
    for (char& c : low) { if (c == '\\') c = '/'; else if (c >= 'A' && c <= 'Z') c += 32; }

    // Track stage loads so stages using sound/select.mp3 or sound/title.mp3 do not wipe movelist
    if (low.find("/stages/") != std::string::npos || low.rfind("stages/", 0) == 0) {
        if (low.find(".def") != std::string::npos) {
            last_stage_load_ms = SDL_GetTicks();
        }
        return;
    }

    size_t pos = low.find("/chars/");
    if (pos == std::string::npos) {
        if (low.rfind("chars/", 0) == 0) pos = 0;
        else return;
    } else {
        pos += 1;
    }
    size_t start = pos + 6;
    size_t slash = low.find('/', start);
    if (slash == std::string::npos) return;
    std::string folder = low.substr(start, slash - start);

    // Refresh stage/match load timestamp on heavy match assets (.cmd/.cns/.air/.snd)
    // so slow SD loads (>5s) never get wiped when stage BGM (select.mp3/title.mp3) starts
    bool is_cmd = (low.find(".cmd") != std::string::npos);
    bool is_air = (low.find(".air") != std::string::npos);
    bool is_match_asset = is_cmd || is_air || (low.find(".cns") != std::string::npos) || (low.find(".snd") != std::string::npos);
    if (is_match_asset) {
        last_stage_load_ms = SDL_GetTicks();
    }

    // Track non-.cmd asset loads after P1 .cmd so P1 reopening its own .cmd doesn't overwrite P2
    if (!is_cmd && !(is_air && active_p1_idx < 0)) {
        if (is_match_asset) {
            int midx = match_folder_to_idx(folder);
            if (midx >= 0) {
                if (active_p1_idx < 0) { active_p1_idx = midx; last_valid_p1_idx = midx; match_p1_locked = true; }
                else if (active_p2_idx < 0 && midx != active_p1_idx) { active_p2_idx = midx; last_valid_p2_idx = midx; }
            }
        }
        if (match_p1_locked) saw_non_cmd_after_p1 = true;
        return;
    }

    int idx = match_folder_to_idx(folder);
    if (idx >= 0) {
        if (!match_p1_locked) {
            active_p1_idx = idx;
            last_valid_p1_idx = idx;
            active_p2_idx = -1;
            scroll_p1 = 0;
            scroll_p2 = 0;
            match_p1_locked = true;
            saw_non_cmd_after_p1 = false;
        } else if (is_cmd) {
            if (idx == active_p1_idx && !saw_non_cmd_after_p1) return; // ignore P1 duplicate .cmd open
            active_p2_idx = idx;
            last_valid_p2_idx = idx;
            scroll_p2 = 0;
        }
    }
}

void SwitchOverlay::toggle() {
    active = !active;
    if (active) {
        tab = 0;
        scroll_p1 = 0;
        scroll_p2 = 0;
    }
}

void SwitchOverlay::handle_button(int btn) {
    if (!active) return;
    if (btn == 10 || btn == 5) { // Plus or B -> close
        active = false;
        save_ini();
        return;
    }
    if (btn == 9) { // ZR -> next tab
        tab = (tab + 1) % 3;
        return;
    }
    if (tab == 0) { // 2-column Move Command (P1 left | P2 right)
        int max1 = (active_p1_idx >= 0 && kCharMovelists[active_p1_idx].count > 11) ? (kCharMovelists[active_p1_idx].count - 11) : 0;
        int max2 = (active_p2_idx >= 0 && kCharMovelists[active_p2_idx].count > 11) ? (kCharMovelists[active_p2_idx].count - 11) : 0;
        if (btn == 0) {
            if (scroll_p1 > 0) scroll_p1--;
            if (scroll_p2 > 0) scroll_p2--;
        } else if (btn == 1) {
            if (scroll_p1 < max1) scroll_p1++;
            if (scroll_p2 < max2) scroll_p2++;
        } else if (btn == 6 && scroll_p2 > 0) {
            scroll_p2--;
        } else if (btn == 7 && scroll_p2 < max2) {
            scroll_p2++;
        }
    } else if (tab == 2) { // Settings (10 items)
        if (btn == 0) settings_cursor = (settings_cursor - 1 + 10) % 10;
        else if (btn == 1) settings_cursor = (settings_cursor + 1) % 10;
        else if (btn == 2 || btn == 3 || btn == 4) {
            if (settings_cursor == 0) {
                display_mode = (btn == 2) ? ((display_mode + 3) % 4) : ((display_mode + 1) % 4);
                save_ini();
            } else if (settings_cursor == 1) {
                smooth_filter = !smooth_filter;
                save_ini();
            } else if (settings_cursor == 2) {
                scanlines = !scanlines;
                save_ini();
            } else if (settings_cursor == 3) {
                bgm_volume += (btn == 2) ? -5 : 5;
                if (bgm_volume < 0) bgm_volume = 0;
                if (bgm_volume > 100) bgm_volume = 100;
                BGMPlayer::instance().set_volume(bgm_volume);
                save_ini();
            } else if (settings_cursor == 4) {
                sfx_volume += (btn == 2) ? -10 : 10;
                if (sfx_volume < 0) sfx_volume = 0;
                if (sfx_volume > 150) sfx_volume = 150;
                save_ini();
            } else if (settings_cursor == 5) {
                easy_skill = !easy_skill;
                save_ini();
            } else if (settings_cursor == 6) {
                skip_intro = !skip_intro;
                save_ini();
            } else if (settings_cursor == 7 && btn == 4) {
                request_fix_freeze = true; active = false;
            } else if (settings_cursor == 8 && btn == 4) {
                request_fix_movecmd = true;
                restore_move_command();
                tab = 0;
            } else if (settings_cursor == 9 && btn == 4) {
                save_ini(); request_char_select = true; active = false;
            }
        }
    }
}

void SwitchOverlay::render(SDL_Renderer* ren) {
    if (!active || !ren) return;
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(ren, 12, 10, 24, 225);
    SDL_Rect bg{60, 40, 1160, 640};
    SDL_RenderFillRect(ren, &bg);
    SDL_SetRenderDrawColor(ren, 255, 165, 0, 255);
    SDL_RenderDrawRect(ren, &bg);

    SDL_Color gold{255, 200, 40, 255}, white{240, 240, 245, 255}, cyan{100, 220, 255, 255}, dim{150, 155, 175, 255};
    draw_text(ren, 90, 60, "DBME2008-NX  V1.4.6   PORT BY BONANO", 3, gold);
    draw_text(ren, 90, 96, "[ZR / X] SWITCH TAB    [B / R3 / L3] RESUME", 2, dim);

    const char* tabs[3] = {"1. MOVE COMMAND", "2. CONTROLS", "3. SETTINGS"};
    for (int i = 0; i < 3; i++) {
        SDL_Rect tr{90 + i * 320, 125, 300, 36};
        SDL_SetRenderDrawColor(ren, tab == i ? 255 : 40, tab == i ? 140 : 40, tab == i ? 0 : 65, 255);
        SDL_RenderFillRect(ren, &tr);
        draw_text(ren, tr.x + 20, tr.y + 10, tabs[i], 2, tab == i ? SDL_Color{15,15,20,255} : white);
    }

    if (tab == 0) {
        // 2-Column Side-by-Side Move Command: P1 (Left) | P2 (Right)
        SDL_SetRenderDrawColor(ren, 255, 165, 0, 120);
        SDL_Rect divider{639, 178, 2, 434};
        SDL_RenderFillRect(ren, &divider);

        auto trunc_str = [](const char* src, char* dst, size_t max_chars) {
            size_t n = std::strlen(src);
            if (n <= max_chars) { std::memcpy(dst, src, n + 1); }
            else { std::memcpy(dst, src, max_chars - 2); dst[max_chars - 2] = '.'; dst[max_chars - 1] = '.'; dst[max_chars] = 0; }
        };
        auto fmt_input = [this](const char* src, char* dst, size_t cap) {
            std::string t(src);
            auto rep = [&](const char* a, const char* b) {
                size_t pos = 0, al = std::strlen(a), bl = std::strlen(b);
                while ((pos = t.find(a, pos)) != std::string::npos) { t.replace(pos, al, b); pos += bl; }
            };
            rep("<-v", "\x05"); rep("v->", "\x06"); rep("<-^", "\x07"); rep("^->", "\x08");
            rep("<-V", "\x05"); rep("V->", "\x06");
            rep("<-", "\x03");  rep("->", "\x04");
            rep(" v ", " \x02 "); rep(" ^ ", " \x01 ");
            if (t.size() >= 2 && t[0] == 'v' && t[1] == ' ') t[0] = '\x02';
            if (t.size() >= 2 && t[0] == '^' && t[1] == ' ') t[0] = '\x01';
            if (t == "v") t = "\x02";
            if (t == "^") t = "\x01";
            rep("\x02 \x06 \x04 \x02 \x06 \x04", "2X(\x02\x06\x04)");
            rep("\x02 \x05 \x03 \x02 \x05 \x03", "2X(\x02\x05\x03)");
            rep("\x02 \x04 \x02 \x04", "2X(\x02\x04)");
            rep("\x02 \x03 \x02 \x03", "2X(\x02\x03)");
            rep("\x02 \x06 \x04", "\x02\x06\x04");
            rep("\x02 \x05 \x03", "\x02\x05\x03");
            rep("[Start]", "[+]");
            if (easy_skill) {
                const char* ez = nullptr;
                if (t == "\x02\x06\x04 [Y]" || t == "\x02 \x04 [Y]") ez = " (ZR+Y)";
                else if (t == "\x02\x06\x04 [X]" || t == "\x02 \x04 [X]") ez = " (ZR+X)";
                else if (t == "\x02\x06\x04 [B]" || t == "\x02 \x04 [B]") ez = " (ZR+B)";
                else if (t == "\x02\x06\x04 [A]" || t == "\x02 \x04 [A]") ez = " (ZR+A)";
                else if (t == "2X(\x02\x06\x04) [L]" || t == "2X(\x02\x04) [L]" || t == "\x02\x06\x04 [L]" || t == "\x02 \x04 [L]") ez = " (ZR+L)";
                else if (t == "2X(\x02\x06\x04) [R]" || t == "2X(\x02\x04) [R]" || t == "\x02\x06\x04 [R]" || t == "\x02 \x04 [R]") ez = " (ZR+R)";
                else if (t == "\x02\x05\x03 [Y]" || t == "\x02 \x03 [Y]") ez = " (ZL+Y)";
                else if (t == "\x02\x05\x03 [X]" || t == "\x02 \x03 [X]") ez = " (ZL+X)";
                else if (t == "\x02\x05\x03 [A]" || t == "\x02 \x03 [A]") ez = " (ZL+A)";
                else if (t == "[X]+[Y]+[R]" || t == "[Y]+[X]+[R]") ez = " (ZL+L)";
                else if (t == "[X]+[Y]" || t == "[Y]+[X]") ez = " (ZL+B)";
                else if (t == "[Y]+[R]" || t == "[R]+[Y]") ez = " (ZL+R)";
                if (ez) t += ez;
            }
            size_t n = std::min(t.size(), cap - 1);
            std::memcpy(dst, t.data(), n);
            dst[n] = 0;
        };

        // Left Column: P1
        if (active_p1_idx >= 0 && active_p1_idx < kCharMovelistCount) {
            const auto& cm1 = kCharMovelists[active_p1_idx];
            char hdr1[96];
            std::snprintf(hdr1, sizeof(hdr1), "P1: %s", cm1.display_name);
            draw_text(ren, 86, 182, hdr1, 2, cyan);
            int y = 212;
            for (int i = scroll_p1; i < cm1.count && i < scroll_p1 + 11; i++) {
                char nm[32], inp[48];
                trunc_str(cm1.moves[i].name, nm, 20);
                fmt_input(cm1.moves[i].input, inp, 24);
                draw_text(ren, 86, y, nm, 2, white);
                draw_text(ren, 345, y, inp, 2, gold);
                y += 35;
            }
        } else {
            draw_text(ren, 86, 182, "P1: (CHOOSE FIGHTER IN MATCH)", 2, dim);
        }

        // Right Column: P2
        SDL_Color coral{255, 120, 100, 255};
        if (active_p2_idx >= 0 && active_p2_idx < kCharMovelistCount) {
            const auto& cm2 = kCharMovelists[active_p2_idx];
            char hdr2[96];
            std::snprintf(hdr2, sizeof(hdr2), "P2: %s", cm2.display_name);
            draw_text(ren, 660, 182, hdr2, 2, coral);
            int y = 212;
            for (int i = scroll_p2; i < cm2.count && i < scroll_p2 + 11; i++) {
                char nm[32], inp[48];
                trunc_str(cm2.moves[i].name, nm, 20);
                fmt_input(cm2.moves[i].input, inp, 24);
                draw_text(ren, 660, y, nm, 2, white);
                draw_text(ren, 919, y, inp, 2, gold);
                y += 35;
            }
        } else {
            draw_text(ren, 660, 182, "P2: (WAITING FOR MATCH)", 2, dim);
        }
        draw_text(ren, 86, 622, "NOTE: PRESS SKILL INPUTS TOGETHER (SIMULTANEOUSLY), NOT ONE BY ONE!", 2, gold);
        draw_text(ren, 86, 650, "[UP/DOWN] SCROLL BOTH    [L/R] SCROLL P2", 2, dim);
    } else if (tab == 1) {
        const char* lines[] = {
            "D-PAD / STICK   : MOVE / JUMP / CROUCH (P1 & P2 FULL SUPPORT)",
            "[B] / [A] / [L] : PUNCH L / M / H (X / Y / Z)  [SL ON 1 JOY-CON]",
            "[Y] / [X] / [R] : KICK  L / M / H (A / B / C)  [SR ON 1 JOY-CON]",
            "[+] / [-]       : P1 START / BACK  |  P2: + OR - = START / TAUNT",
            "[R3] / [L3]     : IN-GAME MENU (L3 FOR SINGLE JOY-CON)",
        };
        int y = 184;
        for (const char* l : lines) { draw_text(ren, 96, y, l, 2, white); y += 34; }
        draw_text(ren, 96, 366, "EASY SKILL SHORTCUTS (P1 & P2 PRO/DUAL - TOGGLE IN SETTINGS):", 2, gold);
        const char* easy_lines[] = {
            "[ZR] + A / B / X / Y : FORWARD SPECIAL  (QCF: D DF F + BTN)",
            "[ZR] + L / R         : SUPER / ULTIMATE (2X QCF + L / R)",
            "[ZL] + A / X / Y     : BACK SPECIAL     (QCB: D DB B + BTN)",
            "[ZL] + B / R / L     : COMBO [X]+[Y]  /  [Y]+[R]  /  [X]+[Y]+[R]",
        };
        y = 400;
        for (const char* l : easy_lines) { draw_text(ren, 96, y, l, 2, cyan); y += 34; }
        draw_text(ren, 96, 554, "2-PLAYER (2 JOY-CONS): SWITCH HOME -> CONTROLLERS -> CHANGE GRIP/ORDER", 2, gold);
        draw_text(ren, 96, 586, "HOLD EACH JOY-CON HORIZONTALLY & PRESS [SL+SR] TO PAIR P1 & P2!", 2, dim);
    } else {
        static const char* kModeNames[4] = {
            "16:9 FULL (STRETCH)",
            "16:9 SMART ZOOM",
            "4:3 AMBIENT FILL",
            "4:3 CLASSIC"
        };
        char items[10][96];
        std::snprintf(items[0], 96, "DISPLAY MODE : %s", kModeNames[display_mode & 3]);
        std::snprintf(items[1], 96, "PIXEL FILTER : %s", smooth_filter ? "SMOOTH (LINEAR)" : "CRISP (NEAREST)");
        std::snprintf(items[2], 96, "CRT SCANLINES: %s", scanlines ? "ON" : "OFF");
        std::snprintf(items[3], 96, "BGM VOLUME   : %d%%", bgm_volume);
        std::snprintf(items[4], 96, "SFX / VOICE  : %d%%", sfx_volume);
        std::snprintf(items[5], 96, "EASY SKILL   : %s", easy_skill ? "ON (ZR/ZL + D-PAD ASSIST)" : "OFF (CLASSIC)");
        std::snprintf(items[6], 96, "BOOT INTRO   : %s", skip_intro ? "FAST SKIP (2-3S)" : "FULL 77MB VIDEO");
        std::snprintf(items[7], 96, "FIX FREEZE (RESET ROUND / UNSTUCK FIGHTERS)");
        std::snprintf(items[8], 96, "FIX MOVE COMMAND (AUTO-DETECT P1 & P2 NOW)");
        std::snprintf(items[9], 96, "EXIT TO CHOOSE CHARACTER OR MAIN MENU");
        int y = 180;
        for (int i = 0; i < 10; i++) {
            if (i == settings_cursor) {
                SDL_Rect sel{90, y - 5, 1080, 34};
                SDL_SetRenderDrawColor(ren, 255, 140, 0, 90);
                SDL_RenderFillRect(ren, &sel);
            }
            SDL_Color col = (i == settings_cursor) ? gold : ((i == 7 || i == 8) ? cyan : white);
            draw_text(ren, 110, y, items[i], 3, col);
            y += 43;
        }
    }
}

static void draw_text_centered(SDL_Renderer* ren, int cx, int y, const char* s, int scale, SDL_Color col) {
    if (!ren || !s) return;
    int len = (int)std::strlen(s);
    int w = (len > 0) ? (len * 6 - 1) * scale : 0;
    SwitchOverlay::draw_text(ren, cx - w / 2, y, s, scale, col);
}

void SwitchOverlay::show_loading_screen(SDL_Renderer* ren, const char* msg) {
    if (!ren) return;
    static SDL_Texture* s_bg_tex = nullptr;
    static bool s_bg_tried = false;
    if (!s_bg_tried) {
        s_bg_tried = true;
        SDL_Surface* surf = SDL_LoadBMP("romfs:/loading_bg.bmp");
        if (!surf) surf = SDL_LoadBMP("romfs/loading_bg.bmp");
        if (surf) {
            s_bg_tex = SDL_CreateTextureFromSurface(ren, surf);
            SDL_FreeSurface(surf);
        }
    }

    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(ren, 12, 10, 22, 255);
    SDL_RenderClear(ren);
    if (s_bg_tex) {
        SDL_Rect full{0, 0, 1280, 720};
        SDL_RenderCopy(ren, s_bg_tex, nullptr, &full);
        // Subtle dark tint so foreground panel pops cleanly
        SDL_SetRenderDrawColor(ren, 10, 10, 20, 75);
        SDL_RenderFillRect(ren, &full);
    }

    // Centered dark translucent panel with gold double border
    SDL_Rect box{190, 240, 900, 190};
    SDL_SetRenderDrawColor(ren, 14, 14, 28, 212);
    SDL_RenderFillRect(ren, &box);
    SDL_SetRenderDrawColor(ren, 255, 190, 30, 255);
    SDL_RenderDrawRect(ren, &box);
    SDL_Rect inner{194, 244, 892, 182};
    SDL_SetRenderDrawColor(ren, 140, 105, 25, 255);
    SDL_RenderDrawRect(ren, &inner);

    const int cx = box.x + box.w / 2; // 640
    draw_text_centered(ren, cx, 286, "DRAGON BALL Z MUGEN EDITION 2008", 3, SDL_Color{255, 190, 30, 255});
    draw_text_centered(ren, cx, 356, msg ? msg : "LOADING GAME DATA...", 3, SDL_Color{120, 220, 255, 255});

    // Crisp bottom-left badge over artwork
    SDL_Rect badge{12, 678, 444, 30};
    SDL_SetRenderDrawColor(ren, 10, 10, 20, 200);
    SDL_RenderFillRect(ren, &badge);
    draw_text(ren, 22, 686, "DBME2008-NX V1.4.6   PORT BY BONANO", 2, SDL_Color{255, 190, 30, 255});
    SDL_RenderPresent(ren);
}

void SwitchOverlay::show_error_screen(SDL_Renderer* ren, const char* title, const char* msg) {
    if (!ren) return;
    SDL_SetRenderDrawColor(ren, 16, 10, 24, 255);
    SDL_RenderClear(ren);
    SDL_Rect box{70, 120, 1140, 460};
    SDL_SetRenderDrawColor(ren, 30, 18, 40, 255);
    SDL_RenderFillRect(ren, &box);
    SDL_SetRenderDrawColor(ren, 210, 60, 60, 255);
    SDL_RenderDrawRect(ren, &box);
    draw_text(ren, 110, 155, title ? title : "ERROR MESSAGE", 3, SDL_Color{255, 200, 40, 255});
    draw_text(ren, 110, 230, msg ? msg : "UNEXPECTED ERROR", 2, SDL_Color{235, 235, 245, 255});
    draw_text(ren, 110, 520, "LOG SAVED TO: DBME2008_NX.LOG   (PRESS + OR B TO EXIT)", 2, SDL_Color{140, 160, 220, 255});
    draw_text(ren, 20, 686, "DBME2008-NX V1.4.6   PORT BY BONANO", 2, SDL_Color{255, 190, 30, 255});
    SDL_RenderPresent(ren);
}
