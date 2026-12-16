#include "server.hpp"
#include "cbt1.hpp"

#include <event2/buffer.h>
#include <event2/bufferevent.h>
#include <event2/event.h>
#include <event2/http.h>
#include <event2/listener.h>
#include <event2/util.h>
#include <json/json.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <windows.h>
#else
#include <netinet/in.h>
#include <poll.h>
#include <unistd.h>
#include <cerrno>
#endif
#include <algorithm>
#include <csignal>
#include <sstream>
#include <iostream>
#include <memory>
#include <random>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace hollow {
namespace {

template <class T, void (*Free)(T*)>
using EventPtr = std::unique_ptr<T, decltype(Free)>;

constexpr auto app_path = "/design_data/NAP_Publish_AppStore_0.1.0/oversea/config.bin";
constexpr auto list_path = "/design_data/NAP_Publish_AppStore_0.1.0/oversea/serverlist.bin";
constexpr auto resource_root = "/game_res/NAP_Publish/output_147608_1361f678bc/client/";
constexpr std::size_t max_write_buffer = 1024 * 1024;
constexpr std::size_t max_connections = 32;

std::string json_string(const Json::Value& data) {
    Json::StreamWriterBuilder writer;
    writer["indentation"] = "";
    writer["emitUTF8"] = false;
    return Json::writeString(writer, data);
}

std::string encode_config(std::string_view json) {
    std::random_device random;
    std::uniform_int_distribution<int> digit(0, 9);
    std::string key(16, '0');
    for (auto& ch : key) {
        ch = static_cast<char>('0' + digit(random));
    }

    std::string output(1, static_cast<char>(key.size()));
    output.append(key);
    output.append(4, '\0');
    const auto size = static_cast<std::uint32_t>(2 * json.size());
    for (int index = 0; index < 4; ++index) {
        output.push_back(static_cast<char>((size >> (8 * index)) & 0xff));
    }
    for (std::size_t index = 0; index < json.size(); ++index) {
        output.push_back(json[index] ^ key[index % key.size()]);
        output.push_back('\0');
    }
    return output;
}

void reply(evhttp_request* request, int status, const char* type, std::string_view content) {
    EventPtr<evbuffer, evbuffer_free> body(evbuffer_new(), evbuffer_free);
    if (!body || evbuffer_add(body.get(), content.data(), content.size()) != 0) {
        evhttp_send_error(request, 500, nullptr);
        return;
    }
    evhttp_add_header(evhttp_request_get_output_headers(request), "Content-Type", type);
    evhttp_send_reply(request, status, nullptr, body.get());
}

void reply_json(evhttp_request* request, const Json::Value& value) {
    reply(request, 200, "application/json", json_string(value));
}

Json::Value sdk_success(const Json::Value& data) {
    Json::Value response;
    response["data"] = data;
    response["message"] = "OK";
    response["retcode"] = 0;
    return response;
}

Json::Value gateway_success(const Json::Value& data) {
    Json::Value response;
    response["ErrorCode"] = 0;
    response["ErrorMsg"] = Json::nullValue;
    response["Ext"] = data;
    return response;
}

struct Connection {
    EventPtr<bufferevent, bufferevent_free> socket;
    cbt1::Session session;
    bool handshake{};
};

struct Server {
    World world;
    std::string manifest;
    std::unordered_map<bufferevent*, Connection> connections;
};

std::string normalize_path(std::string_view input) {
    std::string path;
    for (char ch : input) {
        if (ch != '/' || path.empty() || path.back() != '/') {
            path.push_back(ch);
        }
    }
    return path;
}

void handle_http(evhttp_request* request, Server& server) {
    const std::string_view uri = evhttp_request_get_uri(request);
    const auto path = normalize_path(uri.substr(0, uri.find('?')));
    const auto method = evhttp_request_get_command(request);
    std::cout << "SDK " << (method == EVHTTP_REQ_GET ? "GET " : "POST ") << path << std::endl;
    const auto& settings = server.world.settings();
    const auto sdk_url = "http://127.0.0.1:" + std::to_string(settings.sdk_port);
    const auto manifest_route = std::string(resource_root) + "StandaloneWindows64/oversea/versions.bundle";

    if (method == EVHTTP_REQ_GET && path == manifest_route) {
        reply(request, 200, "application/octet-stream", server.manifest);
    } else if (method == EVHTTP_REQ_GET && path == app_path) {
        Json::Value config;
        auto& version = config["InfoGroups"]["StandaloneWindows64"]["VersionInfoGroups"]["0.1.0"];
        version["MinVersion"] = "0.1.0";
        version["LatestVersion"] = "0.1.18";
        version["GameResUrl"] = sdk_url + resource_root;
        version["DesignDataUrl"] = sdk_url + "/";
        version["ServerListUrl"] = sdk_url + list_path;
        reply(request, 200, "application/octet-stream", encode_config(json_string(config)));
    } else if (method == EVHTTP_REQ_GET && path == list_path) {
        Json::Value entry;
        entry["sid"] = 142;
        entry["serverName"] = "nicoleboobsPS";
        entry["ip"] = "127.0.0.1";
        entry["port"] = std::to_string(settings.sdk_port);
        entry["noticeRegion"] = "nap_glb_cbus01";
        entry["protocol"] = "http";
        entry["$Type"] = "MoleMole.ServerListInfo";
        Json::Value list(Json::arrayValue);
        list.append(entry);
        reply(request, 200, "application/octet-stream", encode_config(json_string(list)));
    } else if (method == EVHTTP_REQ_POST && path == "/account/account_server") {
        Json::Value data;
        data["Address"] = "127.0.0.1:" + std::to_string(settings.game_port) + "/0";
        reply_json(request, gateway_success(data));
    } else if (method == EVHTTP_REQ_POST && path == "/account/token") {
        Json::Value data;
        data["Birthday"] = "01.01";
        data["Country"] = "RU";
        data["Token"] = "local-freeroam";
        reply_json(request, gateway_success(data));
    } else if (method == EVHTTP_REQ_POST && path == "/account/risky/api/check") {
        Json::Value data;
        data["id"] = "local";
        data["action"] = "ACTION_NONE";
        data["geetest"] = Json::nullValue;
        reply_json(request, sdk_success(data));
    } else if (method == EVHTTP_REQ_POST &&
               (path == "/nap_global/mdk/shield/api/login" || path == "/nap_global/mdk/shield/api/verify")) {
        Json::Value data;
        data["account"]["area_code"] = "**";
        data["account"]["email"] = "Local";
        data["account"]["country"] = "RU";
        data["account"]["is_email_verify"] = "1";
        data["account"]["token"] = "local-freeroam";
        data["account"]["uid"] = "1";
        data["device_grant_required"] = false;
        data["reactivate_required"] = false;
        data["realperson_required"] = false;
        data["safe_mobile_required"] = false;
        reply_json(request, sdk_success(data));
    } else if (method == EVHTTP_REQ_POST && path == "/nap_global/combo/granter/login/v2/login") {
        Json::Value data;
        data["account_type"] = 1;
        data["combo_id"] = "1";
        data["combo_token"] = std::string(40, '0');
        data["data"] = "{\"guest\":false}";
        data["heartbeat"] = false;
        data["open_id"] = "1";
        reply_json(request, sdk_success(data));
    } else {
        evhttp_send_error(request, 404, nullptr);
    }
}

void http_callback(evhttp_request* request, void* context) noexcept {
    try {
        handle_http(request, *static_cast<Server*>(context));
    } catch (const std::exception& error) {
        std::cerr << "SDK: " << error.what() << '\n';
        evhttp_send_error(request, 500, nullptr);
    }
}

void process_game_data(bufferevent* socket, Connection& connection) {
    auto* input = bufferevent_get_input(socket);
    if (!connection.handshake) {
        if (evbuffer_get_length(input) < 2) {
            return;
        }
        evbuffer_drain(input, 2);
        connection.handshake = true;
    }
    while (evbuffer_get_length(input) >= cbt1::prefix_size) {
        const auto* prefix = evbuffer_pullup(input, cbt1::prefix_size);
        if (prefix == nullptr) {
            throw std::runtime_error("cannot read packet header");
        }
        const auto size = cbt1::frame_size({prefix, cbt1::prefix_size}).total();
        if (evbuffer_get_length(input) < size) {
            return;
        }
        const auto* frame = evbuffer_pullup(input, static_cast<ev_ssize_t>(size));
        if (frame == nullptr) {
            throw std::runtime_error("cannot read packet body");
        }
        const auto reply = connection.session.receive({frame, size});
        evbuffer_drain(input, size);
        const auto pending = evbuffer_get_length(bufferevent_get_output(socket));
        if (reply.size() + pending > max_write_buffer) {
            throw std::runtime_error("game client stopped reading");
        }
        if (!reply.empty() && bufferevent_write(socket, reply.data(), reply.size()) != 0) {
            throw std::runtime_error("cannot write game reply");
        }
    }
}

void game_read(bufferevent* socket, void* context) noexcept {
    auto& server = *static_cast<Server*>(context);
    try {
        process_game_data(socket, server.connections.at(socket));
    } catch (const std::exception& error) {
        std::cerr << "Game connection closed: " << error.what() << '\n';
        server.connections.erase(socket);
    }
}

void game_event(bufferevent* socket, short events, void* context) noexcept {
    if (events & (BEV_EVENT_EOF | BEV_EVENT_ERROR | BEV_EVENT_TIMEOUT)) {
        static_cast<Server*>(context)->connections.erase(socket);
    }
}

void accept_game(evconnlistener* listener, evutil_socket_t fd, sockaddr*, int, void* context) noexcept {
    auto& server = *static_cast<Server*>(context);
    if (server.connections.size() >= max_connections) {
        evutil_closesocket(fd);
        return;
    }
    auto* raw = bufferevent_socket_new(evconnlistener_get_base(listener), fd, BEV_OPT_CLOSE_ON_FREE);
    if (raw == nullptr) {
        evutil_closesocket(fd);
        return;
    }
    EventPtr<bufferevent, bufferevent_free> socket(raw, bufferevent_free);
    try {
        server.connections.emplace(raw, Connection{std::move(socket), cbt1::Session(server.world)});
        bufferevent_setcb(raw, game_read, nullptr, game_event, context);
        bufferevent_setwatermark(raw, EV_READ, 0, cbt1::max_body_size + cbt1::prefix_size + cbt1::header_size);
        const timeval idle{120, 0};
        bufferevent_set_timeouts(raw, &idle, &idle);
        if (bufferevent_enable(raw, EV_READ | EV_WRITE) != 0) {
            server.connections.erase(raw);
        }
    } catch (const std::exception& error) {
        std::cerr << "Game listener: " << error.what() << '\n';
        server.connections.erase(raw);
    }
}


void print_console_help() {
    std::cout << "\n=== nicoleboobsPS / console ===\n"
        "help                         commands\n"
        "fight [start|stop]           toggle training arena / return to city\n"
        "avatar nicole                set city avatar (name or ID)\n"
        "squad nicole caesar lucia    set 1-3 agents for next fight\n"
        "squad stock | both | solo    presets\n"
        "status                       last requested scene, avatar, squad\n"
        "agents                       known agent names and IDs\n"
        "quit                         stop server\n" << std::endl;
}
void handle_console(Server& server, std::string line, event_base* loop) {
    std::istringstream input(line); std::string cmd, extra;
    if(!(input>>cmd)) return;
    for(auto& ch:cmd) if(ch>='A'&&ch<='Z') ch+='a'-'A';
    if(cmd=="help" || cmd=="?") {print_console_help();return;}
    if(cmd=="agents") {
        std::cout<<"1011 anby | 1021 nekomata | 1031 nicole | 1041 soldier11\n"
          "1051 lucia | 1061 corin | 1071 caesar | 1081 billy | 1091 miyabi\n"
          "1101 ookumamari | 1111 anton | 1121 ben | 1131 soukaku | 1141 lycaon\n"
          "1151 lucy | 1161 lighter | 1171 lisa | 1181 burnice | 1191 leader_test\n"
          "2011 wise | 2021 belle (city only if registered)\n"
          "Experimental IDs require installed inventory entries and compatible assets."<<std::endl;return;
    }
    if(cmd=="quit" || cmd=="shutdown") {
        if(input>>extra) throw std::invalid_argument("usage: quit");
        event_base_loopbreak(loop);return;
    }
    Connection* target=nullptr;
    for(auto& [socket,c]:server.connections) if(c.session.entered()) {
        if(target) throw std::invalid_argument("multiple logged-in sessions; close extra clients");
        target=&c;
    }
    if(!target) throw std::invalid_argument("no player in world; log in first");
    auto* socket=target->socket.get();
    if(evbuffer_get_length(bufferevent_get_output(socket))>max_write_buffer/2)
        throw std::runtime_error("client output busy; retry after loading");
    const auto bytes=target->session.console(std::move(line));
    if(!bytes.empty() && (bytes.size()+evbuffer_get_length(bufferevent_get_output(socket))>max_write_buffer ||
            bufferevent_write(socket,bytes.data(),bytes.size())!=0)) {
        server.connections.erase(socket);
        throw std::runtime_error("cannot send command; reconnect client");
    }
}
struct ConsoleInput {
    Server& server; event_base* loop; event* timer{};
    std::string pending; bool discard{}; bool input_closed{};
};
#ifdef _WIN32
volatile LONG shutdown_requested = 0;

BOOL WINAPI console_control(DWORD type) {
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT || type == CTRL_CLOSE_EVENT) {
        InterlockedExchange(&shutdown_requested, 1);
        return TRUE;
    }
    return FALSE;
}
#endif

