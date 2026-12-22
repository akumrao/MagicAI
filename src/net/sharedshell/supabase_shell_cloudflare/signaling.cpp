#include "signaling.h"
#define CPPHTTPLIB_OPENSSL_SUPPORT
#include "httplib.h"
#include <iostream>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <regex>
#include <json/json.hpp>

#include "base/logger.h"

using namespace base;
using json = nlohmann::json;

std::unique_ptr<SignalingClient> signaling_client = nullptr;

namespace {

constexpr size_t kMaxLoggedBodyChars = 2048;

std::string TruncateForLog(const std::string& s, size_t max_len = kMaxLoggedBodyChars) {
    if (s.size() <= max_len) return s;
    return s.substr(0, max_len) + "...<truncated " + std::to_string(s.size() - max_len) + " bytes>";
}

std::string FormatHeaders(const httplib::Headers& headers) {
    if (headers.empty()) return "{}";
    std::ostringstream oss;
    oss << "{";
    bool first = true;
    for (const auto& kv : headers) {
        if (!first) oss << ", ";
        first = false;
        oss << kv.first << "=" << kv.second;
    }
    oss << "}";
    return oss.str();
}

template <typename Fn>
httplib::Result ExecuteHttpWithVerboseLog(const char* method,
                                          const char* tag,
                                          const std::string& endpoint,
                                          const std::string& path,
                                          const std::string* req_body,
                                          const std::string* content_type,
                                          Fn&& fn,
                                          bool quiet_on_200_empty = false) {
    const auto start = std::chrono::steady_clock::now();

    SInfo << "[HTTP " << tag << "] >>> " << method << " " << endpoint << path
          << (content_type ? (" content-type=" + *content_type) : "")
          << (req_body ? (" req_bytes=" + std::to_string(req_body->size())) : "");
    if (req_body && !req_body->empty()) {
        SInfo << "[HTTP " << tag << "] >>> body: " << TruncateForLog(*req_body);
    }

    auto res = fn();
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count();

    if (res) {
        const bool is_empty_200 = quiet_on_200_empty && res->status == 200 && res->body.empty();
        if (!is_empty_200) {
            SInfo << "[HTTP " << tag << "] <<< status=" << res->status
                  << " elapsed=" << elapsed_ms << "ms"
                  << " resp_bytes=" << res->body.size()
                  << " headers=" << FormatHeaders(res->headers);
            if (!res->body.empty()) {
                SInfo << "[HTTP " << tag << "] <<< body: " << TruncateForLog(res->body);
            }
        }
    } else {
        SError << "[HTTP " << tag << "] <<< FAILED elapsed=" << elapsed_ms << "ms"
               << " err=" << httplib::to_string(res.error())
               << " (" << static_cast<int>(res.error()) << ")";
    }
    return res;
}

httplib::Result HttpPostWithLog(httplib::Client& cli, const std::string& endpoint,
                                const std::string& path, const std::string& body,
                                const std::string& content_type, const char* tag = "POST") {
    return ExecuteHttpWithVerboseLog("POST", tag, endpoint, path, &body, &content_type, [&]() {
        return cli.Post(path.c_str(), body, content_type.c_str());
    });
}

httplib::Result HttpDeleteWithLog(httplib::Client& cli, const std::string& endpoint,
                                  const std::string& path, const std::string& body,
                                  const std::string& content_type, const char* tag = "DELETE") {
    return ExecuteHttpWithVerboseLog("DELETE", tag, endpoint, path, &body, &content_type, [&]() {
        return cli.Delete(path.c_str(), body, content_type.c_str());
    });
}

httplib::Result HttpGetWithLog(httplib::Client& cli, const std::string& endpoint,
                               const std::string& path, const char* tag = "GET",
                               bool quiet_on_200_empty = false) {
    return ExecuteHttpWithVerboseLog("GET", tag, endpoint, path, nullptr, nullptr, [&]() {
        return cli.Get(path.c_str());
    }, quiet_on_200_empty);
}

httplib::Result HttpPutWithLog(httplib::Client& cli, const std::string& endpoint,
                               const std::string& path, const std::string& body,
                               const std::string& content_type, const char* tag = "PUT") {
    return ExecuteHttpWithVerboseLog("PUT", tag, endpoint, path, &body, &content_type, [&]() {
        return cli.Put(path.c_str(), body, content_type.c_str());
    });
}

} // namespace

