#include "cbt1.hpp"
#include "local_reference_data.hpp"
#include "local_city_doors.hpp"
#include <map>
#include <sstream>
#include <vector>
#include <cstdlib>
#include <fstream>
#include <filesystem>
#include <cmath>
#include <algorithm>

#include <bit>
#include <chrono>
#include <initializer_list>
#include <iostream>
#include <string>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace hollow::cbt1 {
namespace {

constexpr std::string_view account_name = "1_1";
constexpr std::uint8_t request_flag = 100;
constexpr std::uint8_t response_flag = 1;
constexpr std::uint32_t success = 0;
constexpr std::uint32_t failed = 0xffffffff;
constexpr std::uint32_t repeated_login = 129;
constexpr std::uint32_t invalid_parameter = 133;

enum class Opcode : std::uint16_t {
    login = 100,
    player_info_changed = 101,
    create_player = 104,
    enter_world = 105,
    pause_main_city_time = 116,
    enter_scene = 118,
    battle_report = 125,
    leave_dungeon = 140,
    keep_alive = 149,
    reenter_world = 150,
    sync_event_info = 177,
    run_event_graph = 179,
    sync_scene_units = 180,
    interact = 181,
    finish_event = 187,
    save_position = 202,
    player_operation = 203,
    server_time = 204,
    modify_nickname = 215,
    mail_list = 221,
    enter_section = 243,
    dismiss_level_tip = 244,
    refresh_yorozuya = 245,
    sync_scene_time = 249,
    del_new_map = 287,
};

struct Writer {
    Bytes bytes;

    void le(std::uint64_t value, unsigned width) {
        for (unsigned index = 0; index < width; ++index) {
            bytes.push_back(static_cast<std::uint8_t>(value >> (index * 8)));
        }
    }
    void u8(std::uint8_t value) { le(value, 1); }
    void u16(std::uint16_t value) { le(value, 2); }
    void u32(std::uint32_t value) { le(value, 4); }
    void u64(std::uint64_t value) { le(value, 8); }
    void be32(std::uint32_t value) {
        for (int index = 3; index >= 0; --index) {
            u8(static_cast<std::uint8_t>(value >> (index * 8)));
        }
    }
    void append(View data) { bytes.insert(bytes.end(), data.begin(), data.end()); }
    void string(std::string_view value) {
        u32(value.empty() ? 0xffffffff : static_cast<std::uint32_t>(value.size()));
        bytes.insert(bytes.end(), value.begin(), value.end());
    }
    void data(View value) {
        u32(static_cast<std::uint32_t>(value.size()));
        append(value);
    }
};

class Reader {
public:
    explicit Reader(View bytes) : bytes_(bytes), initial_size_(bytes.size()) {}

    std::size_t remaining() const { return bytes_.size(); }
    std::size_t consumed() const { return initial_size_ - remaining(); }