void process_console_bytes(ConsoleInput& c, const char* buf, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
        if (buf[i] == '\n') {
            if (!c.discard) {
                try { handle_console(c.server, std::move(c.pending), c.loop); }
                catch (const std::exception& e) { std::cerr << "[console] " << e.what() << std::endl; }
            }
            c.pending.clear();
            c.discard = false;
        } else if (buf[i] == '\r') {
            continue;
        } else if (buf[i] == '\b') {
            if (!c.pending.empty() && !c.discard) c.pending.pop_back();
        } else if (!c.discard) {
            if (c.pending.size() >= 4096) {
                c.pending.clear();
                c.discard = true;
                std::cerr << "[console] command too long\n";
            } else c.pending += buf[i];
        }
    }
}

void poll_console(evutil_socket_t, short, void* context) noexcept {
    auto& c = *static_cast<ConsoleInput*>(context);
#ifdef _WIN32
    if (InterlockedCompareExchange(&shutdown_requested, 0, 0)) {
        event_base_loopbreak(c.loop);
        return;
    }
    if (c.input_closed) return;
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    if (input == INVALID_HANDLE_VALUE || input == nullptr) return;
    DWORD mode = 0;
    if (GetConsoleMode(input, &mode)) {
        DWORD available = 0;
        if (!GetNumberOfConsoleInputEvents(input, &available)) return;
        while (available-- > 0) {
            INPUT_RECORD record{};
            DWORD count = 0;
            if (!ReadConsoleInputW(input, &record, 1, &count) || !count) break;
            if (record.EventType != KEY_EVENT || !record.Event.KeyEvent.bKeyDown) continue;
            const auto key = record.Event.KeyEvent;
            wchar_t wc = key.uChar.UnicodeChar;
            if (wc == L'\r') { std::cout << std::endl; const char ch = '\n'; process_console_bytes(c, &ch, 1); }
            else if (wc == L'\b') {
                if (!c.pending.empty() && !c.discard) { std::cout << "\b \b" << std::flush; const char ch = '\b'; process_console_bytes(c, &ch, 1); }
            } else if (wc >= 32 && wc <= 126) {
                char ch = static_cast<char>(wc);
                std::cout << ch << std::flush;
                process_console_bytes(c, &ch, 1);
            }
        }
    } else {
        DWORD type = GetFileType(input), available = 0;
        if (type == FILE_TYPE_PIPE) {
            if (!PeekNamedPipe(input, nullptr, 0, nullptr, &available, nullptr)) { c.input_closed = true; return; }
            if (!available) return;
        } else if (type == FILE_TYPE_DISK) available = 1024;
        else { c.input_closed = true; return; }
        char buf[1024]; DWORD count = 0;
        if (!ReadFile(input, buf, (std::min)(available, DWORD(sizeof(buf))), &count, nullptr) || !count) {
            c.input_closed = true; return;
        }
        process_console_bytes(c, buf, count);
    }
#else
    pollfd p{STDIN_FILENO, POLLIN, 0};
    int ready = ::poll(&p, 1, 0);
    if (ready <= 0) return;
    if (p.revents & (POLLERR | POLLNVAL)) { event_del(c.timer); return; }
    if (!(p.revents & (POLLIN | POLLHUP))) return;
    char buf[1024]; auto n = ::read(STDIN_FILENO, buf, sizeof(buf));
    if (n == 0) { event_del(c.timer); return; }
    if (n < 0) { if (errno != EINTR && errno != EAGAIN) event_del(c.timer); return; }
    process_console_bytes(c, buf, static_cast<std::size_t>(n));
#endif
}

