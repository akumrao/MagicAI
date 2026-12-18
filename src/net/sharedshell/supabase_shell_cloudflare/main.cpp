/**
 *
  https://webrtc.googlesource.com/src/+/HEAD/modules/pacing/g3doc/index.md

  https://webrtc.googlesource.com/src/+/HEAD/p2p/g3doc/ice.md
 * 
 * https://github.com/creytiv/re
 * https://en.wikipedia.org/wiki/UDP_hole_punching 
  cricket::Candidate represents an address discovered by a cricket::Port. A candidate can be local (i.e discovered by a local port) or remote. Remote candidates are transported using signaling, i.e outside of webrtc. There are 4 types of candidates: local, stun, prflx or relay (standard)

 */

#include "helpers.hpp"

#include "http/HttpClient.h"
#include "http/HttpsClient.h"

#include "RestAPI.h"
#include "signaling.h"
#include "uv.h"

#include "base/logger.h"
#include "json/configuration.h"
#include "json/confSettings.h"

#include "sctptransport.hpp"
#include "DtlsTransport.h"

#include "peerconnection.h"

#include "server.h"
#include "DepUsrSCTP.h"
#include "sdpcommon.h"

/*************************************************************************/
#include "ttydutils.h"

#include <cstdlib>
#include <ctime>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

volatile bool force_exit = false;

TTYServer ttyServer;

static void signal_cb(uv_signal_t *handle, int signum) {
    char sig_name[20];

    switch (handle->signum) {
        case SIGINT:
        case SIGTERM:
            get_sig_name(handle->signum, sig_name, sizeof (sig_name));
            printf("received signal: %s (%d), exiting...\n", sig_name, handle->signum);
            break;
        default:
            signal(SIGABRT, SIG_DFL);
            abort();
    }

    if (force_exit) exit(EXIT_FAILURE);
    force_exit = true;

    //lws_cancel_service(context); arvind
    uv_signal_stop(handle);
    uv_stop(handle->loop);

    printf("send ^C to force exit.\n");
}



/*************************************************************************/





//struct server *server{nullptr};

#define CERTFROMFILE 1

using namespace rtc;
using namespace std;
using namespace base;
using namespace base::net;


using json = nlohmann::json;

template <class T> weak_ptr<T> make_weak_ptr(shared_ptr<T> ptr) {
    return ptr;
}

static const std::string kCfSignalingEndpoint =
    "https://webrtc-signaling.webrtc-signaling-arvind.workers.dev/prod";

std::string g_cfRoomId = "";
std::string g_cfClientId = "";

std::mutex clients_mutex;
/// all connected clients
unordered_map<string, shared_ptr<Client>> clients;

shared_ptr<Client> createPeerConnection(Configuration &config, string id, bool isClient);

void addToStream(shared_ptr<Client> client, bool isAddingVideo);
void startStream();

std::string from;
std::string room;
Configuration settingconfig;

bool isClient = false; // only one id possible. Multiple connect of client will connect one server

void destroyClient(const string &clientId) {
    SInfo << "destroyClient clientId: " << clientId;

    std::lock_guard<std::mutex> lock(clients_mutex);
    auto it = clients.find(clientId);
    if (it != clients.end()) {
        SInfo << "Cleaning up and destroying peer connection object: " << clientId << std::endl;
        if (it->second && it->second->peerConnection) {
            try {
                it->second->peerConnection->close();
            } catch (const std::exception &e) {
                SError << "Exception thrown during WebRTC object close: " << e.what() << std::endl;
            }
        }
        clients.erase(it);
    }
}

void sendCandidate(const std::string &clientId_, const std::string &mid, int mlineindex, const std::string &sdp) {
    if (!signaling_client) return;

    json payload;
    payload["type"] = "ice";
    payload["mid"] = mid;
    payload["mline_index"] = mlineindex;
    payload["candidate"] = sdp;

    SInfo<< "[CF Outbound Candidate] target=" << clientId_ << " mid=" << mid << std::endl;
    signaling_client->SendTargetedMessage(g_cfRoomId, g_cfClientId, clientId_, payload.dump());
}

void sendSdp(const std::string &clientId_, const std::string &sdp, const std::string &type) {
    if (!signaling_client) return;

    json payload;
    payload["type"] = type; // "offer" or "answer"
    payload["sdp"] = sdp;

    SInfo<< "[CF Outbound SDP] target=" << clientId_ << " type=" << type << std::endl;
    signaling_client->SendTargetedMessage(g_cfRoomId, g_cfClientId, clientId_, payload.dump());
}

void initiate(std::string rm) {
    room = rm;
    g_cfRoomId = rm;
    std::string id = "client";
    isClient = true;
    destroyClient(id);

    std::lock_guard<std::mutex> lock(clients_mutex);
    clients.emplace(id, createPeerConnection(settingconfig, id, true));
}