    View read(std::size_t length) {
        if (length > bytes_.size()) {
            throw std::invalid_argument("truncated packet");
        }
        auto value = bytes_.first(length);
        bytes_ = bytes_.subspan(length);
        return value;
    }
    std::uint64_t le(unsigned width) {
        const auto value = read(width);
        std::uint64_t result = 0;
        for (unsigned index = 0; index < width; ++index) {
            result |= std::uint64_t{value[index]} << (index * 8);
        }
        return result;
    }
    std::uint32_t be32() {
        std::uint32_t result = 0;
        for (auto byte : read(4)) {
            result = (result << 8) | byte;
        }
        return result;
    }
    double f64() { return std::bit_cast<double>(le(8)); }
    std::string read_string() {
        const auto length = le(4);
        if (length == 0xffffffff) return {};
        if (length > 4096) throw std::invalid_argument("string field too long");
        const auto data = read(length);
        return std::string(data.begin(), data.end());
    }
    void skip_string() {
        const auto length = le(4);
        if (length == 0xffffffff) {
            return;
        }
        if (length > 4096) {
            throw std::invalid_argument("string field too long");
        }
        read(static_cast<std::size_t>(length));
    }
    void finish() const {
        if (!bytes_.empty()) {
            throw std::invalid_argument("unexpected payload fields: consumed=" +
                std::to_string(consumed()) + " remaining=" + std::to_string(remaining()));
        }
    }

private:
    View bytes_;
    std::size_t initial_size_;
};

Writer integer(std::uint64_t value, unsigned width) {
    Writer output;
    output.le(value, width);
    return output;
}

Writer text(std::string_view value) {
    Writer output;
    output.string(value);
    return output;
}

Writer properties(std::initializer_list<std::pair<std::uint16_t, Writer>> fields, bool root = false) {
    Writer output;

    if (root) {
        output.u16(1);
    }
    output.u16(static_cast<std::uint16_t>(fields.size()));
    for (const auto& [tag, value] : fields) {
        output.u16(tag);
        if (root) {
            output.u32(static_cast<std::uint32_t>(value.bytes.size()));
        }
        output.append(value.bytes);
    }
    return output;
}

void write_vector(Writer& output, Vec3 point, bool packet) {
    if (packet) {
        output.u16(3);
    }
    output.u64(std::bit_cast<std::uint64_t>(point.x));
    output.u64(std::bit_cast<std::uint64_t>(point.y));
    output.u64(std::bit_cast<std::uint64_t>(point.z));
}

Vec3 read_vector(Reader& input) {
    if (input.le(2) != 3) {
        throw std::invalid_argument("invalid vector field count");
    }
    return {input.f64(), input.f64(), input.f64()};
}

void write_pose(Writer& output, const Pose& pose, bool packet) {
    if (packet) {
        output.u16(2);
    }
    write_vector(output, pose.position, packet);
    write_vector(output, pose.rotation, packet);
}

std::uint64_t time_ms() {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

void append_frame(Writer& output, std::uint8_t kind, std::uint64_t request, View body) {
    output.u16(0);
    output.u32(static_cast<std::uint32_t>(body.size()));
    output.u16(header_size);
    output.u16(0);
    output.u16(0);
    output.u8(kind);
    output.u64(request);
    output.append(body);
}

void append_notification(Writer& output, Opcode opcode, const Writer& payload) {
    Writer body;
    body.u16(static_cast<std::uint16_t>(opcode));
    body.be32(static_cast<std::uint32_t>(payload.bytes.size()));
    body.append(payload.bytes);
    body.u16(0);
    append_frame(output, request_flag, 0, body.bytes);
}

void append_reply(Writer& output, std::uint64_t request, std::uint32_t error, const Writer& payload = {}) {
    Writer body;
    body.u16(0);
    body.u16(0);
    body.u32(error);
    body.u32(0);
    body.append(payload.bytes);
    append_frame(output, response_flag, request, body.bytes);
}

Writer account(const World& world) {
    Writer players;
    players.u8(1);
    players.u32(1);
    players.u64(world.player_uid());
    return properties({{1, text(account_name)}, {2, players}, {3, integer(0, 1)},
                       {4, integer(1, 4)}, {5, text("")}}, true);
}

Writer scene_record(const World& world, std::uint16_t visits, bool transition = false) {
    const auto& settings = world.settings();
    Writer result;
    result.u16(1);
    result.u64(world.scene_uid());
    result.u32(settings.scene_template);
    result.u64(world.collection_uid());
    result.u64(0);
    result.u64(0);
    result.u16(visits);
    result.u32(settings.section);
    result.u16(transition ? 1 : 0);
    result.u8(0);
    result.u32(0);
    result.u32(6000);
    return result;
}

Writer scene_collection_record(const World& world, std::uint16_t visits) {
    const auto& settings = world.settings();
    Writer result;
    result.u64(world.collection_uid());
    result.u32(settings.scene_template);
    result.u64(world.scene_uid());
    result.u64(0);
    result.u8(0);
    result.u64(0);
    result.u64(0);
    result.u32(0);
    result.u64(0);
    result.u64(0);
    result.u32(0);
    result.u64(0);
    result.u32(0);
    result.u8(0);
    result.u32(0);
    result.u32(0);
    result.u32(0);
    result.u32(0);
    result.u64(0);
    result.u16(visits);
    result.u8(0);
    result.u32(0);
    return result;
}

Writer single_entry(std::uint64_t id, const Writer& entry) {
    Writer result;
    result.u32(1);
    result.u64(id);
    result.append(entry.bytes);
    return result;
}


Writer modify_entry(std::uint64_t id, const Writer& entry) {
    Writer result;
    result.u32(0xffffffffU);
    result.u64(id);
    result.u8(0);
    result.append(entry.bytes);
    return result;
}


Writer player(const World& world, std::uint16_t visits, bool transition = false) {
    const auto& settings = world.settings();
    const auto& pose = world.pose();
    Writer position, rotation, transform;
    write_vector(position, pose.position, false);
    write_vector(rotation, pose.rotation, false);
    write_pose(transform, pose, false);
    const auto scenes = properties({{1, single_entry(world.collection_uid(), scene_collection_record(world, visits))},
        {2, single_entry(world.scene_uid(), scene_record(world, visits, transition))}, {3, integer(world.scene_uid(), 8)},
        {4, transform}, {5, integer(0, 1)}, {6, integer(1, 1)}});
    const auto spawn = properties({{1, position}, {2, rotation}, {3, integer(settings.section, 4)}});
    if (transition) {

        const auto changes = properties({
            {1, modify_entry(world.collection_uid(), scene_collection_record(world, visits))},
            {2, modify_entry(world.scene_uid(), scene_record(world, visits, transition))}});
        return properties({{5, changes}, {10, integer(world.scene_uid(), 8)}, {17, spawn}}, true);
    }
    std::map<std::uint16_t, Writer> fields;
    Reader base(reference_data::profile);
    if (base.le(2) != 1) throw std::invalid_argument("reference profile version");
    const auto count = base.le(2);
    for (std::size_t i=0; i<count; ++i) {
        const auto tag = static_cast<std::uint16_t>(base.le(2));
        const auto size = base.le(4);
        Writer value; value.append(base.read(size));
        if (!fields.emplace(tag, std::move(value)).second) throw std::invalid_argument("duplicate reference tag");
    }
    base.finish();
    fields[1] = integer(world.player_uid(), 8); fields[2] = text(account_name);
    fields[3] = integer(time_ms(), 8); fields[5] = scenes; fields[10] = integer(world.scene_uid(), 8);
    fields[17] = spawn; fields[29] = text(world.nickname()); fields[38] = integer(world.avatar(), 4);
    fields[40] = text("goon impact");
    fields[39] = integer(2, 8); fields[50] = integer(0, 1);
    Writer result; result.u16(1); result.u16(static_cast<std::uint16_t>(fields.size()));
    for (const auto& [tag,value]:fields) { result.u16(tag); result.data(value.bytes); }
    return result;
}

constexpr std::uint64_t training_scene = 910001, training_collection = 910000,
    training_props = 910002, training_hollow = 910003;
int training_event() {
    const char* s = std::getenv("HOLLOW_TRAINING");
    if (!s || !*s) return 0;
    if (std::string_view(s) == "10101001") return 10101001;
    if (std::string_view(s) == "19900030") return 19900030;
    if (std::string_view(s) == "19900005") return 19900005;
    throw std::invalid_argument("HOLLOW_TRAINING: expected 10101001, 19900030 or 19900005");
}
struct TrainingMember { std::uint32_t id; std::uint64_t uid; std::uint64_t properties_uid; };
std::uint64_t training_avatar_uid(View inventory, std::uint32_t id) {
    std::uint64_t found = 0;
    for (std::size_t p=4; p+28<=inventory.size(); ++p) {
        Reader r(inventory.subspan(p)); auto key=r.le(8);
        if (r.le(2)!=3 || r.le(8)!=key || r.le(4)!=id || r.le(4)!=1 || r.le(2)!=3) continue;
        if (!key || found) throw std::invalid_argument("ambiguous training avatar UID: " + std::to_string(id));
        found=key;
    }
    if (!found) throw std::invalid_argument("training avatar missing: " + std::to_string(id));
    return found;
}
std::vector<TrainingMember> training_members(View inventory, const std::vector<std::uint32_t>& selected = {}) {
    if (!selected.empty()) {
        std::vector<TrainingMember> result;
        for (auto id : selected) result.push_back({id,training_avatar_uid(inventory,id),result.empty()?training_props:910003+result.size()});
        return result;
    }
    std::vector<TrainingMember> members{{1031,training_avatar_uid(inventory,1031),training_props}};
    const char* mode=std::getenv("HOLLOW_TRAINING_SQUAD");
    const std::string_view selection = mode ? std::string_view(mode) : std::string_view{};
    auto add = [&](std::uint32_t id) {
        members.push_back({id,training_avatar_uid(inventory,id),910003+members.size()});
    };
    if (selection=="caesar") add(1071);
    else if (selection=="lucia") add(1051);
    else if (selection=="stock") { add(1011); add(1081); }
    else if (selection=="1" || selection=="both") { add(1051); add(1071); }
    else if (!selection.empty() && selection!="0" && selection!="solo") {
        throw std::invalid_argument("HOLLOW_TRAINING_SQUAD: expected solo, caesar, lucia, stock or both");
    }
    return members;
}
Writer training_upserts(std::initializer_list<std::pair<std::uint64_t, Writer>> entries) {
    Writer out; out.u32(0u-static_cast<std::uint32_t>(entries.size()));
    for (const auto& [key,record]:entries) { out.u64(key); out.u8(0); out.append(record.bytes); }
    return out;
}
Writer training_scene_base(unsigned type, std::uint64_t uid, int id, std::uint64_t back, unsigned visits) {
    Writer w; w.u16(type); w.u64(uid); w.u32(id); w.u64(training_collection);
    w.u64(0); w.u64(back); w.u16(visits); w.u32(1); w.u16(0); w.u8(0);
    w.u32(0xffffffff); w.u32(0xffffffff); return w;
}
Writer training_hollow_record(const World& world, int event) {
    auto w=training_scene_base(2,training_hollow,event == 10101001 ? 10001 : 1990024,world.scene_uid(),2);
    w.u32(0);
    w.u64(0); w.u64(0);
    w.u32(1); w.string("Stress_Punish_RandomDebuff_Normal");
    w.u8(0); w.u32(0);
    w.u32(0); w.u32(0); w.u32(0);
    w.u32(0); w.u32(0); w.u32(0);
    w.u32(1); w.u32(1);
    w.u16(0); w.u16(22); w.u8(1); w.u64(0); w.u64(0); w.u16(0);
    w.u8(1); w.u32(1000); w.u64(22); w.string("OnEnd"); w.string("");
    w.u8(0); w.u8(0); w.u64(training_scene);
    w.u32(0);
    w.u32(0); w.u16(0); w.u8(0); w.u8(0);
    w.u32(0); w.u16(0);
    w.u8(0); w.u32(0);
    return w;
}
Writer training_delta(const World& world, int event, const std::vector<TrainingMember>& members, bool prepare_hollow = false) {
    Writer dungeon;
    dungeon.u64(training_collection); dungeon.u32(event == 10101001 ? 10001 : 1990024);
    dungeon.u64(training_hollow); dungeon.u64(time_ms()); dungeon.u8(0);
    dungeon.u64(world.scene_uid()); dungeon.u64(training_collection);
    dungeon.u32(0); dungeon.u64(0); dungeon.u64(0);
    dungeon.u32(event == 10101001 ? 10010001 : 1990024); dungeon.u64(training_hollow); dungeon.u32(0);
    dungeon.u8(0); dungeon.u32(0); dungeon.u32(0);
    dungeon.u32(static_cast<std::uint32_t>(members.size()));
    for (std::size_t i=0; i<members.size(); ++i) {
        dungeon.u8(static_cast<std::uint8_t>(i));
        dungeon.u64(members[i].uid); dungeon.u64(members[i].properties_uid); dungeon.u8(0);
        dungeon.u32(0); dungeon.u32(0); dungeon.u32(0); dungeon.u32(0);
    }
    dungeon.u32(0); dungeon.u64(world.player_uid()); dungeon.u16(2); dungeon.u8(0); dungeon.u32(526);
    auto fight=training_scene_base(3,training_scene,event,training_hollow,2);
    fight.u32(0); fight.u8(0); fight.u32(2281337);
    auto changes=properties({{1,training_upserts({{training_collection,dungeon}})},
      {2,training_upserts({{training_hollow,training_hollow_record(world,event)},{training_scene,fight}})}});
    const std::pair<unsigned,unsigned> props[]={{1001,0},{1002,100},{1003,0},{1004,0},{1019,10},{1020,1},{1005,0},{1006,0},{1007,0},{1008,0},{1009,0},{1010,0},{1011,0},{1012,0},{1013,1},{1014,1},{1015,0},{1016,0},{1017,4},{1018,10000},{1021,1},{1025,1},{1035,10000},{1041,10000},{1042,10000},{1043,1},{1044,1}};
    Writer sceneprops; sceneprops.u32(0u-static_cast<std::uint32_t>(sizeof(props)/sizeof(props[0])));
    for (auto [key,value]:props) { sceneprops.u64(training_hollow); sceneprops.u16(key); sceneprops.u8(0); sceneprops.u32(value); }
    return properties({{5,changes},{7,sceneprops},{10,integer(prepare_hollow ? training_hollow : training_scene,8)},{39,integer(prepare_hollow ? world.scene_uid() : training_hollow,8)}},true);
}
bool training_trigger() {
    const char* path=std::getenv("HOLLOW_TRAINING_TRIGGER");
    if (!path || !*path) return false;
    std::filesystem::path pending(path), claimed(path); claimed += ".processing";
    std::error_code ec;
    if (std::filesystem::exists(claimed,ec) || ec) return false;
    std::filesystem::rename(pending,claimed,ec); if(ec) return false;
    std::ifstream file(claimed); std::string command, extra;
    bool valid=bool(file>>command) && command=="start" && !(file>>extra);
    file.close(); std::filesystem::remove(claimed,ec);
    if (!valid) std::cerr<<"Invalid fight trigger\n";
    return valid;
}
void training_enter(Writer& out, const World& world, int event, View normal, const std::vector<std::uint32_t>& selected = {}) {
    Reader r(normal); if(r.le(2)!=1) throw std::invalid_argument("training profile version");
    const auto count=r.le(2); std::vector<TrainingMember> members;
    for(unsigned i=0;i<count;++i) {auto tag=r.le(2);auto n=r.le(4);auto value=r.read(n);if(tag==4)members=training_members(value,selected);} r.finish();
    if(members.empty())throw std::invalid_argument("training inventory missing");
    auto delta=training_delta(world,event,members,true);

    for (const auto& member:members) {
        Writer hp;hp.u64(member.uid);hp.u8(1);hp.u32(2);hp.u16(1);hp.u32(440);hp.u16(111);hp.u32(440);
        append_notification(out,static_cast<Opcode>(129),hp);
    }
    Writer state;state.u64(world.player_uid());state.data(delta.bytes);append_notification(out,Opcode::player_info_changed,state);

    Writer position;position.u64(world.player_uid());position.u32(1);position.u16(22);
    append_notification(out,static_cast<Opcode>(141),position);
    Writer fight_state;fight_state.u64(world.player_uid());
    fight_state.data(properties({{10,integer(training_scene,8)},{39,integer(training_hollow,8)}},true).bytes);
    append_notification(out,Opcode::player_info_changed,fight_state);
    Writer p;p.u64(world.player_uid());p.u64(training_scene);p.u16(3);
    p.u16(1);p.u16(2);p.u32(0);p.u32(0);p.u16(0);
    p.u16(2);p.u32(1);write_pose(p,Pose{},true);p.u16(0);p.u32(0);p.u64(time_ms());p.u32(0);p.u32(6000);
    append_notification(out,Opcode::enter_scene,p);
}

const reference_data::Section* section_data(int section) {
    for (const auto& value:reference_data::sections) if (value.id == section) return &value;
    return nullptr;
}
const reference_data::Event* event_data(int section, std::uint64_t uid, std::int32_t graph) {
    for (const auto& e:reference_data::events)
        if (e.section == section && e.uid == uid && (graph == 0 || e.graph == graph)) return &e;
    return nullptr;
}
std::int32_t signed32(Reader& reader) {
    return std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(reader.le(4)));
}
void read_int_list(Reader& reader, std::size_t count) {
    if (count > 4096 || reader.remaining() != count * 4) throw std::invalid_argument("invalid integer list");
    reader.read(count * 4);
}

Writer enter_scene(const World& world, std::uint16_t visits, bool transition = false) {
    Writer result;
    result.u64(world.player_uid());
    result.u64(world.scene_uid());
    result.u16(1);
    result.u16(1);
    result.u16(2);
    result.u32(0);
    result.u32(0);
    result.u16(0);
    result.u16(visits);
    result.u32(world.settings().section);
    write_pose(result, world.pose(), true);
    result.u16(transition ? 1 : 0);
    result.u32(0);
    result.u64(time_ms());
    result.u32(0);
    result.u32(6000);
    return result;
}

void append_world_entry(Writer& output, const World& world, std::uint16_t visits, View snapshot, bool transition = false) {
    Writer state;
    state.u64(world.player_uid());
    state.data(snapshot);
    append_notification(output, Opcode::enter_section, integer(world.settings().section, 4));
    Writer units;
    if (const auto* data = section_data(world.settings().section)) {
        units.u64(world.scene_uid());
        units.append(data->packet.subspan(8));
    } else {
        units.u64(world.scene_uid()); units.u32(world.settings().section); units.u8(0); units.u32(0); units.u32(0);
        std::cerr << "[CBT1 NPC] section not present in reference tables\n";
    }
    append_notification(output, Opcode::sync_scene_units, units);
    append_notification(output, Opcode::player_info_changed, state);
    append_notification(output, Opcode::enter_scene, enter_scene(world, visits, transition));
    Writer clock;
    clock.u64(8 * 60 * 60 * 1000);
    clock.u64(0);
    append_notification(output, Opcode::sync_scene_time, clock);
}


bool known_section(int section) {
    for (int id: reference_data::known_sections) if (id == section) return true;
    return false;
}
bool take_local_teleport(World& world) {
    const auto* path = std::getenv("HOLLOW_WORLD_CONTROL");
    if (!path || !*path) return false;
    const std::filesystem::path pending(path);
    auto claimed = pending; claimed += ".processing";
    std::error_code ec;
    if (std::filesystem::exists(claimed, ec) || ec) return false;
    std::filesystem::rename(pending, claimed, ec);
    if (ec) return false;
    std::ifstream input(claimed);
    std::string command, extra;
    int section=0, scene_template=0;
    Pose pose{};
    bool valid = static_cast<bool>(input >> command >> section >> scene_template >> pose.position.x >> pose.position.y >> pose.position.z);

    if (valid) {
        input >> std::ws;
        if (!input.eof()) {
            if (!(input >> pose.rotation.y) || (input >> extra)) valid = false;
        }
    }
    input.close();
    std::filesystem::remove(claimed, ec);
    if (!valid || command != "teleport" || (section != world.settings().section && !known_section(section)) ||
        !std::isfinite(pose.position.x) || !std::isfinite(pose.position.y) || !std::isfinite(pose.position.z) ||
        !world.settings().contains(pose.position) || !world.teleport(section,scene_template,pose)) {
        std::cerr << "[CBT1 ADMIN] teleport rejected: unknown section, different template, invalid pose or bounds\n";
        return false;
    }
    std::cerr << "[CBT1 ADMIN] teleport section=" << section << " template=" << scene_template << " scene_uid=" << world.scene_uid() << "\n";
    return true;
}

}

