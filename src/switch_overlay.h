#pragma once
#include <SDL2/SDL.h>
#include <string>

class SwitchOverlay {
public:
    bool active = false;
    int display_mode = 0;       // 0=16:9 Full, 1=16:9 Smart Zoom, 2=4:3 Ambient Fill, 3=4:3 Classic
    bool smooth_filter = false; // false=Crisp Nearest, true=Smooth Linear
    bool scanlines = false;
    bool skip_intro = false;     // Skip 59MB title.sff intro by default for instant boot (toggle in R3 Settings!)
    bool easy_skill = true;     // ZR/ZL Easy Skill macros + Joy-Con D-Pad diagonal assist
    int bgm_volume = 65;
    int sfx_volume = 100;
    bool request_exit = false;
    bool request_char_select = false;
    bool request_fix_freeze = false;
    bool request_fix_movecmd = false;

    int tab = 0;                // 0 = Move Command (P1 | P2), 1 = Controls, 2 = Settings
    int active_p1_idx = -1;
    int active_p2_idx = -1;
    int last_valid_p1_idx = -1;
    int last_valid_p2_idx = -1;
    bool match_p1_locked = false;
    bool saw_non_cmd_after_p1 = false;
    bool p1_sff_seen = false;
    uint32_t last_stage_load_ms = 0;
    int scroll_p1 = 0;
    int scroll_p2 = 0;
    int settings_cursor = 0;

    void load_ini(const std::string& base_dir);
    void save_ini();
    void reset_match_chars();
    void restore_move_command();
    int  match_folder_to_idx(const std::string& folder) const;
    void notify_char_loaded(const std::string& path);
    void notify_stage_loaded();
    void toggle();
    void handle_button(int btn); // 0=Up,1=Down,2=Left,3=Right,4=A,5=B,6=L,7=R,8=ZL,9=ZR,10=Plus
    void render(SDL_Renderer* ren);

    static void show_loading_screen(SDL_Renderer* ren, const char* msg);
    static void show_error_screen(SDL_Renderer* ren, const char* title, const char* msg);
    static void draw_text(SDL_Renderer* ren, int x, int y, const char* s, int scale, SDL_Color col);

private:
    std::string ini_path_;
};

extern SwitchOverlay g_overlay;