void SendTargetedMessage(const std::string& token_id, const std::string& my_client_id,
                          const std::string& target_client_id, const std::string& text_payload) {
    if (signaling_client) {
        signaling_client->SendTargetedMessage(token_id, my_client_id, target_client_id, text_payload);
    }
}

static void ParseEndpoint(const std::string& endpoint, bool& out_is_ssl, std::string& out_host, std::string& out_path_prefix) {
    std::regex rx("(https?)://([^/]+)(/.*)?");
    std::smatch match;
    if (std::regex_match(endpoint, match, rx)) {
        out_is_ssl = (match[1].str() == "https");
        out_host = match[2].str();
        out_path_prefix = match[3].matched ? match[3].str() : "";
        if (!out_path_prefix.empty() && out_path_prefix.back() == '/') {
            out_path_prefix.pop_back();
        }
    } else {
        out_is_ssl = false;
        out_host = endpoint;
        out_path_prefix = "";
    }
}

static std::unique_ptr<httplib::Client> CreateHttpClient(const std::string& endpoint, std::string& out_path_prefix) {
    bool is_ssl = false;
    std::string host = "";
    ParseEndpoint(endpoint, is_ssl, host, out_path_prefix);

    SInfo << "[HTTP Client] endpoint=" << endpoint << " ssl=" << is_ssl
          << " host=" << host << " prefix=" << out_path_prefix;

    if (is_ssl) {
#ifdef CPPHTTPLIB_OPENSSL_SUPPORT
        auto cli = std::make_unique<httplib::Client>("https://" + host);
        cli->enable_server_certificate_verification(false);
        return cli;
#else
        SError << "HTTPS endpoint requested but CPPHTTPLIB_OPENSSL_SUPPORT is not defined!";
        return std::make_unique<httplib::Client>("http://" + host);
#endif
    } else {
        return std::make_unique<httplib::Client>("http://" + host);
    }
}

SignalingClient::SignalingClient() = default;

SignalingClient::~SignalingClient() {
    ShutdownFramework();
}

void SignalingClient::AttachUvLoop(uv_loop_t* loop) {
    if (!loop) return;
    std::lock_guard<std::mutex> lock(uv_mutex_);
    if (uv_async_initialized_) return;

    uv_async_.data = this;
    if (uv_async_init(loop, &uv_async_, &SignalingClient::OnUvAsync) == 0) {
        uv_loop_ = loop;
        uv_async_initialized_ = true;
        SInfo << "Attached uv_async_t to loop";
    } else {
        SError << "Failed to initialize uv_async_t on loop";
    }
}

void SignalingClient::DetachUvLoop() {
    std::lock_guard<std::mutex> lock(uv_mutex_);
    if (!uv_async_initialized_) return;

    uv_async_initialized_ = false;
    uv_handle_t* handle = reinterpret_cast<uv_handle_t*>(&uv_async_);
    if (!uv_is_closing(handle)) {
        uv_close(handle, nullptr);
    }
    uv_loop_ = nullptr;
    SInfo << "Detached uv_async_t from loop";
}

void SignalingClient::OnUvAsync(uv_async_t* handle) {
    if (!handle || !handle->data) return;
    auto* self = static_cast<SignalingClient*>(handle->data);
    self->DrainCallbacks();
}

void SignalingClient::EnqueueCallback(std::function<void()> fn) {
    if (!fn) return;
    {
        std::lock_guard<std::mutex> lock(callback_mutex_);
        callback_queue_.push(std::move(fn));
    }

    std::lock_guard<std::mutex> uv_lock(uv_mutex_);
    if (uv_async_initialized_ && uv_loop_) {
        uv_async_send(&uv_async_);
    }
}

void SignalingClient::DrainCallbacks() {
    std::queue<std::function<void()>> local_queue;
    {
        std::lock_guard<std::mutex> lock(callback_mutex_);
        std::swap(local_queue, callback_queue_);
    }

    while (!local_queue.empty()) {
        auto fn = std::move(local_queue.front());
        local_queue.pop();
        if (fn) {
            fn();
        }
    }
}

void SignalingClient::DispatchCallbacks() {
    DrainCallbacks();
}