int main(int argc, char **argv) {
    {
        base::cnfg::Configuration cache;

        room = "ARVIND";

#ifdef _WIN32
        if (!conpty_init()) {
            fprintf(stderr, "ERROR: ConPTY init failed! Make sure you are on Windows "
                    "10 1809 or later.");
            return 1;
        }
#endif

        cache.load("./cache.js");
        ConfSettings::SetConfiguration(cache.root);

        Application app;
        Async asyncWorker;

        if (ttyServer.server_init(app.uvGetLoop(), argc, argv)) {
            return -1;
        }

#define sig_count 2
        int sig_nums[] = {SIGINT, SIGTERM};
        uv_signal_t signals[sig_count];
        for (int i = 0; i < sig_count; i++) {
            uv_signal_init(app.uvGetLoop(), &signals[i]);
            uv_signal_start(&signals[i], signal_cb, sig_nums[i]);
        }

        string stunServer = "stun:stun.l.google.com:19302";
        SInfo << "STUN server is " << stunServer;
        settingconfig.iceServers.emplace_back(stunServer);

        if (!ConfSettings::configuration.turn.empty()) {
            SInfo << "Turn server is " << ConfSettings::configuration.turn;
            settingconfig.iceServers.emplace_back(ConfSettings::configuration.turn);
        }

        settingconfig.disableAutoNegotiation = true;
        settingconfig.staticPort = ConfSettings::configuration.staticPort;
        settingconfig.gconfig->serverdtsRole = ConfSettings::configuration.serverdtsRole;
        settingconfig.enableTcp = ConfSettings::configuration.enableTcp;
        settingconfig.enableUdp = ConfSettings::configuration.enableUdp;
        settingconfig.publicIP = ConfSettings::configuration.publicIP;
        settingconfig.noPivateIP = ConfSettings::configuration.noPivateIP;

        bool relayOnly = ConfSettings::configuration.relayOnly;
        if (relayOnly) {
            settingconfig.iceTransportPolicy = TransportPolicy::Relay;
        }

#if CERTFROMFILE == 1
        settingconfig.gconfig->keyPemFile = ConfSettings::configuration.keyFile;
        settingconfig.gconfig->certificatePemFile = ConfSettings::configuration.certFile;
        settingconfig.gconfig->keyPemPass = "12345678";
#elif CERTFROMFILE == 2
        settingconfig.keyPemFile = "";
        settingconfig.certificatePemFile = "";
#endif

        rtc::DtlsTransport::ClassInit();
        DepUsrSCTP::ClassInit();
        GetNetInterface::ClassInit();

        std::srand(static_cast<unsigned int>(std::time(nullptr)));
        g_cfRoomId = room;
        g_cfClientId = "stim.io_" + std::to_string(std::rand() % 90000 + 1000);

        signaling_client = std::make_unique<SignalingClient>();
        signaling_client->SetupLogging("info");
        signaling_client->SetApiEndpoint(kCfSignalingEndpoint);
        signaling_client->InitializeFramework();
        signaling_client->AttachUvLoop(app.uvGetLoop());

        signaling_client->RegisterOnPeerLeftEvent([&](const std::string &peer_client_id) {
            SInfo << "[CF Signaling] Peer left: " << peer_client_id;
            destroyClient(peer_client_id);
        });

        signaling_client->RegisterOnSdpReceivedEvent(
            [&](const std::string &sender_id, const std::string &type, const std::string &sdp) {
                if (sender_id.empty() || sender_id == g_cfClientId) return;
                SInfo << "[CF Signaling] SDP " << type << " from " << sender_id;

                if (type == "offer") {
                    destroyClient(sender_id);
                    {
                        std::lock_guard<std::mutex> lock(clients_mutex);
                        clients.emplace(sender_id, createPeerConnection(settingconfig, sender_id, false));
                    }
                    if (auto jt = clients.find(sender_id);
                        jt != clients.end() && jt->second && jt->second->peerConnection) {
                        Description description(sdp, type);
                        jt->second->peerConnection->setRemoteDescription(description);
                        jt->second->peerConnection->setLocalDescription();
                    }
                } else if (type == "answer") {
                    if (auto jt = clients.find(sender_id);
                        jt != clients.end() && jt->second && jt->second->peerConnection) {
                        Description description(sdp, type);
                        jt->second->peerConnection->setRemoteDescription(description);
                    }
                }
            });

        signaling_client->RegisterOnIceReceivedEvent(
            [&](const std::string &sender_id, const std::string &mid, int mline_index, const std::string &sdp) {
                (void)mline_index;
                if (sender_id.empty() || sender_id == g_cfClientId || sdp.empty()) return;

                if (auto jt = clients.find(sender_id);
                    jt != clients.end() && jt->second && jt->second->peerConnection) {
                    rtc::Candidate candidate(sdp, mid);
                    jt->second->peerConnection->addRemoteCandidate(candidate);
                }
            });

        signaling_client->PurgeOldMessages(g_cfRoomId);
        signaling_client->ListenForTargetedMessages(g_cfRoomId, g_cfClientId);
        signaling_client->JoinRoom(g_cfRoomId, g_cfClientId,
                                   [&](bool is_caller, const std::string &remote_peer_id) {
                                       SInfo << "[CF JoinRoom] is_caller=" << is_caller
                                             << " remote_peer_id=" << remote_peer_id;
                                       if (!remote_peer_id.empty()) {
                                           std::lock_guard<std::mutex> lock(clients_mutex);
                                           clients.emplace(remote_peer_id,
                                                           createPeerConnection(settingconfig, remote_peer_id, is_caller));
                                       }
                                   });

        app.waitForShutdown([&](void *) {
            if (signaling_client) {
                signaling_client->HandleGracefulExit(g_cfRoomId, g_cfClientId);
            }

            {
                std::lock_guard<std::mutex> lock(clients_mutex);
                for (auto &pair : clients) {
                    if (pair.second && pair.second->peerConnection) {
                        pair.second->peerConnection->close();
                    }
                }
                clients.clear();
            }

            if (signaling_client) {
                signaling_client->DetachUvLoop();
                signaling_client->ShutdownFramework();
                signaling_client.reset();
            }

            SInfo << "app.run() is over";

            DepUsrSCTP::ClassDestroy();
            GetNetInterface::ClassDestroy();
            Logger::destroy();
        });
    }

    SInfo << "Cleaning up..." << endl;
    return 0;
}