FrameSize frame_size(View prefix) {
    Reader reader(prefix);
    reader.le(2);
    const auto body_size = reader.le(4);
    const auto declared_header = reader.le(2);
    if (declared_header != header_size || body_size < 6 || body_size > max_body_size) {
        throw std::invalid_argument("invalid frame size");
    }
    return {static_cast<std::size_t>(body_size)};
}

Bytes Session::receive(View frame) {
    const auto size = frame_size(frame);
    if (frame.size() != size.total()) {
        throw std::invalid_argument("frame length mismatch");
    }
    Reader header(frame.subspan(prefix_size, header_size));
    header.le(4);
    if (header.le(1) != request_flag) {
        throw std::invalid_argument("only request frames are accepted");
    }
    const auto request = header.le(8);
    Reader body(frame.subspan(prefix_size + header_size));
    const auto opcode = static_cast<Opcode>(body.le(2));
    const auto payload_size = body.be32();
    Reader payload(body.read(payload_size));

    Writer output;
    Writer reply;
    auto error = success;
    bool response_first = false;
    try {
    switch (opcode) {
    case Opcode::login: {
        for (int field = 0; field < 4; ++field) {
            payload.skip_string();
        }
        payload.finish();
        if (logged_in_) {
            error = repeated_login;
            reply.data({});
        } else {
            reply.data(account(world_).bytes);
            logged_in_ = true;
        }
        break;
    }
    case Opcode::create_player:
        payload.finish();
        error = logged_in_ ? success : failed;
        reply.u64(logged_in_ ? world_.player_uid() : 0);
        break;
    case Opcode::enter_world:
    case Opcode::reenter_world: {
        const auto entry_size = payload.remaining();
        if (logged_in_ && (entry_size == 529 || entry_size == 560)) {
            payload.read(entry_size);
        }
        payload.finish();
        if (!logged_in_) {
            error = failed;
            reply.data({});
            break;
        }
        if (visits_ != std::numeric_limits<std::uint16_t>::max()) {
            ++visits_;
        }
        entered_ = true;
        training_active_ = false;
        const auto snapshot = player(world_, visits_);
        append_world_entry(output, world_, visits_, snapshot.bytes);
        reply.data(snapshot.bytes);
        break;
    }
    case Opcode::save_position: {
        const Pose requested{read_vector(payload), read_vector(payload)};
        payload.finish();
        if (!entered_ || (!training_active_ && !world_.move(requested))) {
            error = invalid_parameter;
        }
        break;
    }
    case Opcode::pause_main_city_time: {
        const auto pause = payload.le(1);
        payload.finish();
        if (pause > 1 || !entered_) {
            error = invalid_parameter;
        }

        if (request == 0) break;
        break;
    }
    case Opcode::player_operation: {

        payload.le(2);
        payload.le(2);
        payload.le(4);
        payload.finish();
        if (!entered_) error = failed;

        if (request == 0) break;
        break;
    }
    case Opcode::modify_nickname: {
        const auto name = payload.read_string();
        const auto avatar = signed32(payload); payload.finish();
        if (!entered_ || name.empty() || name.size() > 64 || (avatar != 2021 && avatar != 2011 && avatar != 1021 && avatar != world_.settings().avatar)) {
            error = invalid_parameter; break;
        }
        world_.set_identity(name, avatar);
        Writer state; state.u64(world_.player_uid());
        state.data(properties({{29,text(name)},{38,integer(avatar,4)}},true).bytes);
        append_notification(output, Opcode::player_info_changed,state);
        break;
    }
    case Opcode::leave_dungeon: {
        const auto uid = payload.le(8); payload.le(8); payload.finish();
        if (!entered_ || uid != world_.player_uid()) { error=invalid_parameter; break; }
        if (visits_ != std::numeric_limits<std::uint16_t>::max()) ++visits_;
        training_active_=false;
        auto snapshot=player(world_,visits_);
        append_world_entry(output,world_,visits_,snapshot.bytes);
        break;
    }
    case Opcode::refresh_yorozuya:
        payload.finish(); if (!entered_) error=failed; break;
    case Opcode::del_new_map: {
        const auto type=payload.le(2);
        if (reference_data::map_marker >= 0 && payload.le(1) != static_cast<unsigned>(reference_data::map_marker)) {
            throw std::invalid_argument("invalid map collection marker");
        }
        const auto count=payload.le(4);
        read_int_list(payload,count);
        if (!entered_ || type < 1 || type > 5) error=invalid_parameter;
        break;
    }
    case Opcode::battle_report: {
        const auto count=payload.le(4);
        if (count>4096 || payload.remaining()!=count*(reference_data::battle_struct_count ? 12 : 10))
            throw std::invalid_argument("invalid battle report list");
        std::int32_t index=-1;
        for (std::size_t i=0;i<count;++i) {
            if (reference_data::battle_struct_count && payload.le(2)!=3) throw std::invalid_argument("invalid report struct");
            index=signed32(payload); payload.le(2); payload.le(4);
        }
        if (!entered_ || index < -1 || index==std::numeric_limits<std::int32_t>::max()) { error=invalid_parameter; reply.u32(0); }
        else reply.u32(static_cast<std::uint32_t>(index+1));
        break;
    }
    case Opcode::interact: {
        const auto uid=payload.le(8); const auto type=payload.le(2); const auto graph=signed32(payload);
        const auto action=payload.le(2); payload.finish();
        const auto* section=section_data(world_.settings().section);
        if (!entered_ || type!=0 || action>2 || !section || std::find(section->uids.begin(),section->uids.end(),uid)==section->uids.end()) { error=2; break; }
        if (action==2) {

            bool handled_door = false;
            for (const auto& door : city_doors::entries) {
                if (door.section != world_.settings().section || door.uid != uid || (graph != 0 && door.graph != graph)) continue;
                handled_door = true;
                Pose destination{{door.x, door.y, door.z}, {0, door.yaw, 0}};
                if (!world_.teleport(door.destination, world_.settings().scene_template, destination)) { error=invalid_parameter; break; }
                if (visits_ != std::numeric_limits<std::uint16_t>::max()) ++visits_;
                const auto snapshot=player(world_,visits_,true);
                append_world_entry(output,world_,visits_,snapshot.bytes,true);
                response_first = true;
                break;
            }
            if (handled_door) break;
            const auto* e=event_data(world_.settings().section,uid,graph);
            if (!e) { error=failed; std::cerr << "[CBT1 NPC] interaction blocked by no-story policy: " << graph << "\n"; break; }
            Writer event; event.append(e->start); append_notification(output,Opcode::sync_event_info,event);
        }
        break;
    }
    case Opcode::run_event_graph: {
        const auto type=payload.le(2); const auto uid=payload.le(8); const auto graph=signed32(payload); const auto event_id=signed32(payload);
        const auto count=payload.le(4); read_int_list(payload,count);
        const auto* e=event_data(world_.settings().section,uid,graph);
        if (!entered_ || type!=2 || event_id!=100 || !e) { error=failed; break; }
        Writer event; event.append(e->run); append_notification(output,Opcode::sync_event_info,event); break;
    }
    case Opcode::finish_event: {
        const auto type=payload.le(2); const auto uid=payload.le(8); const auto graph=signed32(payload); const auto event_id=signed32(payload);
        payload.le(1); const auto count=payload.le(4);
        if (count>256) throw std::invalid_argument("invalid event return map");
        for (std::size_t i=0;i<count;++i) { payload.skip_string(); payload.le(4); }
        payload.finish();
        const auto* e=event_data(world_.settings().section,uid,graph);
        if (!entered_ || type!=2 || event_id!=100 || !e) { error=failed; break; }
        Writer event; event.append(e->finish); append_notification(output,Opcode::sync_event_info,event); break;
    }
    case Opcode::server_time:
        payload.finish();
        reply.u64(time_ms());
        reply.u64(0);
        break;
    case Opcode::mail_list:
        payload.finish();
        reply.u32(0);
        break;
    case Opcode::keep_alive:
        payload.finish();
        if (entered_ && !training_active_ && take_local_teleport(world_)) {
            if (visits_ != std::numeric_limits<std::uint16_t>::max()) ++visits_;
            const auto snapshot=player(world_,visits_,true);
            append_world_entry(output,world_,visits_,snapshot.bytes,true);
        }
        break;
    case Opcode::dismiss_level_tip:
        payload.finish();
        break;
    default:
        return {};
    }
    if (entered_ && !training_active_ && error == success && output.bytes.empty() &&
        (opcode == Opcode::keep_alive || opcode == Opcode::server_time ||
         opcode == Opcode::save_position || opcode == Opcode::player_operation ||
         opcode == Opcode::pause_main_city_time) && std::getenv("HOLLOW_TRAINING")) {
        if (training_trigger()) {
            const int event=training_event();
            if (event) {
                const auto snapshot=player(world_,visits_);
                training_enter(output,world_,event,snapshot.bytes);
                training_active_=true;
                response_first=true;
            }
        }
    }
    } catch (const std::exception& e) {
        throw std::invalid_argument("opcode=" + std::to_string(static_cast<unsigned>(opcode)) +
            " request=" + std::to_string(request) + " payload=" + std::to_string(payload_size) +
            " consumed=" + std::to_string(payload.consumed()) + " remaining=" +
            std::to_string(payload.remaining()) + ": " + e.what());
    }
    if (request != 0 && response_first) {

        Writer ordered;
        append_reply(ordered, request, error, reply);
        ordered.append(output.bytes);
        return std::move(ordered.bytes);
    }
    if (request != 0) append_reply(output, request, error, reply);
    return std::move(output.bytes);
}