#ifndef _WIN32
void stop_server(evutil_socket_t, short, void* context) noexcept {
    event_base_loopbreak(static_cast<event_base*>(context));
}

#endif

}

void serve(Settings settings, std::string manifest) {
#ifdef _WIN32
    struct Winsock {
        Winsock() { WSADATA data{}; if (WSAStartup(MAKEWORD(2, 2), &data) != 0) throw std::runtime_error("Cannot initialize Winsock"); }
        ~Winsock() { WSACleanup(); }
    } winsock;
    if (!SetConsoleCtrlHandler(console_control, TRUE)) throw std::runtime_error("Cannot register console handler");
    struct ConsoleHandler { ~ConsoleHandler() { SetConsoleCtrlHandler(console_control, FALSE); } } console_handler;
#endif
    EventPtr<event_base, event_base_free> loop(event_base_new(), event_base_free);
    if (!loop) {
        throw std::runtime_error("Cannot initialize the event loop");
    }
    Server server{World(settings), std::move(manifest), {}};
    EventPtr<evhttp, evhttp_free> http(evhttp_new(loop.get()), evhttp_free);
    if (!http || evhttp_bind_socket(http.get(), "127.0.0.1", settings.sdk_port) != 0) {
        throw std::runtime_error("Cannot bind the local SDK port");
    }
    evhttp_set_timeout(http.get(), 15);
    evhttp_set_max_headers_size(http.get(), 16 * 1024);
    evhttp_set_max_body_size(http.get(), 64 * 1024);
    evhttp_set_allowed_methods(http.get(), EVHTTP_REQ_GET | EVHTTP_REQ_POST);
    evhttp_set_gencb(http.get(), http_callback, &server);

    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    local.sin_port = htons(settings.game_port);
    EventPtr<evconnlistener, evconnlistener_free> game(
        evconnlistener_new_bind(loop.get(), accept_game, &server,
                               LEV_OPT_CLOSE_ON_FREE | LEV_OPT_REUSEABLE, -1,
                               reinterpret_cast<sockaddr*>(&local), sizeof(local)),
        evconnlistener_free);
    if (!game) {
        throw std::runtime_error("Cannot bind the local game port");
    }
#ifndef _WIN32
    EventPtr<event, event_free> interrupt(evsignal_new(loop.get(), SIGINT, stop_server, loop.get()), event_free);
    EventPtr<event, event_free> terminate(evsignal_new(loop.get(), SIGTERM, stop_server, loop.get()), event_free);
    if (!interrupt || !terminate || event_add(interrupt.get(), nullptr) != 0 ||
        event_add(terminate.get(), nullptr) != 0) {
        throw std::runtime_error("Cannot register shutdown signals");
    }
#endif
    std::cout << "nicoleboobsPS. SDK 127.0.0.1:" << settings.sdk_port
              << ", game 127.0.0.1:" << settings.game_port << std::endl;
    ConsoleInput console{server, loop.get(), nullptr, {}, false, false};
    EventPtr<event,event_free> console_timer(event_new(loop.get(),-1,EV_PERSIST,poll_console,&console),event_free);
    const timeval console_interval{0,100000};
    if (!console_timer || event_add(console_timer.get(),&console_interval)!=0) throw std::runtime_error("Cannot initialize console");
    console.timer=console_timer.get();
    print_console_help();
    if (event_base_dispatch(loop.get()) < 0) {
        throw std::runtime_error("Event loop failed");
    }
}

}