shared_ptr<Client> createPeerConnection(Configuration &config, string id, bool isClient) {
    SInfo << "createPeerConnection id " << id << " is client " << isClient;

    auto pc = make_shared<PeerConnection>(config);
    auto client = make_shared<Client>(pc);

    pc->onStateChange([id](PeerConnection::State state) {
        SInfo << "State: " << state << endl;
        if (state == PeerConnection::State::Disconnected ||
            state == PeerConnection::State::Failed ||
            state == PeerConnection::State::Closed) {
        }
    });

    pc->onLocalDescription([id, pc](rtc::Description description) {
        SInfo << "send:" << description.typeString() << " des " << std::string(description);
        sendSdp(id, std::string(description), description.typeString());
    });

    pc->onLocalCandidate([id](rtc::Candidate candidate) {
        sendCandidate(id, candidate.mid(), 1, std::string(candidate));
    });

    pc->onGatheringStateChange([](PeerConnection::GatheringState state) {
        SInfo << "Gathering State" << PeerConnection::printState(state);
    });

    {
        std::string dcchat = "Settings::getdatachannel()";
        auto dc = pc->createDataChannel(dcchat);
        dc->onOpen([id, wdc = make_weak_ptr(dc)]() {
            if (auto dc = wdc.lock()) {
                SInfo << "onOpen: ";
                        // dc->send("Ping2");

                        struct pss_tty *pss = ttyServer.server_wsconnect(&dc->user);
                if (pss) {
                    pss->con = dc;
                }
            }
        });

        dc->onClosed([id, dc]() {
            SInfo << "DataChannel from " << id << " closed";
            ttyServer.server_wsclose(&dc->user);
        });

        dc->onMessage([id, dc](auto data) {
            const char *msg = nullptr;
            size_t len = 0;

            if (std::holds_alternative<rtc::string>(data)) {
                const std::string &strData = std::get<rtc::string>(data);
                msg = strData.data();
                len = strData.size();
            } else if (std::holds_alternative<rtc::binary>(data)) {
                const rtc::binary &binData = std::get<rtc::binary>(data);
                msg = reinterpret_cast<const char *>(binData.data());
                len = binData.size();
            }

            ttyServer.server_wsread(dc->user, msg, len);
        });

        client->dataChannel1 = dc;
    }

    pc->onDataChannel([id, client](shared_ptr<rtc::DataChannel> dc) {
        SInfo << "DataChannel from " << id << " received with label \"" << dc->label();

        dc->onOpen([wdc = make_weak_ptr(dc)]() {
            if (auto dc = wdc.lock()) {
                SInfo << "DataChannel 2: Open" << endl;
                        // dc->send("Ping1");


            }
        });

        dc->onClosed([id, dc]() {
            SInfo << "DataChannel from " << id << " closed";
        });

        dc->onMessage([id, dc](auto data) {
            if (std::holds_alternative<std::string>(data)) {
                SInfo << "Message from " << id << " received: " << std::get<std::string>(data)
                      << std::endl;
            } else {
                SInfo << "Binary message from " << id
                      << " received, size=" << std::get<rtc::binary>(data).size() << std::endl;
            }
        });

        client->dataChannel2 = dc;
    });

    if (isClient) {
        pc->setLocalDescription();
    }
    return client;
}