namespace {
std::uint32_t console_agent(std::string name) {
    for (auto& ch : name) if (ch >= 'A' && ch <= 'Z') ch += 'a'-'A';
    static const std::map<std::string,std::uint32_t> names{
        {"anby",1011},{"nekomata",1021},{"nicole",1031},{"soldier11",1041},
        {"lucia",1051},{"corin",1061},{"caesar",1071},{"billy",1081},
        {"miyabi",1091},{"ookumamari",1101},{"anton",1111},{"ben",1121},
        {"soukaku",1131},{"lycaon",1141},{"lucy",1151},{"lighter",1161},
        {"lisa",1171},{"burnice",1181},{"leader_test",1191},
        {"wise",2011},{"belle",2021},
        {"николь",1031},{"люция",1051},{"люсия",1051},{"цезарь",1071},
        {"энби",1011},{"билли",1081}};
    if (auto it=names.find(name);it!=names.end()) return it->second;
    if (name.empty() || name.size()>5 || !std::all_of(name.begin(),name.end(),[](char c){return c>='0'&&c<='9';}))
        throw std::invalid_argument("unknown agent: "+name);
    auto id=static_cast<std::uint32_t>(std::stoul(name));
    if (id==0) throw std::invalid_argument("invalid agent ID");
    return id;
}
void validate_console_agents(const World& world, std::uint16_t visits, const std::vector<std::uint32_t>& ids) {
    const auto snapshot=player(world,visits);
    Reader r(snapshot.bytes);
    if(r.le(2)!=1) throw std::invalid_argument("profile version");
    const auto count=r.le(2);
    bool found=false;
    for(unsigned i=0;i<count;++i) {
        auto tag=r.le(2); auto n=r.le(4); auto v=r.read(n);
        if(tag==4) { for(auto id:ids) training_avatar_uid(v,id); found=true; }
    }
    r.finish();
    if(!found) throw std::invalid_argument("inventory unavailable");
}

Writer console_hall_delta(const World& world, std::uint16_t visits, std::uint64_t previous) {
    Writer pos,rot;
    write_vector(pos,world.pose().position,false); write_vector(rot,world.pose().rotation,false);
    auto spawn=properties({{1,pos},{2,rot},{3,integer(world.settings().section,4)}});
    auto changes=properties({{1,modify_entry(world.collection_uid(),scene_collection_record(world,visits))},
        {2,modify_entry(world.scene_uid(),scene_record(world,visits,false))}});
    return properties({{5,changes},{10,integer(world.scene_uid(),8)},{17,spawn},
        {38,integer(world.avatar(),4)},{39,integer(previous,8)}},true);
}
}

