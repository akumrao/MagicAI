#include "signaling.h"
#include "base/logger.h"
#include "net/netInterface.h"
#include "http/HttpsClient.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iostream>
#include <json/json.hpp>
#include <regex>
#include <sstream>

using namespace base;

using json = nlohmann::json;
using base::net::HttpBase;
using base::net::HttpsClient;
using base::net::Response;
using base::net::StatusCode;

std::unique_ptr<SignalingClient> signaling_client = nullptr;

void SendTargetedMessage(const std::string& token_id, const std::string& my_client_id,
                          const std::string& target_client_id, const std::string& text_payload) {
    if (signaling_client) {
        signaling_client->SendTargetedMessage(token_id, my_client_id, target_client_id, text_payload);
    }
}

namespace {

struct ParsedEndpoint {
    std::string scheme = "https";
    std::string host;
    int port = 443;
    std::string path_prefix;
};

ParsedEndpoint ParseEndpoint(const std::string& endpoint) {
    ParsedEndpoint out;
    std::regex rx("(https?)://([^/:]+)(?::([0-9]+))?(/.*)?");
    std::smatch match;
    if (std::regex_match(endpoint, match, rx)) {
        out.scheme = match[1].str();
        out.host = match[2].str();
        if (match[3].matched) {
            out.port = std::stoi(match[3].str());
        } else {
            out.port = (out.scheme == "https") ? 443 : 80;
        }
        out.path_prefix = match[4].matched ? match[4].str() : "";
        if (!out.path_prefix.empty() && out.path_prefix.back() == '/') {
            out.path_prefix.pop_back();
        }
    } else {
        out.host = endpoint;
    }
    return out;
}

std::string BuildUrl(const ParsedEndpoint& ep, const std::string& path_and_query) {
    std::ostringstream oss;
    oss << ep.scheme << "://" << ep.host << ":" << ep.port;
    if (!path_and_query.empty() && path_and_query.front() != '/') {
        oss << '/';
    }
    oss << path_and_query;
    return oss.str();
}

} // namespace

SignalingClient::HttpResult SignalingClient::PerformRequest(const std::string& method,
                                                            const std::string& path_and_query,
                                                            const std::string& body,
                                                            const std::string& content_type) {
    
    SInfo << "PerformRequest method: " << method << ", path: " << path_and_query;
    
    ParsedEndpoint ep = ParseEndpoint(api_endpoint_);
    std::string full_path = ep.path_prefix + path_and_query;
    std::string url = BuildUrl(ep, full_path);

    struct SyncState {
        std::mutex mtx;
        std::condition_variable cv;
        bool done = false;
        HttpResult res;
    };

    auto state = std::make_shared<SyncState>();

    auto* conn = new HttpsClient(url);
    conn->_request.setMethod(method);
    conn->_request.setKeepAlive(false);
    conn->_request.add("Accept", "application/json");
    conn->_request.add("User-Agent", "webrtc-signaling-client");

    if (!body.empty()) {
        conn->_request.setContentLength(body.size());
        conn->_request.setContentType(content_type);
    }

    conn->fnComplete = [state](const Response& response) {
        std::lock_guard<std::mutex> lk(state->mtx);
        state->res.status = static_cast<int>(response.getStatus());
        state->res.reason = response.getReason();
    };

    conn->fnPayload = [state](HttpBase*, const char* data, size_t sz) {
        std::lock_guard<std::mutex> lk(state->mtx);
        state->res.body.append(data, sz);
    };

    conn->fnClose = [state, conn](HttpBase*, std::string) {
        {
            std::lock_guard<std::mutex> lk(state->mtx);
            state->done = true;
        }
        state->cv.notify_one();
        // Defer deletion if your event loop requires async teardown
        (void)conn;
    };

    if (!body.empty()) {
        conn->send(body.c_str(), body.size(), false);
    } else {
        conn->send();
    }

    std::unique_lock<std::mutex> lk(state->mtx);
    state->cv.wait_for(lk, std::chrono::seconds(10), [state]() { return state->done; });

    HttpResult out = state->res;
    return out;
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
    if (level != "debug" && level != "trace" && level != "info") {
        level = "info";
    }
    active_log_level_ = level;
    SDebug << "Signaling log level set to " << active_log_level_;
}

bool SignalingClient::InitializeFramework() {
    SInfo << "[Signaling] Initializing HttpsClient signaling client targeting: " << api_endpoint_;
    return true;
}

void SignalingClient::ShutdownFramework() {
    StopHeartbeat();
    StopListening();
    DetachUvLoop();

    std::lock_guard<std::mutex> lock(callback_mutex_);
    while (!callback_queue_.empty()) {
        callback_queue_.pop();
    }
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
    if (!configFile.is_open()) return false;
    configFile << j.dump(4);
    return true;
}

void SignalingClient::LoadConfigFromDisk(std::string& out_room_id, bool& out_remote_usb, std::string& out_log_level, const std::string& filename) {
    out_room_id = "";
    out_remote_usb = false;
    out_log_level = "info";

    std::ifstream configFile(filename);
    if (!configFile.is_open()) return;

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
    } catch (const std::exception& e) {
        SError << "Failed to parse config JSON from " << filename << ": " << e.what();
    }
}

