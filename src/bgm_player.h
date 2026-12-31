#pragma once
#include <cstdint>
#include <string>

class BGMPlayer {
public:
    static BGMPlayer& instance();
    bool play(const std::string& path, bool loop = true);
    void stop();
    void set_paused(bool p);
    void set_volume(int vol_0_100);
    int get_volume() const { return volume_; }
    void mix(int16_t* dst, int frames);
    const std::string& current_track() const { return current_path_; }

private:
    BGMPlayer() = default;
    ~BGMPlayer();
    int volume_ = 85;
    bool paused_ = false;
    bool loop_ = true;
    std::string current_path_;
};