void SignalingClient::SetupLogging(const std::string& level_str) {
    std::string level = level_str;
    std::transform(level.begin(), level.end(), level.begin(), ::tolower);
    active_log_level_ = level;
    SInfo << "SetupLogging requested level=" << active_log_level_;
}

bool SignalingClient::InitializeFramework() {
    SInfo << "[AWS Amplify Signaling] Initializing HTTP signaling client targeting: " << api_endpoint_;
    return true;
}

void SignalingClient::ShutdownFramework() {
    SInfo << "ShutdownFramework begin";
    StopHeartbeat();
    StopListening();
    DetachUvLoop();

    std::lock_guard<std::mutex> lock(callback_mutex_);
    while (!callback_queue_.empty()) {
        callback_queue_.pop();
    }
    SInfo << "ShutdownFramework complete";
}

std::string SignalingClient::GenerateRandomRoomId(size_t length) {
    const std::string chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    std::string random_id;
    random_id.reserve(length);
    for (size_t i = 0; i < length; ++i) {
        random_id += chars[std::rand() % chars.length()];
    }
    return random_id;
}

bool SignalingClient::SaveConfigToDisk(const std::string& token_id, bool remote_usb, const std::string& log_level, const std::string& filename) {
    nlohmann::json j;
    j["TOKEN_ID"] = token_id;
    j["REMOTE_USB"] = remote_usb;
    j["LOG_LEVEL"] = log_level;

    std::ofstream configFile(filename);
    if (!configFile.is_open()) {
        SError << "Failed to open config file for writing: " << filename;
        return false;
    }
    configFile << j.dump(4);
    SInfo << "Saved config to " << filename;
    return true;
}

void SignalingClient::LoadConfigFromDisk(std::string& out_room_id, bool& out_remote_usb, std::string& out_log_level, const std::string& filename) {
    out_room_id = "";
    out_remote_usb = false;
    out_log_level = "info";

    std::ifstream configFile(filename);
    if (!configFile.is_open()) {
        SInfo << "Config file not found, using defaults: " << filename;
        return;
    }

    try {
        nlohmann::json j;
        configFile >> j;

        if (j.contains("TOKEN_ID") && j["TOKEN_ID"].is_string()) {
            out_room_id = j["TOKEN_ID"].get<std::string>();
        }
        if (j.contains("REMOTE_USB")) {
            if (j["REMOTE_USB"].is_boolean()) {
                out_remote_usb = j["REMOTE_USB"].get<bool>();
            } else if (j["REMOTE_USB"].is_string()) {
                std::string val = j["REMOTE_USB"].get<std::string>();
                out_remote_usb = (val == "true" || val == "1");
            }
        }
        if (j.contains("LOG_LEVEL") && j["LOG_LEVEL"].is_string()) {
            out_log_level = j["LOG_LEVEL"].get<std::string>();
        }
        SInfo << "Loaded config from " << filename << " remote_usb=" << out_remote_usb << " log_level=" << out_log_level;
    } catch (const std::exception& e) {
        SError << "Failed to parse config JSON from " << filename << ": " << e.what();
    }
}

void SignalingClient::PurgeOldMessages(const std::string& token_id) {
    std::string path_prefix;
    auto cli = CreateHttpClient(api_endpoint_, path_prefix);

    nlohmann::json req_json;
    req_json["room_id"] = token_id;
    const std::string payload = req_json.dump();
    const std::string path = path_prefix + "/purgeStale";

    auto res = HttpDeleteWithLog(*cli, api_endpoint_, path, payload, "application/json", "DELETE purgeStale");
    if (!res || res->status != 200) {
        SInfo << "[HTTP POST fallback] Retrying purgeStale via POST for room=" << token_id;
        res = HttpPostWithLog(*cli, api_endpoint_, path, payload, "application/json", "POST purgeStale");
    }

    if (res && res->status == 200) {
        SInfo << "PurgeOldMessages succeeded";
    } else {
        SError << "PurgeOldMessages failed (status: " << (res ? res->status : -1) << ")";
    }
}

void SignalingClient::StopHeartbeat() {
    heartbeat_active_ = false;
    std::unique_ptr<std::thread> old_thread;
    {
        std::lock_guard<std::mutex> lock(heartbeat_mutex_);
        old_thread = std::move(heartbeat_thread_);
    }
    if (old_thread && old_thread->joinable()) {
        try { old_thread->join(); } catch (...) {}
    }

    SInfo << "Stopped Heartbeat";
}

