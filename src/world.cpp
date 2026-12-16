#include "world.hpp"

#include <json/json.h>
#include <cmath>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>

namespace hollow {
namespace {

bool finite(Vec3 vector) {
    return std::isfinite(vector.x) && std::isfinite(vector.y) && std::isfinite(vector.z);
}

Vec3 read_vec(const Json::Value& root, const char* key) {
    const auto& input = root[key];
    if (!input.isArray() || input.size() != 3 || !input[0].isNumeric() ||
        !input[1].isNumeric() || !input[2].isNumeric()) {
        throw std::runtime_error(std::string(key) + " must be an array of three numbers");
    }
    Vec3 result{input[0].asDouble(), input[1].asDouble(), input[2].asDouble()};
    if (!finite(result)) {
        throw std::runtime_error(std::string(key) + " must contain finite coordinates");
    }
    return result;
}

template <class Integer>
Integer read_positive(const Json::Value& root, const char* key) {
    const auto& value = root[key];
    if (!value.isIntegral() || !value.isUInt64() || value.asUInt64() == 0 ||
        value.asUInt64() > static_cast<std::uint64_t>(std::numeric_limits<Integer>::max())) {
        throw std::runtime_error(std::string(key) + " must be a positive integer in range");
    }
    return static_cast<Integer>(value.asUInt64());
}

}

Settings Settings::load(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) {
        throw std::runtime_error("Cannot open " + path.string());
    }
    Json::CharReaderBuilder reader;
    reader["rejectDupKeys"] = true;
    reader["failIfExtra"] = true;
    Json::Value root;
    std::string error;
    if (!Json::parseFromStream(reader, input, &root, &error) || !root.isObject()) {
        throw std::runtime_error("Invalid world settings: " + error);
    }
    Settings settings{
        read_positive<std::uint16_t>(root, "sdkPort"), read_positive<std::uint16_t>(root, "gamePort"),
        read_vec(root, "spawn"), read_vec(root, "minimum"), read_vec(root, "maximum"),
        read_positive<std::int32_t>(root, "clientSceneTemplateId"),
        read_positive<std::int32_t>(root, "clientSectionId"),
        read_positive<std::int32_t>(root, "clientAvatarId"),
    };

    if (root.isMember("uid")) {
        settings.player_uid = read_positive<std::uint32_t>(root, "uid");
    }
    if (root.isMember("nickname")) {
        if (!root["nickname"].isString()) throw std::runtime_error("nickname must be a string");
        settings.player_nickname = root["nickname"].asString();
        if (settings.player_nickname.empty() || settings.player_nickname.size() > 64)
            throw std::runtime_error("nickname must contain 1-64 UTF-8 bytes");
        for (unsigned char ch : settings.player_nickname) {
            if (ch < 32 || ch == 127) throw std::runtime_error("nickname contains a control character");
        }
    }
    if (settings.sdk_port == settings.game_port || !settings.contains(settings.spawn)) {
        throw std::runtime_error("Use different ports and place the spawn inside the world bounds");
    }
    return settings;
}

bool Settings::contains(Vec3 position) const {
    return finite(position) &&
        minimum.x <= position.x && position.x <= maximum.x &&
        minimum.y <= position.y && position.y <= maximum.y &&
        minimum.z <= position.z && position.z <= maximum.z;
}

World::World(Settings options) : settings_(options), pose_{settings_.spawn, {}} {}

bool World::move(Pose pose) {
    if (!settings_.contains(pose.position) || !finite(pose.rotation)) {
        return false;
    }
    pose_ = pose;
    return true;
}

}