Bytes Session::console(std::string line) {
    if (!entered_) throw std::invalid_argument("enter the city first");
    std::replace(line.begin(),line.end(),',',' ');
    std::istringstream input(line);
    std::string cmd; input>>cmd;
    for(auto& c:cmd) if(c>='A'&&c<='Z') c+='a'-'A';
    std::vector<std::string> args;
    for(std::string a;input>>a;) args.push_back(a);
    auto print_squad=[&] {
        std::cout<<"[console] next squad:";
        for(auto id:console_squad_) std::cout<<' '<<id;
        std::cout<<std::endl;
    };
    if(cmd=="status") {
        if(!args.empty()) throw std::invalid_argument("usage: status");
        std::cout<<"[console] last requested scene: "<<(training_active_?"Fight":"Hall")
                 <<" | city avatar="<<world_.avatar()<<" | section="<<world_.settings().section<<std::endl;
        print_squad(); return {};
    }
    if(cmd=="squad" || cmd=="team") {
        if(args.empty()) {print_squad();return {};}
        std::vector<std::uint32_t> ids;
        if(args.size()==1 && args[0]=="stock") ids={1031,1011,1081};
        else if(args.size()==1 && args[0]=="both") ids={1031,1071,1051};
        else if(args.size()==1 && args[0]=="solo") ids={1031};
        else for(auto& a:args) ids.push_back(console_agent(a));
        if(ids.empty() || ids.size()>3) throw std::invalid_argument("squad requires 1-3 agents");
        for(std::size_t i=0;i<ids.size();++i) {
            if(ids[i]==2011 || ids[i]==2021) throw std::invalid_argument("proxies cannot join combat");
            if(std::find(ids.begin(),ids.begin()+i,ids[i])!=ids.begin()+i) throw std::invalid_argument("duplicate squad member");
        }
        validate_console_agents(world_,visits_,ids);
        console_squad_=std::move(ids); print_squad();
        std::cout<<"[console] applies on next fight start"<<std::endl; return {};
    }
    Writer out;
    if(cmd=="fight" || cmd=="battle") {
        if(args.size()>1 || (!args.empty() && args[0]!="start" && args[0]!="stop" && args[0]!="exit"))
            throw std::invalid_argument("usage: fight [start|stop]");
        const bool start=args.empty()?!training_active_:args[0]=="start";
        if(start==training_active_) {std::cout<<"[console] already requested"<<std::endl;return {};}
        if(start) {
            const auto snapshot=player(world_,visits_);
            training_enter(out,world_,10101001,snapshot.bytes,console_squad_);
            training_active_=true;
            std::cout<<"[console] Fight requested"<<std::endl;
        } else {
            if(visits_!=std::numeric_limits<std::uint16_t>::max()) ++visits_;
            const auto snapshot=console_hall_delta(world_,visits_,training_scene);
            append_world_entry(out,world_,visits_,snapshot.bytes,false);
            training_active_=false;
            std::cout<<"[console] Hall requested"<<std::endl;
        }
        return std::move(out.bytes);
    }
    if(cmd=="avatar" || cmd=="character" || cmd=="char") {
        if(args.empty()) {std::cout<<"[console] city avatar="<<world_.avatar()<<std::endl;return {};}
        if(args.size()!=1) throw std::invalid_argument("usage: avatar <name|id>");
        if(training_active_) throw std::invalid_argument("exit fight before changing city avatar");
        auto id=console_agent(args[0]);
        validate_console_agents(world_,visits_,{id});
        auto previous=world_.avatar();
        if(id==static_cast<std::uint32_t>(previous)) {std::cout<<"[console] already selected"<<std::endl;return {};}
        auto oldvisits=visits_;
        world_.set_identity(world_.nickname(),static_cast<std::int32_t>(id));
        try {
            if(visits_!=std::numeric_limits<std::uint16_t>::max()) ++visits_;
            const auto snapshot=console_hall_delta(world_,visits_,world_.scene_uid());
            append_world_entry(out,world_,visits_,snapshot.bytes,false);
        } catch(...) {world_.set_identity(world_.nickname(),previous);visits_=oldvisits;throw;}
        std::cout<<"[console] city avatar="<<id<<"; Hall refresh requested (relogin if client keeps old model)"<<std::endl;
        return std::move(out.bytes);
    }
    throw std::invalid_argument("unknown command; type help");
}

}
