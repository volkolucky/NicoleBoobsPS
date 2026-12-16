#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>

namespace hollow {

struct Vec3 {
    double x{};
    double y{};
    double z{};
};

struct Pose {
    Vec3 position;
    Vec3 rotation;
};

struct Settings {
    std::uint16_t sdk_port;
    std::uint16_t game_port;
    Vec3 spawn;
    Vec3 minimum;
    Vec3 maximum;
    std::int32_t scene_template;
    std::int32_t section;
    std::int32_t avatar;
    std::uint64_t player_uid{91965};
    std::string player_nickname{"volkoluck"};

    static Settings load(const std::filesystem::path& path);
    bool contains(Vec3 position) const;
};

class World {
public:
    explicit World(Settings options);
    bool move(Pose pose);
    const Pose& pose() const { return pose_; }
    const Settings& settings() const { return settings_; }
    std::uint64_t scene_uid() const { return scene_uid_; }
    std::uint64_t collection_uid() const { return scene_uid_ - 1; }
    bool teleport(int section, int scene_template, Pose pose) {
        if (section <= 0 || scene_template != settings_.scene_template || !move(pose)) return false;

        settings_.section = section; settings_.scene_template = scene_template;
        return true;
    }
    std::uint64_t player_uid() const { return settings_.player_uid; }
    const std::string& nickname() const { return nickname_; }
    std::int32_t avatar() const { return avatar_ ? avatar_ : settings_.avatar; }
    void set_identity(std::string name, std::int32_t avatar) { nickname_ = std::move(name); avatar_ = avatar; }

private:
    Settings settings_;
    Pose pose_;
    std::string nickname_{settings_.player_nickname};
    std::uint64_t scene_uid_{2001};
    std::int32_t avatar_{};
};

}