void SignalingClient::PurgeOldMessages(const std::string& token_id) {
    nlohmann::json req_json;
    req_json["room_id"] = token_id;
    const std::string payload = req_json.dump();

    auto res = PerformRequest("DELETE", "/purgeStale", payload);
    if (res.status != 200) {
        res = PerformRequest("POST", "/purgeStale", payload);
    }

    if (res.status == 200) {
        SInfo << "PurgeOldMessages response: " << res.body;
    } else {
        SError << "PurgeOldMessages failed (status: " << res.status << ")";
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
    SInfo << "Start Heartbeat";
    std::lock_guard<std::mutex> lock(heartbeat_mutex_);
    heartbeat_active_ = true;
    heartbeat_thread_ = std::make_unique<std::thread>([token_id, my_client_id, this]() {
        nlohmann::json req_json;
        req_json["room_id"] = token_id;
        req_json["client_id"] = my_client_id;
        const std::string payload = req_json.dump();

        while (heartbeat_active_) {
            for (int i = 0; i < 30 && heartbeat_active_; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            if (!heartbeat_active_) break;

            auto res = PerformRequest("POST", "/heartbeat", payload);
            if (res.status != 200) {
                SError << "Heartbeat failed with HTTP status: " << res.status;
            }
        }
    });
}

void SignalingClient::JoinRoom(const std::string& token_id, const std::string& my_client_id,
                               RoleAssignedCallback on_role_assigned) {
    nlohmann::json req_json;
    req_json["room_id"] = token_id;
    req_json["client_id"] = my_client_id;

    auto res = PerformRequest("POST", "/join", req_json.dump());
    if (res.status == 200) {
        try {
            auto j = json::parse(res.body);
            bool is_caller = j.value("is_caller", false);
            std::string remote_peer = j.value("remote_peer_id", "");

            StartHeartbeat(token_id, my_client_id);

            if (on_role_assigned) on_role_assigned(is_caller, remote_peer);
            return;
        } catch (const std::exception& e) {
            SError << "JoinRoom JSON parse error: " << e.what();
        }
    } else {
        SError << "JoinRoom failed with HTTP status: " << res.status;
    }

    if (on_role_assigned) on_role_assigned(false, "");
}

void SignalingClient::RegisterOnPeerLeftEvent(PeerLeftCallback callback) { peer_left_callback_ = callback; }
void SignalingClient::RegisterOnSdpReceivedEvent(SdpReceivedCallback callback) { sdp_received_callback_ = callback; }
void SignalingClient::RegisterOnIceReceivedEvent(IceReceivedCallback callback) { ice_received_callback_ = callback; }

void SignalingClient::HandleGracefulExit(const std::string& token_id, const std::string& my_client_id) {
    StopHeartbeat();

    nlohmann::json req_json;
    req_json["room_id"] = token_id;
    req_json["client_id"] = my_client_id;
    const std::string payload = req_json.dump();

    auto res = PerformRequest("DELETE", "/leave", payload);
    if (res.status == 200 || res.status == 204) {
        SInfo << "Successfully confirmed deletion of client [" << my_client_id << "] via DELETE.";
    } else {
        auto post_res = PerformRequest("POST", "/leave", payload);
        if (post_res.status == 200 || post_res.status == 204) {
            SInfo << "Successfully confirmed deletion of client [" << my_client_id << "] via POST fallback.";
        } else {
            SError << "Failed to confirm deletion of client [" << my_client_id
                   << "]. Server status: " << post_res.status;
        }
    }

    nlohmann::json j;
    j["type"] = "system";
    j["message"] = "Goodbye! I have closed my connection.";
    SendTargetedMessage(token_id, my_client_id, "ALL", j.dump());

    SInfo << "HandleGracefulExit";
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
    SInfo << "Start Listening";
    std::lock_guard<std::mutex> lock(polling_mutex_);
    polling_active_ = true;
    polling_thread_ = std::make_unique<std::thread>([token_id, my_client_id, this]() {
        while (polling_active_) {
            std::string path = "/messages?room_id=" + token_id + "&client_id=" + my_client_id;
            auto res = PerformRequest("GET", path);
            if (res.status == 200 && !res.body.empty()) {
                try {
                    auto messages = json::parse(res.body);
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

                            if ((msg_type == "offer" || msg_type == "answer") && sdp_received_callback_) {
                                std::string sdp_content = payload_json.value("sdp", "");
                                auto cb = sdp_received_callback_;
                                EnqueueCallback([cb, sender, msg_type, sdp_content]() {
                                    cb(sender, msg_type, sdp_content);
                                });
                            } else if (msg_type == "ice" && ice_received_callback_) {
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

            for (int i = 0; i < 10 && polling_active_; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        }
    });
}

void SignalingClient::SendTargetedMessage(const std::string& token_id, const std::string& my_client_id,
                                          const std::string& target_client_id, const std::string& text_payload) {
    json req_json;
    req_json["room_id"] = token_id;
    req_json["sender_id"] = my_client_id;
    req_json["target_id"] = target_client_id;

    try {
        req_json["text"] = json::parse(text_payload);
    } catch (...) {
        req_json["text"] = text_payload;
    }

    PerformRequest("POST", "/messages", req_json.dump());
}