void SignalingClient::StartHeartbeat(const std::string& token_id, const std::string& my_client_id) {
    StopHeartbeat();
    SInfo << "Start Heartbeat room=" << token_id << " client=" << my_client_id;
    std::lock_guard<std::mutex> lock(heartbeat_mutex_);
    heartbeat_active_ = true;
    heartbeat_thread_ = std::make_unique<std::thread>([token_id, my_client_id, this]() {
        std::string path_prefix;
        auto cli = CreateHttpClient(api_endpoint_, path_prefix);
        cli->set_connection_timeout(5);
        cli->set_read_timeout(5);

        nlohmann::json req_json;
        req_json["room_id"] = token_id;
        req_json["client_id"] = my_client_id;
        const std::string payload = req_json.dump();
        const std::string heartbeat_path = path_prefix + "/heartbeat";

        while (heartbeat_active_) {
            for (int i = 0; i < 30 && heartbeat_active_; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            if (!heartbeat_active_) break;

            if (auto res = HttpPostWithLog(*cli, api_endpoint_, heartbeat_path, payload, "application/json", "POST heartbeat")) {
                if (res->status != 200) {
                    SError << "Heartbeat failed with HTTP status: " << res->status;
                }
            } else {
                SError << "Heartbeat HTTP request failed.";
            }
        }
    });
}

void SignalingClient::JoinRoom(const std::string& token_id, const std::string& my_client_id,
                               RoleAssignedCallback on_role_assigned) {
    std::string path_prefix;
    auto cli = CreateHttpClient(api_endpoint_, path_prefix);

    nlohmann::json req_json;
    req_json["room_id"] = token_id;
    req_json["client_id"] = my_client_id;
    const std::string path = path_prefix + "/join";

    if (auto res = HttpPostWithLog(*cli, api_endpoint_, path, req_json.dump(), "application/json", "POST join")) {
        if (res->status == 200) {
            auto j = json::parse(res->body);
            bool is_caller = j.value("is_caller", false);
            std::string remote_peer = j.value("remote_peer_id", "");
            SInfo << "JoinRoom ok is_caller=" << is_caller << " remote_peer=" << remote_peer;

            StartHeartbeat(token_id, my_client_id);

            if (on_role_assigned) on_role_assigned(is_caller, remote_peer);
            return;
        } else {
            SError << "JoinRoom failed with HTTP status: " << res->status;
        }
    } else {
        SError << "JoinRoom HTTP request failed completely.";
    }

    if (on_role_assigned) on_role_assigned(false, "");
}

void SignalingClient::RegisterOnPeerLeftEvent(PeerLeftCallback callback) { peer_left_callback_ = callback; }
void SignalingClient::RegisterOnSdpReceivedEvent(SdpReceivedCallback callback) { sdp_received_callback_ = callback; }
void SignalingClient::RegisterOnIceReceivedEvent(IceReceivedCallback callback) { ice_received_callback_ = callback; }

void SignalingClient::HandleGracefulExit(const std::string& token_id, const std::string& my_client_id) {
    StopHeartbeat();

    std::string path_prefix;
    auto cli = CreateHttpClient(api_endpoint_, path_prefix);

    nlohmann::json req_json;
    req_json["room_id"] = token_id;
    req_json["client_id"] = my_client_id;
    const std::string payload = req_json.dump();
    const std::string leave_path = path_prefix + "/leave";

    bool deletion_confirmed = false;

    auto res = HttpDeleteWithLog(*cli, api_endpoint_, leave_path, payload, "application/json", "DELETE leave");
    if (res && (res->status == 200 || res->status == 204)) {
        SInfo << "Successfully confirmed deletion of client [" << my_client_id << "] from database via DELETE.";
        deletion_confirmed = true;
    } else {
        auto post_res = HttpPostWithLog(*cli, api_endpoint_, leave_path, payload, "application/json", "POST leave");
        if (post_res && (post_res->status == 200 || post_res->status == 204)) {
            SInfo << "Successfully confirmed deletion of client [" << my_client_id << "] from database via POST fallback.";
            deletion_confirmed = true;
        } else {
            SError << "CRITICAL: Failed to confirm deletion of client [" << my_client_id
                   << "] from database. Server status: " << (post_res ? post_res->status : -1);
        }
    }

    nlohmann::json j;
    j["type"] = "system";
    j["message"] = "Goodbye! I have closed my connection.";
    SendTargetedMessage(token_id, my_client_id, "ALL", j.dump());

    SInfo << "HandleGracefulExit (deletion_confirmed=" << deletion_confirmed << ")";
}

void SignalingClient::StopListening() {
    polling_active_ = false;
    std::unique_ptr<std::thread> old_thread;
    {
        std::lock_guard<std::mutex> lock(polling_mutex_);
        old_thread = std::move(polling_thread_);
    }
    if (old_thread && old_thread->joinable()) {
        try { old_thread->join(); } catch (...) {}
    }

    SInfo << "Stopped Listening";
}

void SignalingClient::ListenForTargetedMessages(const std::string& token_id, const std::string& my_client_id) {
    StopListening();
    SInfo << "Start Listening room=" << token_id << " client=" << my_client_id;
    std::lock_guard<std::mutex> lock(polling_mutex_);
    polling_active_ = true;
    polling_thread_ = std::make_unique<std::thread>([token_id, my_client_id, this]() {
        std::string path_prefix;
        auto cli = CreateHttpClient(api_endpoint_, path_prefix);
        cli->set_connection_timeout(5);
        cli->set_read_timeout(5);

        while (polling_active_) {
            std::string path = path_prefix + "/messages?room_id=" + token_id + "&client_id=" + my_client_id;
            if (auto res = HttpGetWithLog(*cli, api_endpoint_, path, "GET messages", true)) {
                if (res->status == 200 && !res->body.empty()) {
                    try {
                        auto messages = json::parse(res->body);
                        SInfo << "Received " << messages.size() << " signaling message(s)";
                        for (const auto& msg : messages) {
                            std::string sender = msg.value("sender_id", "");

                            try {
                                json payload_json;
                                if (msg.contains("text") && msg["text"].is_object()) {
                                    payload_json = msg["text"];
                                } else if (msg.contains("text") && msg["text"].is_string()) {
                                    std::string raw_text = msg["text"].get<std::string>();
                                    if (!raw_text.empty() && raw_text.front() == '{') {
                                        payload_json = json::parse(raw_text);
                                    } else {
                                        continue;
                                    }
                                }

                                std::string msg_type = payload_json.value("type", "");
                                SInfo << "Dispatching signaling msg sender=" << sender << " type=" << msg_type;

                                if ((msg_type == "offer" || msg_type == "answer") && sdp_received_callback_) {
                                    std::string sdp_content = payload_json.value("sdp", "");
                                    auto cb = sdp_received_callback_;
                                    EnqueueCallback([cb, sender, msg_type, sdp_content]() {
                                        cb(sender, msg_type, sdp_content);
                                    });
                                }
                                else if (msg_type == "ice" && ice_received_callback_) {
                                    std::string mid = payload_json.value("mid", "");
                                    int mline_index = payload_json.value("mline_index", 0);
                                    std::string candidate_str = payload_json.value("candidate", "");
                                    auto cb = ice_received_callback_;
                                    EnqueueCallback([cb, sender, mid, mline_index, candidate_str]() {
                                        cb(sender, mid, mline_index, candidate_str);
                                    });
                                }
                            } catch (const std::exception& e) {
                                SError << "Failed to parse incoming message payload as JSON: " << e.what();
                            }
                        }
                    } catch (const std::exception& e) {
                        SError << "Failed to parse messages list JSON: " << e.what();
                    }
                }
            }

            for (int i = 0; i < 10 && polling_active_; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        }
    });
}

void SignalingClient::SendTargetedMessage(const std::string& token_id, const std::string& my_client_id,
                                          const std::string& target_client_id, const std::string& text_payload) {
    std::string path_prefix;
    auto cli = CreateHttpClient(api_endpoint_, path_prefix);

    json req_json;
    req_json["room_id"] = token_id;
    req_json["sender_id"] = my_client_id;
    req_json["target_id"] = target_client_id;

    try {
        req_json["text"] = json::parse(text_payload);
    } catch (...) {
        req_json["text"] = text_payload;
    }

    const std::string path = path_prefix + "/messages";
    HttpPostWithLog(*cli, api_endpoint_, path, req_json.dump(), "application/json", "POST messages");
}
