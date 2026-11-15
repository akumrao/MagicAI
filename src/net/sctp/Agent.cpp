#include <string>
#include "common.hpp"
#include <Agent.h>
#include <uv.h>
#include "base/logger.h"
#include <UtilStun.h>
#include <algorithm>
#include "sdpcommon.h"
//#include "Settings.h"
#include "net/IP.h"
using namespace base;


#define TURN 1

#define CLAMP(x, low, high) (((x) > (high)) ? (high) : (((x) < (low)) ? (low) : (x)))

namespace stun {

   // #define  SDebug  STrace
    #define  SInfo  STrace

    //void thread_function() {
    //    std::thread::id thread_id = std::this_thread::get_id();
    //    std::cout << "Thread ID: " << thread_id << std::endl;
    //}


    /* --------------------------------------------------------------------- */

    static int agentCount = 0;

    Agent::Agent(Configuration &config, IceListen *iceList, rtc::Transport::Listener *listener) : mConfig(config), iceList(iceList), listener(listener) {

        random_bytes(&ice_tiebreaker, sizeof (ice_tiebreaker));
        _timer.cb_timeout = std::bind(&Agent::onTimer, this);
        //start_timer(20,20);
        agentNo = ++agentCount;
        m_next_timestamp = current_timestamp();
        ice_create_local_description(&localdesp);

        SInfo << " AgentNo " << agentNo << "Agent()";

    }

    Agent::~Agent() {

        SInfo << " AgentNo " << agentNo << "~Agent()";
        _timer.Stop();

        delete socket;
        socket = nullptr;


        // Free credentials in entries
        for (int i = 0; i < m_entriesStun_count; ++i) {
            agent_stun_entry_t *entry = m_entriesStun + i;
            if (entry->turn) {
                turn_destroy_map(&entry->turn->map);
                free(entry->turn);
            }
        }

    }

    int Agent::ice_create_local_description(ice_description_t *description) {

        //memset(description, 0, sizeof(ice_description_t));


        random_str64(description->ice_ufrag, 4 + 1);
        random_str64(description->ice_pwd, 22 + 1);

        //Settings::User(description->ice_ufrag , 4 + 1);
        //Settings::Passwd(description->ice_pwd, 22 + 1);

        description->ice_lite = false;
        description->candidates_count = 0;
        description->finished = false;

        //        random_str64(localDes.desc.ice_ufrag, 4 + 1);
        //        random_str64(localDes.desc.ice_pwd, 22 + 1);
        //        localDes.desc.ice_lite = false;
        //        //localDes.desc.candidates_count = 0;
        //        localDes.desc.finished = false;

        //	("Created local description: ufrag=\"%s\", pwd=\"%s\"", description->ice_ufrag,
        //	           description->ice_pwd);
        return 0;

    }

    int Agent::gather_candidates() {

        SInfo << "\033[1;95m" << "Agent " << agentNo << " gatherLocalCandidates" << "\033[0m";

        if (m_mode == AGENT_MODE_UNKNOWN) {

            m_mode = AGENT_MODE_CONTROLLING;
        }

        getInterfaces();

        if (mConfig.publicIP)
            resolveStunServer(); // arvind if you wish to disable public ip comment this line



        resolveTurnServer();

        return 0;

    }

    bool Agent::getInterfaces() {
        int port = mConfig.staticPort;

        socket = new WebRtcTransport(std::to_string(port), agentNo, mConfig, listener, "::", port, this);

        agent_change_state(AGENT_STATE_GATHERING);

        addr_record_t records[ICE_MAX_CANDIDATES_COUNT - 1];


        struct addr_record localAddr;

        if (socket->m_udpServer)
            localAddr = socket->m_udpServer->localAddr;
        else {

            IP::CopyAddress(socket->m_tcpServer->GetLocalAddress(), localAddr);

        }

        int records_count = get_addrs(localAddr, records, ICE_MAX_CANDIDATES_COUNT - 1, (mConfig.api ? mConfig.api->mac_addr : NULL));
        if (records_count < 0) {
            SError << "Failed to gather local host candidates";
            records_count = 0;
        } else if (records_count == 0) {
            SWarn << "No local host candidates gathered";
        } else if (records_count > (ICE_MAX_CANDIDATES_COUNT - 1) / 2) {
            // Cap records count to prevent array overflow when generating both UDP and TCP candidates
            records_count = (ICE_MAX_CANDIDATES_COUNT - 1) / 2;
        }

        STrace << "Adding " << records_count << " local host candidate IP address(es) (UDP & TCP)";

        for (int i = 0; i < records_count; ++i) {

            if (mConfig.enableUdp) {

                Candidate udp_candidate;
                udp_candidate.mType = Candidate::Type::Host;
                udp_candidate.mTransportType = Candidate::TransportType::Udp;
                udp_candidate.mTransportString = "UDP";
                udp_candidate.resolved = records[i];
                ice_create_host_candidate(&udp_candidate);
            }

            if (mConfig.enableTcp) {
                Candidate tcp_candidate;
                tcp_candidate.mType = Candidate::Type::Host;
                tcp_candidate.mTransportType = Candidate::TransportType::TcpPassive;
                tcp_candidate.mTransportString = "TCP";
                tcp_candidate.resolved = records[i];
                ice_create_host_candidate(&tcp_candidate);
            }


        }



        //        //char buf[512];
        //        uv_interface_address_t *info;
        //        int count, i;
        //
        //        uv_interface_addresses(&info, &count);
        //        i = count;
        //
        //        STrace << "AgentNo " << agentNo <<  " Number of interfaces: " <<  count;
        //        while (i--) {
        //            uv_interface_address_t interface_a = info[i];
        //        
        //
        //            Candidate candidate;
        //            candidate.mType = Candidate::Type::Host;
        //        
        //            if(!interface_a.is_internal)
        //            {
        //                STrace  << "AgentNo " << agentNo <<  " Name: " <<  interface_a.name;
        //                if (interface_a.address.address4.sin_family == AF_INET) {
        //                   // uv_ip4_name(&interface_a.address.address4, buf, sizeof (buf));
        //                   // std::memcpy(&candidate.resolved.addr , &interface_a.address.address4, sizeof(interface_a.address.address4));
        //                    interface_a.address.address4.sin_port =  htons(port);
        //                    IP::CopyAddress((const struct sockaddr* )&interface_a.address.address4,  candidate.resolved);
        //                } else if (interface_a.address.address4.sin_family == AF_INET6) {
        //                    //uv_ip6_name(&interface_a.address.address6, buf, sizeof (buf));
        //                   // std::memcpy(&candidate.resolved.addr , &interface_a.address.address6, sizeof(interface_a.address.address6));
        //                    //candidate.resolved.len = sizeof(interface_a.address.address6);
        //                    interface_a.address.address6.sin6_port =  htons(port);
        //                    IP::CopyAddress((const struct sockaddr*) &interface_a.address.address6,  candidate.resolved);
        //                   // continue;
        //                }
        //                 
        //                char ip[40];  uint16_t port;
        //                 
        //                IP::AddressToString( candidate.resolved,  ip, 40, port);
        //                
        //                SDebug << "AgentNo " << agentNo <<  " getInterfaces " << "  " << ip  << ":" <<  port;
        //                 
        //                ice_create_host_candidate(&candidate);   
        //                
        //               
        //            }
        //
        //        }
        //
        //        uv_free_interface_addresses(info, count);

        std::sort(localdesp.candidates, localdesp.candidates + localdesp.candidates_count, comp);

        agent_change_state(AGENT_STATE_CONNECTING);

        return 0;

    }

    bool static ice_is_valid_string(const char *str) {
        if (!str)
            return false;

        for (size_t i = 0; i < strlen(str); ++i)
            if (!isalpha(str[i]) && !isdigit(str[i]) && str[i] != '+' && str[i] != '/')
                return false;

        return true;
    }

    int Agent::get_local_description(char *buffer, int size) {

        if (ice_generate_sdp(&localdesp, buffer, size) < 0) {
            SError << "Failed to generate local SDP description";
            return -1;
        }
        // JLOG_VERBOSE("Generated local SDP description: %s", buffer);

        if (m_mode == AGENT_MODE_UNKNOWN) {
            SWarn << "AgentNo " << agentNo << "  no agent mode set so assuming controlling mode";
            m_mode = AGENT_MODE_CONTROLLING;
        }


        return 0;
    }

    int Agent::set_local_ice_attributes(const char *ufrag, const char *pwd) {


        if (strlen(ufrag) < 4 || strlen(pwd) < 22 || !ice_is_valid_string(ufrag) ||
                !ice_is_valid_string(pwd)) {
            SError << "Invalid ICE attributes";
            return -1;
        }

        snprintf(localdesp.ice_ufrag, sizeof (localdesp.ice_ufrag), "%s", ufrag);
        snprintf(localdesp.ice_pwd, sizeof (localdesp.ice_pwd), "%s", pwd);
        return 0;
    }

    int Agent::ice_create_host_candidate(Candidate *candidate) {

        if (localdesp.ice_find_candidate_from_addr(
                &candidate->resolved,
                candidate->resolved.addr.ss_family == AF_INET6 ? Candidate::Type::Unknown : candidate->mType,
                candidate->mTransportString)) {
            LTrace("A local candidate exists for the mapped address");
            return -1;
        }


        if (ice_create_local_candidate(1, localdesp.candidates_count, candidate)) {
            SDebug << "Failed to create host candidate";
        }

        Candidate *candStored = ice_add_candidate(candidate, &localdesp);

        if (!candStored) {
            return -1;
        }

        iceList->onCandidateCallback(candStored);

        return 0;
    }

    /* Peer Reflex for local description*/
    int Agent::agent_add_local_reflexive_candidate(Candidate *candidate) {


        if (candidate->mType != Candidate::Type::ServerReflexive && candidate->mType != Candidate::Type::PeerReflexive) {
            LError("Invalid type for local reflexive candidate");
            return -1;
        }


        //Orignal code
        //        if (localdesp.ice_find_candidate_from_addr( &candidate->resolved, candidate->resolved.addr.ss_family == AF_INET6 ? Candidate::Type::Unknown : candidate->mType )) {
        //                  LTrace("A local candidate exists for the mapped address");
        //                  return 0;
        //        }

        if (localdesp.ice_find_candidate_from_addr(&candidate->resolved, Candidate::Type::Unknown, candidate->mTransportString)) {
            LTrace("A local candidate exists for the mapped address");
            return 0;
        }
        if (candidate->mType == Candidate::Type::PeerReflexive && ice_candidates_count(&localdesp, Candidate::Type::PeerReflexive) >= MAX_PEER_REFLEXIVE_CANDIDATES_COUNT) {
            LInfo("Local description has the maximum number of peer reflexive candidates, ignoring");
            return 0;
        }



        SDebug << "AgentNo " << agentNo << " agent_add_local_reflexive_candidate " << candidate->mType;

        if (ice_create_local_candidate(1, localdesp.candidates_count, candidate)) {
            SError << "Failed to create host candidate";
            return -1;
        }


        Candidate *candStored = ice_add_candidate(candidate, &localdesp);

        if (!candStored) {
            return -1;
        }

        // arvind TBD
        if (candidate->mTransportType != rtc::Candidate::TransportType::TcpActive)
            iceList->onCandidateCallback(candStored);


        return 0;

    }

    //  Peer reflex for remote description

    int Agent::agent_add_remote_peer_reflexive_candidate(uint32_t priority, const addr_record_t *record, const std::string &transport) {
        if (remotedesp.ice_find_candidate_from_addr(record, Candidate::Type::Unknown, transport)) {
            STrace << "AgentNo " << agentNo << " A remote candidate exists for the remote address";
            return 0;
        }
        Candidate candidate;
        candidate.mType = Candidate::Type::PeerReflexive;
        candidate.mTransportString = transport;
        candidate.mTransportType = (transport == "TCP") ? Candidate::TransportType::TcpActive : Candidate::TransportType::Udp;
        candidate.resolved = *record;

        //            char buf[512];
        //            uint16_t port;
        //            
        //            if(record->addr.ss_family == AF_INET6)
        //            {
        //                uv_ip6_name((sockaddr_in6* )&record->addr, buf, sizeof (buf));
        //		port = ntohs( ((sockaddr_in6 *)&record->addr)->sin6_port);
        //                                
        //            }
        //            else if(record->addr.ss_family == AF_INET )
        //            {
        //                 uv_ip4_name((sockaddr_in*)&record->addr, buf, sizeof (buf));
        //                 port =  ntohs( ((sockaddr_in *)&record->addr)->sin_port); 
        //            }

        if (ice_create_local_candidate(1, localdesp.candidates_count, &candidate)) {
            LError("Failed to create reflexive candidate");
            return -1;
        }
        if (ice_candidates_count(&remotedesp, Candidate::Type::PeerReflexive) >= MAX_PEER_REFLEXIVE_CANDIDATES_COUNT) {
            LInfo("Remote description has the maximum number of peer reflexive candidates, ignoring");
            return 0;
        }
        Candidate *remote = ice_add_candidate(&candidate, &remotedesp);

        if (remote == nullptr) {
            LError("Failed to add candidate to remote description");
            return -1;
        }

        SDebug << "AgentNo " << agentNo << " Add a new remote peer reflexive candidate, priority=" << (unsigned long) priority;

        remote->mPriority = priority;

        return agent_add_candidate_pairs_for_remote(remote);
    }

    int Agent::ice_create_local_candidate(int component, int index, Candidate *candidate) {

        candidate->mComponent = component;
        candidate->mFoundation = "-";

        candidate->mPriority = ice_compute_priority(
                candidate->mType,
                candidate->resolved.addr.ss_family,
                candidate->mComponent,
                index,
                candidate->mTransportString,
                candidate->mTransportType
                );


        //        if (getnameinfo((struct sockaddr *) &record->addr, record->len, candidate->hostname, 256,
        //                candidate->service, 32, NI_NUMERICHOST | NI_NUMERICSERV | NI_DGRAM)) {
        //            printf("getnameinfo failed, errno=%d", sockerrno);
        //            return -1;
        //        }
#if 1 // TBD push this code to async event       
        char hostname[257];
        char service[33];



        if (getnameinfo((struct sockaddr *) &candidate->resolved.addr, candidate->resolved.len, hostname, 256,
                service, 32, NI_NUMERICHOST | NI_NUMERICSERV | NI_DGRAM)) {

            char ip[40];
            uint16_t port;
            IP::AddressToString(candidate->resolved, ip, 40, port);

            SWarn << "getnameinfo failed " << ip << ":" << port;
            return -1;
        }

        candidate->mNode = hostname;
        candidate->mService = service;
#endif 

        return 0;
    }

    uint32_t Agent::ice_compute_priority(Candidate::Type type, int family, int component, int index,
            const std::string &transport, Candidate::TransportType transportType) {
        // Compute candidate priority according to RFC 8445 & RFC 6544 (TCP Candidates)
        uint32_t type_pref = 0;

        switch (type) {
            case Candidate::Type::Host:
                type_pref = ICE_CANDIDATE_PREF_HOST;
                break;
            case Candidate::Type::ServerReflexive:
                type_pref = ICE_CANDIDATE_PREF_SERVER_REFLEXIVE;
                break;
            case Candidate::Type::PeerReflexive:
                type_pref = ICE_CANDIDATE_PREF_PEER_REFLEXIVE;
                break;
            case Candidate::Type::Relayed:
                type_pref = ICE_CANDIDATE_PREF_RELAYED;
                break;
            default:
                break;
        }

        if (transport == "TCP") {
            switch (transportType) {
                case Candidate::TransportType::TcpActive:
                    type_pref = (type_pref > 6) ? (type_pref - 6) : 0;
                    break;
                case Candidate::TransportType::TcpSo:
                    type_pref = (type_pref > 8) ? (type_pref - 8) : 0;
                    break;
                case Candidate::TransportType::TcpPassive:
                case Candidate::TransportType::TcpUnknown:
                    type_pref = (type_pref > 10) ? (type_pref - 10) : 0;
                    break;
                default:
                    type_pref = (type_pref > 10) ? (type_pref - 10) : 0;
                    break;
            }
        }

        uint32_t p = type_pref << 16;

        switch (family) {
            case AF_INET:
                p += 32767;
                break;
            case AF_INET6:
                p += 65535;
                break;
            default:
                break;
        }
        p -= CLAMP(index, 0, 32767);
        p <<= 8;

        p += 256 - CLAMP(component, 1, 256);
        return p;
    }

    int Agent::ice_add_remote_candidate(const char *sdpCandidate) {
        if (remotedesp.finished) {
            SError << "Remote candidate added after remote gathering done";
            return -1;
        }

        Candidate *candidate = new Candidate; // this candidate will be deleted from databse grid
        int ret = ice_parse_candidate_sdp(sdpCandidate, candidate);
        if (ret < 0) {
            if (ret == ICE_PARSE_IGNORED) {
                SWarn << "Ignored SDP candidate:" << sdpCandidate;

                return -1;
            }

            //STrace << "Failed to parse remote SDP candidate: %s" <<  sdpCandidate;

            return ret;
        }



        //if(candStored && !candStored->resolve())
        {
            resolveHostname(candidate);
        }
        // else
        //   resolveIp(candStored);




        return 0;

    }

    int Agent::ice_add_remote_candidate(const Candidate *candidate) {

        //ice_add_candidate( (Candidate *)candidate, &remotedesp  );  // arvind remove this line when description and agent share same candidate storage

        if (agent_add_candidate_pairs_for_remote((Candidate *) candidate)) {
            LWarn("Failed to add candidate pair");
            return -2;
        }
        STrace << "AgentNo " << agentNo << " timer ice_add_remote_candidate";
        start_timer(0);

        // m_next_timestamp = 0; onTimer();
        return 0;
    }

    Candidate *Agent::ice_add_candidate(Candidate *candidate, ice_description_t *description) {


        /* not required since already check happening in parent funtiions
          if(description->hasCandidate(*candidate ))
         {
             SError << "ice_description_t already has the simillar candidates";
             return -1;
         }
         */

        //	if (candidate->cand.type == ICE_CANDIDATE_TYPE_UNKNOWN)
        //		return -1;

        if (description->candidates_count >= ICE_MAX_CANDIDATES_COUNT) {
            SError << "ice_description_t already has the maximum number of candidates";
            return nullptr;
        }

        candidate->mMid = localMid;

        if (candidate->mFoundation == "-")
            candidate->mFoundation = std::to_string(description->candidates_count + 1);


        //ice_candidate_t *pos = description->candidates + description->localCanSdp.candidates_count;
        //*pos = *candidate;
        description->candidates[description->candidates_count] = *candidate;

        ++description->candidates_count;

        //++description->desc.candidates.size();

        candidate = description->candidates + description->candidates_count - 1;

        //  STrace<< "AgentNo " << agentNo <<   " candidate:" <<  candidate;

        // char buffer[4096];

        //ice_generate_candidate_sdp(candidate, buffer, 4096);

        //std::string tmp =   std::string (*candidate);
        SDebug << "AgentNo " << agentNo << " candidate " << std::string(*candidate);

        return candidate;

    }

    void Agent::agent_update_ordered_pairs() {
        LTrace("Updating ordered candidate pairs");
        for (int i = 0; i < m_candidate_pairs_count; ++i) {
            ice_candidate_pair_t **begin = m_ordered_pairs;
            ice_candidate_pair_t **end = begin + i;
            ice_candidate_pair_t **prev = end;
            uint64_t priority = m_candidate_pairs[i].priority;
            while (--prev >= begin && (*prev)->priority < priority)
                *(prev + 1) = *prev;

            *(prev + 1) = m_candidate_pairs + i;
        }
    }

    bool Agent::is_tcp_pair_compatible(const Candidate *local, const Candidate *remote) {
        if (!local || !remote) return true;

        if (local->resolved.addr.ss_family != remote->resolved.addr.ss_family) {
            return false;
        }

        if (local->mTransportString != remote->mTransportString) {
            return false;
        }

        if (local->mTransportString == "UDP") {
            return true;
        }

        if (local->mTransportString == "TCP") {
            if (local->mTransportType == Candidate::TransportType::TcpActive &&
                remote->mTransportType == Candidate::TransportType::TcpPassive) {
                return true;
            }
            if (local->mTransportType == Candidate::TransportType::TcpPassive &&
                remote->mTransportType == Candidate::TransportType::TcpActive) {
                return true;
            }
            if (local->mTransportType == Candidate::TransportType::TcpSo &&
                remote->mTransportType == Candidate::TransportType::TcpSo) {
                return true;
            }
            return false;
        }

        return true;
    }

    int Agent::agent_add_candidate_pairs_for_remote(Candidate *remote) {
        // Here is the trick: local non-relayed candidates are undifferentiated for sending.
        // Therefore, we don't need to match remote candidates with local ones.
        // arvind TBD         
        if (remote->mTransportType != rtc::Candidate::TransportType::TcpActive)
            if (agent_add_candidate_pair(NULL, remote))
                return -1;

        // However, we need still to differenciate local relayed candidates
        for (int i = 0; i < localdesp.candidates_count; ++i) {
            Candidate *local = localdesp.candidates + i;
            if (local->type() == Candidate::Type::Relayed &&
                    local->resolved.addr.ss_family == remote->resolved.addr.ss_family)
                if (agent_add_candidate_pair(local, remote))
                    return -1;
        }

        return 0;
    }

    int Agent::ice_create_candidate_pair(Candidate *local, Candidate *remote, bool is_controlling,
            ice_candidate_pair_t *pair) { // local or remote might be NULL
        if (local && remote && local->resolved.addr.ss_family != remote->resolved.addr.ss_family) {
            LError("Mismatching candidates address families");
            return -1;
        }

        if (local && remote && !is_tcp_pair_compatible(local, remote)) {
            LError("Incompatible candidate pair transport types or TCP roles");
            return -1;
        }

        //memset(pair, 0, sizeof(*pair));
        pair->local = local;
        pair->remote = remote;
        pair->state = ICE_CANDIDATE_PAIR_STATE_FROZEN;

        STrace << "AgentNo " << agentNo << " ice_create_candidate_pair " << pair->dump();

        return ice_update_candidate_pair(pair, is_controlling);
    }

    int Agent::ice_update_candidate_pair(ice_candidate_pair_t *pair, bool is_controlling) {
        // Compute pair priority according to RFC 8445, extended to support generic pairs missing local
        // or remote See https://www.rfc-editor.org/rfc/rfc8445.html#section-6.1.2.3
        if (!pair->local && !pair->remote)
            return 0;
        uint64_t local_priority =
                pair->local
                ? pair->local->mPriority
                : ice_compute_priority(Candidate::Type::Host, pair->remote->resolved.addr.ss_family,
                pair->remote->mComponent, 0, pair->remote->mTransportString, pair->remote->mTransportType);
        uint64_t remote_priority =
                pair->remote
                ? pair->remote->mPriority
                : ice_compute_priority(Candidate::Type::Host, pair->local->resolved.addr.ss_family,
                pair->local->mComponent, 0, pair->local->mTransportString, pair->local->mTransportType);
        uint64_t g = is_controlling ? local_priority : remote_priority;
        uint64_t d = is_controlling ? remote_priority : local_priority;
        uint64_t min = g < d ? g : d;
        uint64_t max = g > d ? g : d;
        pair->priority = (min << 32) + (max << 1) + (g > d ? 1 : 0);
        return 0;
    }

    int Agent::ice_candidates_count(const ice_description_t *description, Candidate::Type type) {
        int count = 0;
        for (int i = 0; i < description->candidates_count; ++i) {
            const Candidate *candidate = &description->candidates [i];
            if (candidate->mType == type)
                ++count;
        }
        return count;
    }

    int Agent::agent_add_candidate_pair(Candidate *local, // local may be NULL
            Candidate *remote) {
        ice_candidate_pair_t pair;
        bool is_controlling = m_mode == AGENT_MODE_CONTROLLING;
        if (ice_create_candidate_pair(local, remote, is_controlling, &pair)) {
            LError("Failed to create candidate pair");
            return -1;
        }

        if (m_candidate_pairs_count >= MAX_CANDIDATE_PAIRS_COUNT) {
            LWarn("Session already has the maximum number of candidate pairs");
            return -1;
        }

        //LTrace("Adding new candidate pair, priority=%" PRIu64, pair.priority);

        // Add pair
        ice_candidate_pair_t *pos = m_candidate_pairs + m_candidate_pairs_count;
        *pos = pair;
        ++m_candidate_pairs_count;

        agent_update_ordered_pairs();

        if (m_entriesStun_count == MAX_STUN_ENTRIES_COUNT) {
            LWarn("No free STUN entry left for candidate pair checking");
            return -1;
        }

        agent_stun_entry_t *relay_entry = NULL;
        if (local && local->type() == Candidate::Type::Relayed) {
            for (int i = 0; i < m_entriesStun_count; ++i) {
                agent_stun_entry_t *other_entry = m_entriesStun + i;
                if (other_entry->type == AGENT_STUN_ENTRY_TYPE_RELAY &&
                        IP::addr_record_is_equal(&other_entry->relayed, &local->resolved, true)) {
                    relay_entry = other_entry;
                    break;
                }
            }
            if (!relay_entry) {
                LError("Relay entry not found");
                return -1;
            }
        }

        STrace << "AgentNo " << agentNo << " Registering STUN entry  " << m_entriesStun_count << " for candidate pair checking";
        agent_stun_entry_t *entry = m_entriesStun + m_entriesStun_count;
        entry->type = AGENT_STUN_ENTRY_TYPE_CHECK;
        entry->state = AGENT_STUN_ENTRY_STATE_IDLE;
        entry->mode = AGENT_MODE_UNKNOWN;
        entry->pair = pos;
        entry->record = pos->remote->resolved;
        entry->relay_entry = relay_entry;
        random_bytes(entry->transaction_id, STUN_TRANSACTION_ID_SIZE);
        entry->transaction_id_expired = false;
        ++m_entriesStun_count;
        /*     
             char ip[40];  uint16_t port;
             IP::AddressToString(entry->record, ip, port); 
        
             STrace << "AgentNo " << agentNo <<  " Registering STUN entry  " <<   m_entriesStun_count << " for candidate pair checking " << ip << " port " <<  port;
         */
        //
        //	if (remote->mType  == Candidate::Type::Host)
        //		agent_translate_host_candidate_entry( entry);

        if (m_mode == AGENT_MODE_CONTROLLING) {
            for (int i = 0; i < m_candidate_pairs_count; ++i) {
                ice_candidate_pair_t *ordered_pair = m_ordered_pairs[i];
                if (ordered_pair == pos) {
                    SDebug << "AgentNo " << agentNo << " Candidate pair has priority";
                    break;
                }
                if (ordered_pair->state == ICE_CANDIDATE_PAIR_STATE_SUCCEEDED) {
                    // We found a succeeded pair with higher priority, ignore this one
                    SDebug << "AgentNo " << agentNo << " Candidate pair doesn't have priority, keeping it frozen";
                    return 0;
                }
            }
        }
        //
        //	// There is only one component, therefore we can unfreeze if no pair is nominated
        if (*remotedesp.ice_ufrag != '\0' &&
                (!m_selected_pair || !m_selected_pair->nominated)) {
            SDebug << "AgentNo " << agentNo << " Unfreezing the new candidate pair";
            agent_unfreeze_candidate_pair(pos);
        }

        return 0;
    }

    int Agent::agent_unfreeze_candidate_pair(ice_candidate_pair_t *pair) {
        if (pair->state != ICE_CANDIDATE_PAIR_STATE_FROZEN)
            return 0;

        for (int i = 0; i < m_entriesStun_count; ++i) {
            agent_stun_entry_t *entry = m_entriesStun + i;
            if (entry->pair == pair) {

                //char ip[40];  uint16_t port;
                //IP::AddressToString(entry->record, ip, port); 

                pair->state = ICE_CANDIDATE_PAIR_STATE_PENDING;
                entry->state = AGENT_STUN_ENTRY_STATE_PENDING;
                agent_arm_transmission(entry, 0); // transmit now

                SDebug << "AgentNo " << agentNo << " ent " << i << entry->dump() << " agent_unfreeze_candidate_pair ";

                return 0;
            }
        }

        SDebug << "AgentNo " << agentNo << "Unable to unfreeze the pair: no matching entry";
        return -1;
    }

    void Agent::agent_arm_transmission(agent_stun_entry_t *entry, int64_t delay) {
        if (entry->state != AGENT_STUN_ENTRY_STATE_SUCCEEDED_KEEPALIVE)
            entry->state = AGENT_STUN_ENTRY_STATE_PENDING;

        // Arm transmission
        entry->next_transmission = current_timestamp() + delay;

        if (entry->state == AGENT_STUN_ENTRY_STATE_PENDING) {
            entry->retransmission_timeout = MIN_STUN_RETRANSMISSION_TIMEOUT;
            entry->retransmissions = entry->type == AGENT_STUN_ENTRY_TYPE_CHECK
                    ? MAX_STUN_CHECK_RETRANSMISSION_COUNT
                    : MAX_STUN_SERVER_RETRANSMISSION_COUNT;
        }

        // Find a time slot
        agent_stun_entry_t *other = m_entriesStun;
        while (other != m_entriesStun + m_entriesStun_count) {
            if (other != entry) {
                int64_t other_transmission = other->next_transmission;
                int64_t timediff = entry->next_transmission - other_transmission;
                if (other_transmission && abs((int) timediff) < STUN_PACING_TIME) {
                    entry->next_transmission = other_transmission + STUN_PACING_TIME;
                    other = m_entriesStun;
                    continue;
                }
            }
            ++other;
        }
    }

    /* please set m_next_timestamp before calling agent_bookkeeping, if it is not the timer*/
    void Agent::onTimer() {

        int64_t cur = current_timestamp();
        agent_bookkeeping(cur);
    }

    bool Agent::is_stun_datagram(const void *data, size_t size) {
        // RFC 8489: The most significant 2 bits of every STUN message MUST be zeroes. This can be used
        // to differentiate STUN packets from other protocols when STUN is multiplexed with other
        // protocols on the same port.
        if (!size || *((uint8_t *) data) & 0xC0) {
            STrace << "AgentNo " << agentNo << " Not a STUN message: first 2 bits are not zeroes";
            return false;
        }

        if (size < sizeof (struct stun_header)) {
            STrace << "AgentNo " << agentNo << " Not a STUN message: message too short, size=" << size;
            return false;
        }

        const struct stun_header *header = (const struct stun_header *) data;
        if (ntohl(header->magic) != STUN_MAGIC) {
            STrace << "AgentNo " << agentNo << " Not a STUN message: magic number invalid";
            return false;
        }

        // RFC 8489: The message length MUST contain the size of the message in bytes, not including the
        // 20-byte STUN header.  Since all STUN attributes are padded to a multiple of 4 bytes, the last
        // 2 bits of this field are always zero.  This provides another way to distinguish STUN packets
        // from packets of other protocols.
        const size_t length = ntohs(header->length);
        if (length & 0x03) {
            STrace << "AgentNo " << agentNo << " Not a STUN message: invalid length " << length << " not multiple of 4";
            return false;
        }
        if (size != sizeof (struct stun_header) +length) {
            STrace << "AgentNo " << agentNo << " Not a STUN message: invalid length " << length << " while expecting " << size - sizeof (struct stun_header);
            return false;
        }

        return true;
    }

    // stun/turn or application message

    int Agent::onMessage(unsigned char *buf, size_t len, const addr_record_t *src, const addr_record_t *relayed, TransportTuple *tuple) {
        //SDebug << "AgentNo " << agentNo << " Received datagram, size " << len;

        if (m_state == AGENT_STATE_DISCONNECTED || m_state == AGENT_STATE_GATHERING)
            return 0;

        if (is_stun_datagram(buf, len)) {

            stun::MessageStun msg;
            stun::Reader reader;
            if (reader.process((uint8_t*) buf, len, &msg) < 0) {
                SError << "AgentNo " << agentNo << " STUN message reading failed";
                return -1;
            }


            if (!agent_dispatch_stun(buf, len, &msg, src, relayed, tuple))
                start_timer(0);



            //STrace << "AgentNo " << agentNo << " timer onStunMessage";
            //start_timer(200);

            // m_next_timestamp = 0; onTimer();


            return 0;
        }

        agent_stun_entry_t *entry = agent_find_entry_from_record(src, relayed);
        if (!entry) {
            LWarn("Received a datagram from unknown address, ignoring");
            return -1;
        }
        switch (entry->type) {
                //   // For Turn    
            case AGENT_STUN_ENTRY_TYPE_RELAY:
                /*
                    0x00 to 0x3F (Bits 00): STUN packets (Binding requests, responses, etc.).

                    0x40 to 0x7F (Bits 01): TURN Channel Data packets. The channel number values range from 0x4000 to 0x7FFF.

                    0x80 to 0xBF (Bits 10): RTP packets.

                    0xC0 to 0xFF (Bits 11): RTCP or DTLS packets (depending on the exact byte and
                 */
                if (is_channel_data(buf, len)) // 0x40 to 0x7F (Bits 01
                {
                    LDebug("Received ChannelData datagram");
#if TURN
                    return agent_process_channel_data(entry, buf, len, tuple); // this strip turn header ( header contain channel number)
#endif  
                }
                break;

            case AGENT_STUN_ENTRY_TYPE_CHECK:
                SDebug << "Received application datagram ";

#ifdef STUN_TURN_AGENT_TEST
                iceList->onRecvCallback(buf, len);

#else
                socket->OnDtlsDataReceived(tuple, (const uint8_t*) buf, len);
#endif

                return 0;

            default:
                break;
        }

        LWarn("Received unexpected non-STUN datagram, ignoring");
        return -1;

    }

    int Agent::agent_dispatch_stun(unsigned char *buf, size_t size, stun::MessageStun *msg, const addr_record_t *src, const addr_record_t *relayed, TransportTuple *tuple) {

        //msg->hasAttribute(stun::STUN_ATTR_USE_CANDIDATE)

        if (msg->msg_method == STUN_METHOD_BINDING && msg->has_integrity) {
            STrace << "AgentNo " << agentNo << " On STUN message is from the remote peer";
            // Verify the message now
            if (agent_verify_stun_binding(buf, size, msg)) {
                SWarn << "AgentNo " << agentNo << " On STUN message verification failed";
                return -1;
            }

            uint32_t priority_val = msg->priority;

            std::string incoming_transport = "UDP";
            if (tuple) {
                incoming_transport = (tuple->GetProtocol() == TransportTuple::Protocol::TCP) ? "TCP" : "UDP";
            }

            if (agent_add_remote_peer_reflexive_candidate(priority_val, src, incoming_transport)) {
                SWarn << "AgentNo " << agentNo << " On Stun MessageStun. Failed to add remote peer reflexive candidate from STUN message";
            }
        }

        agent_stun_entry_t *entry = NULL;
        if (STUN_IS_RESPONSE(msg->msg_class)) {
            LTrace("STUN message is a response, looking for transaction ID");
            entry = agent_find_entry_from_transaction_id(msg->transaction_id);
            if (!entry) {
                SError << "AgentNo " << agentNo << " On Stun MessageStun. No STUN entry matching transaction ID, ignoring";
                return -1;
            }
        } else {
            LTrace("STUN message is a request or indication, looking for remote address");
            entry = agent_find_entry_from_record(src, relayed);
            if (entry) {
                STrace << "AgentNo " << agentNo << " On Stun MessageStun. Found STUN entry matching remote address";
            } else {
                // This may happen normally, for instance when there is no space left for reflexive
                // candidates

                char ip[40];
                uint16_t port;
                IP::AddressToString((addr_record_t&) * src, ip, 40, port);
                SError << "AgentNo " << agentNo << " On Stun MessageStun.  No STUN entry matching remote address, ignoring " << ip << ":" << port;
                return 0;
            }
        }

        if (entry && tuple) {
            entry->tuple = tuple;
        }



        // char ip[40];  uint16_t port;
        //IP::AddressToString(entry->record, ip, port); 
        STrace << "On MessageStun AgentNo " << agentNo << entry->dump();

        switch (msg->msg_method) {
            case STUN_METHOD_BINDING:
                // MessageStun was verified earlier, no need to re-verify
                if (entry->type == AGENT_STUN_ENTRY_TYPE_CHECK && !msg->has_integrity &&
                        (msg->msg_class == STUN_CLASS_REQUEST || msg->msg_class == STUN_CLASS_RESP_SUCCESS)) {
                    SWarn << "AgentNo " << agentNo << " On Stun MessageStun. Missing integrity in STUN Binding message from remote peer, ignoring";
                    return -1;
                }
                return agent_process_stun_binding(msg, entry, src, relayed);

            case STUN_METHOD_ALLOCATE:
            case STUN_METHOD_REFRESH:
                if (agent_verify_credentials(entry, buf, size, msg)) {
                    SWarn << "AgentNo " << agentNo << " On Stun MessageStun. Ignoring TURN Allocate message with invalid credentials (Is server authentication disabled?";
                    return -1;
                }
                // return agent_process_turn_allocate(agent, msg, entry);
                //   SError << "Turn Relay agent not supported ";
#if TURN
                return agent_process_turn_allocate(msg, entry);
#endif                
                break;
            case STUN_METHOD_CREATE_PERMISSION:
                if (agent_verify_credentials(entry, buf, size, msg)) {
                    SWarn << "AgentNo " << agentNo << " On Stun MessageStun. Ignoring TURN CreatePermission message with invalid credentials";
                    return -1;
                }

#if TURN
                return agent_process_turn_create_permission(msg, entry);
#endif                
                break;
            case STUN_METHOD_CHANNEL_BIND:
                if (agent_verify_credentials(entry, buf, size, msg)) {
                    LWarn("Ignoring TURN ChannelBind message with invalid credentials");
                    return -1;
                }
#if TURN
                // return agent_process_turn_channel_bind(agent, msg, entry);
                return agent_process_turn_channel_bind(msg, entry);
#endif
                break;
            case STUN_METHOD_DATA:
                //return agent_process_turn_data(agent, msg, entry);
#if TURN                
                return agent_process_turn_data(msg, entry, tuple);
#endif  
            default:
                SWarn << "AgentNo " << agentNo << " On Stun MessageStun. Unknown STUN method 0x%X, ignoring " << msg->msg_method;
                return -1;
        }

        return 0;
    }

    int Agent::agent_verify_stun_binding(unsigned char *buf, size_t size, stun::MessageStun *msg) {
        if (msg->msg_method != STUN_METHOD_BINDING)
            return -1;

        if (msg->msg_class == STUN_CLASS_INDICATION || msg->msg_class == STUN_CLASS_RESP_ERROR)
            return 0;

        if (!msg->has_integrity) {
            LWarn("Missing integrity in STUN message");
            return -1;
        }

        // Check username (The USERNAME attribute is not present in responses)
        if (msg->msg_class == STUN_CLASS_REQUEST) {
            char username[STUN_MAX_USERNAME_LEN];
            strcpy(username, msg->credentials.username);
            char *separator = strchr(username, ':');
            if (!separator) {
                SWarn << "STUN username invalid, username= " << username;
                return -1;
            }
            *separator = '\0';
            const char *local_ufrag = username;
            const char *remote_ufrag = separator + 1;
            if (strcmp(local_ufrag, localdesp.ice_ufrag) != 0) {
                SWarn << "STUN local ufrag check failed, expected= " << localdesp.ice_ufrag << " actual= " << local_ufrag;
                return -1;
            }
            // RFC 8445 7.3. STUN Server Procedures:
            // It is possible (and in fact very likely) that the initiating agent will receive a Binding
            // request prior to receiving the candidates from its peer.  If this happens, the agent MUST
            // immediately generate a response.
            if (*remotedesp.ice_ufrag != '\0' &&
                    strcmp(remote_ufrag, remotedesp.ice_ufrag) != 0) {
                SWarn << "STUN remote ufrag check failed, expected= " << remotedesp.ice_ufrag << " actual= " << remote_ufrag;
                return -1;
            }
        }
        // Check password
        const char *password =
                msg->msg_class == STUN_CLASS_REQUEST ? localdesp.ice_pwd : remotedesp.ice_pwd;
        if (*password == '\0') {
            LWarn("STUN integrity check failed, unknown password");
            return -1;
        }
        //	if (!stun_check_integrity(buf, size, msg, password)) {
        //		SWarn << "STUN integrity check failed, password= " <<  password;
        //		return -1;
        //	}
        //        

        if (password) {
            std::string pass = password;
            stun::Reader reader;
            // Reader processes buffer and validates integrity
            // Arvind TBD  // Ravind
        }




        return 0;
    }

    int Agent::agent_verify_credentials(const agent_stun_entry_t *entry, unsigned char *buf, size_t size, stun::MessageStun *msg) {
        // RFC 8489: If the response is an error response with an error code of 400 (Bad Request) and
        // does not contain either the MESSAGE-INTEGRITY or MESSAGE-INTEGRITY-SHA256 attribute, then the
        // response MUST be discarded, as if it were never received.  This means that retransmits, if
        // applicable, will continue.
        if (msg->msg_class == STUN_CLASS_INDICATION ||
                (msg->msg_class == STUN_CLASS_RESP_ERROR && msg->error_code != 400))
            return 0;

        if (!msg->has_integrity) {
            LWarn("Missing integrity in STUN message");
            return -1;
        }
        if (!entry->turn) {
            LWarn("No credentials for entry");
            return -1;
        }
        stun_credentials_t *credentials = &entry->turn->credentials;
        const char *password = entry->turn->password;

        // Prepare credentials
        strcpy(msg->credentials.realm, credentials->realm);
        strcpy(msg->credentials.nonce, credentials->nonce);
        strcpy(msg->credentials.username, credentials->username);



        stun::Reader reader;
        if (!reader.stun_check_integrity(buf, size, msg, password)) { // Arvind TBD
            LWarn("STUN integrity check failed");
            return -1;
        }


        return 0;
    }

    // const char *stun_get_error_reason(unsigned int code) {
    //     switch (code) {
    //         case 0:
    //             return "";
    //         case 300:
    //             return "Try Alternate";
    //         case 400:
    //             return "Bad Request";
    //         case 401:
    //             return "Unauthenticated";
    //         case 403:
    //             return "Forbidden";
    //         case 420:
    //             return "Unknown Attribute";
    //         case 437:
    //             return "Allocation Mismatch";
    //         case 438:
    //             return "Stale Nonce";
    //         case 440:
    //             return "Address Family not Supported";
    //         case 441:
    //             return "Wrong credentials";
    //         case 442:
    //             return "Unsupported Transport Protocol";
    //         case 443:
    //             return "Peer Address Family Mismatch";
    //         case 486:
    //             return "Allocation Quota Reached";
    //         case 500:
    //             return "Server Error";
    //         case 508:
    //             return "Insufficient Capacity";
    //         default:
    //             return "Error";
    //     }
    // }

    agent_stun_entry_t *Agent::agent_find_entry_from_transaction_id(const uint8_t *transaction_id) {
        for (int i = 0; i < m_entriesStun_count; ++i) {
            agent_stun_entry_t *entry = m_entriesStun + i;
            if (memcmp(transaction_id, entry->transaction_id, STUN_TRANSACTION_ID_SIZE) == 0) {
                STrace << "STUN entry " << i << " matching incoming transaction ID ";
                return entry;
            }
            if (entry->turn) {
                if (turn_retrieve_transaction_id(&entry->turn->map, transaction_id, NULL)) {
                    LTrace("STUN entry %d matching incoming transaction ID (TURN)", i);
                    return entry;
                }
            }
        }
        return NULL;
    }

    static inline bool pair_is_relayed(const ice_candidate_pair_t *pair) {
        return pair->local && pair->local->type() == Candidate::Type::Relayed;
    }

    static inline bool entry_is_relayed(const agent_stun_entry_t *entry) {
        return entry->pair && pair_is_relayed(entry->pair);
    }

    agent_stun_entry_t *Agent::agent_find_entry_from_record(const addr_record_t *record, const addr_record_t *relayed) {
        agent_stun_entry_t *selected_entry = m_selected_entry;

        if (selected_entry && selected_entry->pair && selected_entry->pair->nominated) {
            // As an optimization, try to match the nominated entry first
            if (relayed) {
                if (entry_is_relayed(selected_entry) &&
                        IP::addr_record_is_equal(&selected_entry->pair->local->resolved, relayed, true) &&
                        IP::addr_record_is_equal(&selected_entry->record, record, true)) {
                    LDebug("STUN selected entry matching incoming relayed address");
                    return selected_entry;
                }
            } else {
                bool match_port = true;
                if (selected_entry->pair && selected_entry->pair->remote &&
                        selected_entry->pair->remote->mTransportString == "TCP") {
                    // RFC 6544: TCP clients connect from ephemeral ports. Match on IP only.
                    match_port = false;
                }

                if (!entry_is_relayed(selected_entry) &&
                        IP::addr_record_is_equal(&selected_entry->record, record, match_port)) {
                    SDebug << "AgentNo " << agentNo << " STUN selected entry matching incoming address " << selected_entry->dump();
                    return selected_entry;
                }

            }
        }

        if (relayed) {
            for (int i = 0; i < m_entriesStun_count; ++i) {
                agent_stun_entry_t *entry = m_entriesStun + i;
                if (entry_is_relayed(entry) &&
                        IP::addr_record_is_equal(&entry->pair->local->resolved, relayed, true) &&
                        IP::addr_record_is_equal(&entry->record, record, true)) {
                    LDebug("STUN entry %d matching incoming relayed address", i);
                    return entry;
                }
            }
        } else {
            // Try to match pairs by priority first
            ice_candidate_pair_t *matching_pair = NULL;
            for (int i = 0; i < m_candidate_pairs_count; ++i) {
                ice_candidate_pair_t *pair = m_ordered_pairs[i];

#if 1

                {
                    std::string ret{"addr_record_is_equal "};
                    char ip[40];
                    uint16_t port;
                    IP::AddressToString(pair->remote->resolved, ip, 40, port);
                    ret += ip + std::string(":") + std::to_string(port);

                    ret += " < > ";


                    IP::AddressToString((*(addr_record_t *) record), ip, 40, port);
                    ret += ip + std::string(":") + std::to_string(port);

                    SDebug << ret;
                }

#endif
                bool match_port = true;
                if (pair->remote && pair->remote->mTransportString == "TCP") {
                    // RFC 6544: Ignore ephemeral port for TCP matching
                    match_port = false;
                }

                if (!pair_is_relayed(pair) &&
                        IP::addr_record_is_equal(&pair->remote->resolved, record, match_port)) {
                    matching_pair = pair;
                    break;
                }
            }

            if (matching_pair) {
                // Just find the corresponding entry
                for (int i = 0; i < m_entriesStun_count; ++i) {
                    agent_stun_entry_t *entry = m_entriesStun + i;
                    if (entry->pair == matching_pair) {
                        SDebug << "AgentNo " << agentNo << " STUN entry " << i << " pair matching incoming address";
                        return entry;
                    }
                }
            }

            // Try to match entries directly
            for (int i = 0; i < m_entriesStun_count; ++i) {
                agent_stun_entry_t *entry = m_entriesStun + i;
                bool match_port = true;
                if (entry->pair && entry->pair->remote && entry->pair->remote->mTransportString == "TCP") {
                    match_port = false;
                }

                if (!entry_is_relayed(entry) && IP::addr_record_is_equal(&entry->record, record, match_port)) {
                    SDebug << "AgentNo " << agentNo << " STUN entry " << i << "  matching incoming address";
                    return entry;
                }
            }
        }
        return NULL;
    }

    int Agent::agent_process_stun_binding(stun::MessageStun *msg, agent_stun_entry_t *entry, const addr_record_t *src, const addr_record_t *relayed) {

        switch (msg->msg_class) {
            case STUN_CLASS_REQUEST:
            {
                if (entry->type == AGENT_STUN_ENTRY_TYPE_CHECK) {
                    STUN_requests_received++;
                }
                //LDebug("Received STUN Binding request") <<  src->dump();;
                SInfo << "\033[34m" << "AgentNo " << agentNo << " Received STUN Binding request  " << (entry->type == AGENT_STUN_ENTRY_TYPE_CHECK ? "peer " : "server ") << "(summary: Receive Req " << STUN_requests_received << " ) from " << src->dump() << "\033[0m"; //  entry->dump(); ; 
                if (entry->type != AGENT_STUN_ENTRY_TYPE_CHECK)
                    return -1;

                ice_candidate_pair_t *pair = entry->pair;
                if (msg->ice_controlling == msg->ice_controlled) {
                    LWarn("Controlling and controlled attributes mismatch in request");
                    agent_send_stun_binding(entry, STUN_CLASS_RESP_ERROR, 400, msg->transaction_id, NULL);
                    return -1;
                }
                // RFC8445 7.3.1.1. Detecting and Repairing Role Conflicts:
                // If the agent is in the controlling role, and the ICE-CONTROLLING attribute is present in
                // the request:
                //  * If the agent's tiebreaker value is larger than or equal to the contents of the
                //  ICE-CONTROLLING attribute, the agent generates a Binding error response and includes an
                //  ERROR-CODE attribute with a value of 487 (Role Conflict) but retains its role.
                //  * If the agent's tiebreaker value is less than the contents of the ICE-CONTROLLING
                //  attribute, the agent switches to the controlled role.
                if (m_mode == AGENT_MODE_CONTROLLING && msg->ice_controlling) {
                    LWarn("ICE role conflict (both controlling)");
                    if (ice_tiebreaker >= msg->ice_controlling) {
                        LDebug("Asking remote peer to switch roles");
                        agent_send_stun_binding(entry, STUN_CLASS_RESP_ERROR, 487, msg->transaction_id, NULL);
                    } else {
                        LDebug("Switching to controlled role");
                        m_mode = AGENT_MODE_CONTROLLED;
                        agent_update_candidate_pairs();
                    }
                    break;
                }
                // If the agent is in the controlled role, and the ICE-CONTROLLED attribute is present in
                // the request:
                //  * If the agent's tiebreaker value is larger than or equal to the contents of the
                //  ICE-CONTROLLED attribute, the agent switches to the controlling role.
                //  * If the agent's tiebreaker value is less than the contents of the ICE-CONTROLLED
                //  attribute, the agent generates a Binding error response and includes an ERROR-CODE
                //  attribute with a value of 487 (Role Conflict) but retains its role.
                if (m_mode == AGENT_MODE_CONTROLLED && msg->ice_controlled) {
                    LWarn("ICE role conflict (both controlled)");
                    if (ice_tiebreaker >= msg->ice_controlling) {
                        LDebug("Switching to controlling role");
                        m_mode = AGENT_MODE_CONTROLLING;
                        agent_update_candidate_pairs();
                    } else {
                        LDebug("Asking remote peer to switch roles");
                        agent_send_stun_binding(entry, STUN_CLASS_RESP_ERROR, 487, msg->transaction_id, NULL);
                    }
                    break;
                }
                if (msg->use_candidate) {
                    if (!msg->ice_controlling) {
                        LWarn("STUN message use_candidate missing ice_controlling attribute");
                        agent_send_stun_binding(entry, STUN_CLASS_RESP_ERROR, 400, msg->transaction_id, NULL);
                        return -1;
                    }
                    // RFC 8445 7.3.1.5. Updating the Nominated Flag:
                    // If the state of this pair is Succeeded, it means that the check previously sent by
                    // this pair produced a successful response and generated a valid pair. The agent sets
                    // the nominated flag value of the valid pair to true.
                    if (pair->state == ICE_CANDIDATE_PAIR_STATE_SUCCEEDED) {
                        LDebug("Got a nominated pair (controlled)");
                        pair->nominated = true;
                    } else if (!pair->nomination_requested) {
                        LDebug("Pair nomination requested (controlled)");
                        pair->nomination_requested = true;
                    }
                }
                // Response 
                //// this will send back stun response(ie XORED ip to peer who requesed to STUN request

                //STUN request are priodic are sent from record keeper


                SDebug << "STUN Binding response send Xored address";

                if (agent_send_stun_binding(entry, STUN_CLASS_RESP_SUCCESS, 0, msg->transaction_id, src)) {
                    LError("Failed to send STUN Binding response");
                    return -1;
                }
                // Triggered check
                // RFC 8445: If the state of that pair is Succeeded, nothing further is done. If the state
                // of that pair is In-Progress, [...] the agent MUST [...] trigger a new connectivity check
                // of the pair. [...] If the state of that pair is Waiting, Frozen, or Failed, the agent
                // MUST [...] trigger a new connectivity check of the pair.
                if (pair->state != ICE_CANDIDATE_PAIR_STATE_SUCCEEDED && *remotedesp.ice_ufrag != '\0') {
                    LDebug("Triggered pair check");
                    pair->state = ICE_CANDIDATE_PAIR_STATE_PENDING;
                    entry->state = AGENT_STUN_ENTRY_STATE_PENDING;
                    agent_arm_transmission(entry, STUN_PACING_TIME);
                }
                break;
            }
            case STUN_CLASS_RESP_SUCCESS:
            {

                if (entry->type == AGENT_STUN_ENTRY_TYPE_CHECK) {
                    STUN_responses_received++;
                }

                SInfo << "\033[1;95m" << "AgentNo " << agentNo << " Received STUN Binding success response from " << (entry->type == AGENT_STUN_ENTRY_TYPE_CHECK ? "peer " : "server ") << "(summary:  Receive Resp " << STUN_responses_received << ") from " << src->dump() << "\033[0m";

                if (entry->type == AGENT_STUN_ENTRY_TYPE_SERVER)
                    LInfo("STUN server binding successful");

                if (entry->state != AGENT_STUN_ENTRY_STATE_SUCCEEDED_KEEPALIVE) {
                    entry->state = AGENT_STUN_ENTRY_STATE_SUCCEEDED;
                    entry->next_transmission = 0;
                }

                if (!m_selected_pair || !m_selected_pair->nominated) {
                    // We want to send keepalives now
                    entry->state = AGENT_STUN_ENTRY_STATE_SUCCEEDED_KEEPALIVE;
                    agent_arm_keepalive(entry);
                }

                if (msg->mapped.len && !relayed) {
                    LTrace("Response has mapped address");

                    Candidate::Type type = (entry->type == AGENT_STUN_ENTRY_TYPE_CHECK)
                            ? Candidate::Type::PeerReflexive
                            : Candidate::Type::ServerReflexive;


                    Candidate candidate;
                    candidate.mType = type;
                    candidate.resolved = msg->mapped;
                    //                    // Arvind TBD risky code need to be tested
                    //                    candidate.mTransportString = (entry && entry->pair && entry->pair->remote)
                    //                            ? entry->pair->remote->mTransportString
                    //                            : "UDP";
                    //                    candidate.mTransportType = (candidate.mTransportString == "TCP")
                    //                            ? Candidate::TransportType::TcpActive
                    //                            : Candidate::TransportType::Udp;

                    // Determine if the transport is TCP using entry->tuple or entry->pair
                    bool isTcp = false;
                    if (entry->tuple) {
                        isTcp = (entry->tuple->GetProtocol() == TransportTuple::Protocol::TCP);
                    } else if (entry->pair && entry->pair->remote) {
                        isTcp = (entry->pair->remote->mTransportString == "TCP");
                    }

                    candidate.mTransportString = isTcp ? "TCP" : "UDP";
                    candidate.mTransportType = isTcp
                            ? Candidate::TransportType::TcpActive
                            : Candidate::TransportType::Udp;

                    char buf[512];
                    uint16_t port;

                    if (candidate.resolved.addr.ss_family == AF_INET6) {
                        uv_ip6_name((sockaddr_in6*) & candidate.resolved.addr, buf, sizeof (buf));
                        port = ntohs(((sockaddr_in6 *) & candidate.resolved.addr)->sin6_port);

                    } else if (candidate.resolved.addr.ss_family == AF_INET) {
                        uv_ip4_name((sockaddr_in*) & candidate.resolved.addr, buf, sizeof (buf));
                        port = ntohs(((sockaddr_in *) & candidate.resolved.addr)->sin_port);
                    }

                    //  if(candidate.mTransportString == "TCP")
                    //     candidate.resolved = entry->pair->remote->resolved;


                    if ((mConfig.enableUdp || type == Candidate::Type::PeerReflexive) && agent_add_local_reflexive_candidate(&candidate)) {
                        SWarn << "Failed to add local " << candidate.mType << " reflexive candidate from STUN mapped address";
                    }

                    // Explicitly create and force-send the TCP server-reflexive candidate only for ServerReflexive (Google STUN)
                    if (mConfig.enableTcp && type == Candidate::Type::ServerReflexive) {
                        Candidate tcpCandidate;
                        tcpCandidate.mType = type;
                        tcpCandidate.resolved = msg->mapped;
                        tcpCandidate.mTransportString = "TCP";
                        tcpCandidate.mTransportType = Candidate::TransportType::TcpPassive;

                        if (agent_add_local_reflexive_candidate(&tcpCandidate)) {
                            SWarn << "Failed to add local TCP " << tcpCandidate.mType << " reflexive candidate";
                        }
                    }
                }

                if (entry->type == AGENT_STUN_ENTRY_TYPE_CHECK) {
                    ice_candidate_pair_t *pair = entry->pair;
                    if (!pair) {
                        LError("STUN entry for candidate pair checking has no candidate pair");
                        return -1;
                    }

                    // 7.2.5.2.1. Non-Symmetric Transport Addresses:
                    // The ICE agent MUST check that the source and destination transport addresses in the
                    // Binding request and response are symmetric. [...] If the addresses are not symmetric,
                    // the agent MUST set the candidate pair state to Failed.

                    bool match_symmetric_port = true;
                    if (pair && pair->remote && pair->remote->mTransportString == "TCP") {
                        // RFC 6544: TCP clients connect from ephemeral ports. Match on IP only for symmetry verification.
                        match_symmetric_port = false;
                    }

                    if (!IP::addr_record_is_equal(src, &entry->record, match_symmetric_port)) {
                        SInfo << "Candidate pair check failed (non-symmetric source address in response) " << src->dump() << " <> " << entry->record.dump();
                        entry->state = AGENT_STUN_ENTRY_STATE_FAILED;
                        entry->next_transmission = 0;
                        if (pair)
                            pair->state = ICE_CANDIDATE_PAIR_STATE_FAILED;
                        break;
                    }

                    if (pair->state != ICE_CANDIDATE_PAIR_STATE_SUCCEEDED) {
                        LDebug("Candidate pair check succeeded");
                        pair->state = ICE_CANDIDATE_PAIR_STATE_SUCCEEDED;
                    }

                    if (!pair->local && msg->mapped.len)
                        pair->local = localdesp.ice_find_candidate_from_addr(&msg->mapped, Candidate::Type::Unknown, pair->remote ? pair->remote->mTransportString : "UDP");

                    // Update consent timestamp
                    pair->consent_expiry = current_timestamp() + CONSENT_TIMEOUT;

                    // RFC 8445 7.3.1.5. Updating the Nominated Flag:
                    // [...] once the check is sent and if it generates a successful response, and
                    // generates a valid pair, the agent sets the nominated flag of the pair to true.
                    if (pair->nomination_requested) {
                        SDebug << "Got a nominated pair " << (m_mode == AGENT_MODE_CONTROLLING ? "controlling" : "controlled");
                        pair->nominated = true;
                    }
                } else if (entry->type == AGENT_STUN_ENTRY_TYPE_SERVER) {
                    agent_update_gathering_done();
                    // SDebug << "AgentNo " << agentNo << "agent_update_gathering_done()";
                }
                break;
            }
            case STUN_CLASS_RESP_ERROR:
            {
                if (msg->error_code != STUN_ERROR_INTERNAL_VALIDATION_FAILED) {
                    if (msg->error_code == 487)
                        SDebug << "AgentNo " << agentNo << "Got STUN Binding error response, code= " << (unsigned int) msg->error_code;
                    else
                        SWarn << "AgentNo " << agentNo << "Got STUN Binding error response, code= " << (unsigned int) msg->error_code;
                }

                if (entry->type == AGENT_STUN_ENTRY_TYPE_CHECK) {
                    if (msg->error_code == 487) {
                        if (entry->mode == m_mode) {
                            // RFC 8445 7.2.5.1. Role Conflict:
                            // If the Binding request generates a 487 (Role Conflict) error response, and if
                            // the ICE agent included an ICE-CONTROLLED attribute in the request, the agent
                            // MUST switch to the controlling role. If the agent included an ICE-CONTROLLING
                            // attribute in the request, the agent MUST switch to the controlled role. Once
                            // the agent has switched its role, the agent MUST [...] set the candidate pair
                            // state to Waiting [and] change the tiebreaker value.
                            SWarn << "AgentNo " << agentNo << " ICE role conflict";
                            SDebug << "AgentNo " << agentNo << " Switching roles to as requested " << (entry->mode == AGENT_MODE_CONTROLLING ? "controlled" : "controlling");
                            m_mode = entry->mode == AGENT_MODE_CONTROLLING ? AGENT_MODE_CONTROLLED
                                    : AGENT_MODE_CONTROLLING;
                            random_bytes(&ice_tiebreaker, sizeof (ice_tiebreaker));
                            agent_update_candidate_pairs(); // expires transaction IDs

                            if (entry->state != AGENT_STUN_ENTRY_STATE_IDLE) { // Check might not be started
                                entry->state = AGENT_STUN_ENTRY_STATE_PENDING;
                                agent_arm_transmission(entry, 0);
                            }
                        } else {
                            SDebug << "AgentNo " << " Already switched roles to as requested" << (m_mode == AGENT_MODE_CONTROLLING ? "controlling" : "controlled");
                        }
                    } else {
                        // 7.2.5.2.4. Unrecoverable STUN Response:
                        // If the Binding request generates a STUN error response that is unrecoverable
                        // [RFC5389], the ICE agent SHOULD set the candidate pair state to Failed.
                        LDebug("Chandidate pair check failed (unrecoverable error)");
                        entry->state = AGENT_STUN_ENTRY_STATE_FAILED;
                        entry->next_transmission = 0;
                        if (entry->pair)
                            entry->pair->state = ICE_CANDIDATE_PAIR_STATE_FAILED;
                    }
                } else if (entry->type == AGENT_STUN_ENTRY_TYPE_SERVER) {
                    SError << "AgentNo " << " STUN server binding failed (unrecoverable error)";
                    entry->state = AGENT_STUN_ENTRY_STATE_FAILED;
                    agent_update_gathering_done();
                    SDebug << "AgentNo " << agentNo << "agent_update_gathering_done()";
                }
                break;
            }
            case STUN_CLASS_INDICATION:
            {
                LTrace("Received STUN Binding indication");
                break;
            }
            default:
            {
                LWarn("Got STUN unexpected binding message, class=%u", (unsigned int) msg->msg_class);
                return -1;
            }
        }
        return 0;
    }

    void Agent::agent_update_candidate_pairs() {
        bool is_controlling = m_mode == AGENT_MODE_CONTROLLING;
        for (int i = 0; i < m_candidate_pairs_count; ++i) {
            ice_candidate_pair_t *pair = m_candidate_pairs + i;
            ice_update_candidate_pair(pair, is_controlling);
        }
        agent_update_ordered_pairs();

        // Expire all transaction IDs for checks
        for (int i = 0; i < m_entriesStun_count; ++i) {
            agent_stun_entry_t *entry = m_entriesStun + i;
            if (entry->type == AGENT_STUN_ENTRY_TYPE_CHECK) {
                entry->transaction_id_expired = true;
            }
        }
    }

    void Agent::agent_arm_keepalive(agent_stun_entry_t *entry) {
        if (entry->state == AGENT_STUN_ENTRY_STATE_SUCCEEDED)
            entry->state = AGENT_STUN_ENTRY_STATE_SUCCEEDED_KEEPALIVE;

        if (entry->state != AGENT_STUN_ENTRY_STATE_SUCCEEDED_KEEPALIVE)
            return;

        int64_t period;
        switch (entry->type) {
            case AGENT_STUN_ENTRY_TYPE_RELAY:
                period = localdesp.candidates_count > 0 ? TURN_REFRESH_PERIOD : STUN_KEEPALIVE_PERIOD;
                break;
            case AGENT_STUN_ENTRY_TYPE_SERVER:
                period = STUN_KEEPALIVE_PERIOD;
                break;
            default:
#if JUICE_DISABLE_CONSENT_FRESHNESS
                period = STUN_KEEPALIVE_PERIOD;
#else
                period = MIN_CONSENT_CHECK_PERIOD +
                        rand32() % (MAX_CONSENT_CHECK_PERIOD - MIN_CONSENT_CHECK_PERIOD + 1);
#endif
                break;
        }



        entry->transaction_id_expired = true;
        agent_arm_transmission(entry, period);
    }

    int Agent::agent_send_stun_binding(agent_stun_entry_t *entry, stun_class_t msg_class, unsigned int error_code, const uint8_t *transaction_id, const addr_record_t *mapped) {
        // Send STUN Binding


        //	stun_message_t msg;
        //	memset(&msg, 0, sizeof(msg));
        //	msg.msg_class = msg_class;
        //	msg.msg_method = STUN_METHOD_BINDING;

        if ((msg_class == STUN_CLASS_RESP_SUCCESS || msg_class == STUN_CLASS_RESP_ERROR) &&
                !transaction_id) {
            SError << "AgentNo " << agentNo << " No transaction ID specified for STUN response";
            return -1;
        }


        /* write */
        stun::MessageStun msg(msg_class, STUN_METHOD_BINDING);

        //        msg.addAttribute(new stun::XorMappedAddress("192.168.0.19", 55164));
        //        msg.addAttribute(new stun::MessageIntegrity(20));
        //        msg.addAttribute(new stun::Fingerprint());
        //
        //  stun::Writer writer;
        //  writer.writeMessage(&msg, "75C96DDDFC38D194FEDF75986CF962A2D56F3B65F1F7");
        //  

        if (transaction_id)
            msg.setTransactionID((uint8_t*) transaction_id);
        else if (msg_class == STUN_CLASS_INDICATION)
            msg.setRandomTransactionID();
        else
            msg.setTransactionID(entry->transaction_id);

        const char *password = NULL;
        if (entry->type == AGENT_STUN_ENTRY_TYPE_CHECK) {
            // RFC 8445 7.2.2. Forming Credentials:
            // A connectivity-check Binding request MUST utilize the STUN short-term credential
            // mechanism. The username for the credential is formed by concatenating the username
            // fragment provided by the peer with the username fragment of the ICE agent sending the
            // request, separated by a colon (":"). The password is equal to the password provided by
            // the peer.
            switch (msg_class) {
                case STUN_CLASS_REQUEST:
                {
                    if (*remotedesp.ice_ufrag == '\0' || *remotedesp.ice_pwd == '\0') {
                        SError << "AgentNo " << agentNo << " Missing remote ICE credentials, dropping STUN binding request";
                        return 0;
                    }
                    snprintf(msg.credentials.username, STUN_MAX_USERNAME_LEN, "%s:%s", remotedesp.ice_ufrag, localdesp.ice_ufrag);
                    password = remotedesp.ice_pwd;

                    if (m_mode == AGENT_MODE_CONTROLLING) {
                        msg.ice_controlling = ice_tiebreaker;
                    } else if (m_mode == AGENT_MODE_CONTROLLED) {
                        msg.ice_controlled = ice_tiebreaker;
                    }


                    // RFC 8445 7.1.1. PRIORITY
                    // The PRIORITY attribute MUST be included in a Binding request and be set to the value
                    // computed by the algorithm in Section 5.1.2 for the local candidate, but with the
                    // candidate type preference of peer-reflexive candidates.
                    int family = entry->record.addr.ss_family;
                    int index = entry->pair && entry->pair->local
                            ? (int) (entry->pair->local - localdesp.candidates)
                            : 0;

                    msg.priority = ice_compute_priority(
                            Candidate::Type::PeerReflexive,
                            family,
                            1,
                            index,
                            entry->pair && entry->pair->local ? entry->pair->local->mTransportString : "UDP",
                            entry->pair && entry->pair->local ? entry->pair->local->mTransportType : Candidate::TransportType::Unknown
                            );

                    // RFC 8445 8.1.1. Nominating Pairs:
                    // Once the controlling agent has picked a valid pair for nomination, it repeats the
                    // connectivity check that produced this valid pair [...], this time with the
                    // USE-CANDIDATE attribute.
                    bool use_candidate = m_mode == AGENT_MODE_CONTROLLING && entry->pair &&
                            entry->pair->nomination_requested && !entry->pair->nominated;

                    if (use_candidate)
                        msg.use_candidate = true;
                    ++STUN_requests_sent;
                    entry->mode = m_mode; // save current mode in case of conflict

                    SInfo << "\033[1;36m" << "AgentNo " << agentNo << " send stun request " << " to " << (entry->type == AGENT_STUN_ENTRY_TYPE_CHECK ? "peer " : "server ") << entry->record.dump() << "\033[0m"; //  entry->dump(); ;                     

                    break;
                }
                case STUN_CLASS_RESP_SUCCESS:
                case STUN_CLASS_RESP_ERROR:
                {
                    password = localdesp.ice_pwd;
                    msg.error_code = error_code;
                    if (mapped)
                        msg.mapped = *mapped;
                    ++STUN_responses_sent;

                    SInfo << "\033[1;35m" << "AgentNo " << agentNo << " send stun response " << " to " << (entry->type == AGENT_STUN_ENTRY_TYPE_CHECK ? "peer " : "server ") << entry->dump() << "\033[0m"; //  entry->dump(); ;                     

                    break;
                }
                case STUN_CLASS_INDICATION:
                {
                    // RFC8445 11. Keepalives:
                    // When STUN is being used for keepalives, a STUN Binding Indication is used. The
                    // Indication MUST NOT utilize any authentication mechanism. It SHOULD contain the
                    // FINGERPRINT attribute to aid in demultiplexing, but it SHOULD NOT contain any other
                    // attributes.
                }
            }
        }


        stun::Writer writer;
        if (writer.writeMessage(&msg, password) < 0) {
            return -1;
        }

#if TURN
        if (entry->relay_entry) {
            // The datagram must be sent through the relay
            SDebug << "Sending STUN message via relay " << entry->record.dump();
            int ret;
            if (entry->pair && entry->pair->nominated)
                ret = agent_channel_send(entry->relay_entry, &entry->record, (uint8_t*) & writer.buffer[0], writer.buffer.size(), 0);
            else
                ret = agent_relay_send(entry->relay_entry, &entry->record, (uint8_t*) & writer.buffer[0], writer.buffer.size(), 0);

            if (ret < 0) {
                SWarn << "STUN message send via relay failed";
                return -1;
            }
            return 0;
        }
#endif

#if PRINTDEBUG

        printf("---------------\n");
        for (size_t i = 0; i < writer.buffer.size(); ++i) {
            if (i == 0 || i % 4 == 0) {
                printf("\n");
            }
            printf("%02X ", writer.buffer[i]);
        }
        printf("\n---------------\n");

#endif


        // char ip[40];  uint16_t port;
        //  IP::AddressToString(entry->record, ip, port) ;

        SDebug << "\033[34m" << "AgentNo " << agentNo << " send stun  " << (msg_class == STUN_CLASS_REQUEST ? "request " : (msg_class == STUN_CLASS_INDICATION ? "indication " : "response "))
                << "(summary: Sent Req " << STUN_requests_sent << ", Sent Resp " << STUN_responses_sent << ") "
                << " to " << (entry->type == AGENT_STUN_ENTRY_TYPE_CHECK ? "peer " : "server ") << entry->record.dump() << "\033[0m"; //  entry->dump(); ; 



        /* and read it again. */

#if PRINTDEBUG
        stun::MessageStun msgTmp;

        stun::Reader reader;

        int ret = reader.process((uint8_t*) & writer.buffer[0], writer.buffer.size(), &msgTmp);

        if (ret > 0 && password) {
            bool ret = reader.stun_check_integrity((uint8_t*) & writer.buffer[0], writer.buffer.size(), &msgTmp, password);
            if (!ret) {
                SWarn << "STUN integrity check failed, password";
            }
        }

        bool test = is_stun_datagram(writer.buffer.data(), writer.buffer.size());
        if (!test)
            SWarn << "Not stun packet";

#endif

        bool isTcp = false;
        if (entry->tuple) {
            isTcp = (entry->tuple->GetProtocol() == TransportTuple::Protocol::TCP);
        } else if (entry->pair && entry->pair->remote) {
            isTcp = (entry->pair->remote->mTransportString == "TCP" ||
                    entry->pair->remote->mTransportType == Candidate::TransportType::TcpActive ||
                    entry->pair->remote->mTransportType == Candidate::TransportType::TcpPassive ||
                    entry->pair->remote->mTransportType == Candidate::TransportType::TcpSo);
        }

        if (entry->tuple) {
            entry->tuple->Send(writer.buffer.data(), writer.buffer.size());
        } else if (isTcp) {
            if (socket->agent_direct_send_tcp(&writer.buffer[0], writer.buffer.size(), entry->record) < 0) {
                return -1;
            }
        } else if (socket->agent_direct_send(&writer.buffer[0], writer.buffer.size(), entry->record) < 0) {
            return -1;
        }


        return 0;
    }

    void Agent::agent_update_gathering_done() {

        for (int i = 0; i < m_entriesStun_count; ++i) {
            agent_stun_entry_t *entry = m_entriesStun + i;
            if (entry->type != AGENT_STUN_ENTRY_TYPE_CHECK &&
                    entry->state == AGENT_STUN_ENTRY_STATE_PENDING) {
                STrace << "AgentNo " << agentNo << " STUN server or relay entry " << i << " is still pending";
                return;
            }
        }
        if (!m_gathering_done) {
            SDebug << "AgentNo " << agentNo << " Candidate gathering done";
            localdesp.finished = true;
            m_gathering_done = true;

            agent_update_pac_timer();
            // callback
            //if (agent->config.cb_gathering_done)
            //agent->config.cb_gathering_done(agent, agent->config.user_ptr);

            iceList->onGatheringDoneCallback();

            SInfo << "\033[1;95m" << "AgentNo " << agentNo << " agent_update_gathering_done()" << "\033[0m";

        }

    }

    void Agent::agent_change_state(agent_state_t state) {
        m_state = state;
        STrace << "AgentNo " << agentNo << " agent_change_state " << state;

        iceList->onStateChangeCallback(state);

        switch (state) {
            case AGENT_STATE_DISCONNECTED:
                break;
            case AGENT_STATE_CONNECTING:
                break;
            case AGENT_STATE_CONNECTED:
                break;
            case AGENT_STATE_COMPLETED:
                break;
            case AGENT_STATE_FAILED:
                break;
        };
    }

    int Agent::agent_bookkeeping(int64_t &now) {

        m_next_timestamp = now + (int64_t) 60000;

        if (m_state == AGENT_STATE_DISCONNECTED || m_state == AGENT_STATE_GATHERING)
            return 0;


#if 1
        static int64_t prev = 0;

        // std::cout << "\033[31m" << "This text is red." << std::endl;


        SDebug << "\033[32m" << "AgentNo " << agentNo << " Bookkeeping " << now - prev << " .......................................................................................................";



        prev = now;

#else
        SDebug << "AgentNo " << agentNo << " Bookkeeping.................................................................................";
#endif 

        for (int i = 0; i < m_entriesStun_count; ++i) {
            agent_stun_entry_t *entry = m_entriesStun + i;



            SDebug << "AgentNo " << agentNo << " ent " << i << entry->dump();
            // STUN requests transmission or retransmission
            if (entry->state == AGENT_STUN_ENTRY_STATE_PENDING) {
                if (entry->next_transmission > now)
                    continue;

                if (entry->retransmissions >= 0) {

                    SDebug << "STUN entry " << i << " Sending request to " << " ( " << entry->retransmissions << " retransmission " << (entry->retransmissions >= 2 ? "s" : "") << " left)";

                    if (entry->transaction_id_expired) {
                        random_bytes(entry->transaction_id, STUN_TRANSACTION_ID_SIZE);
                        entry->transaction_id_expired = false;
                    }
                    int ret;
                    switch (entry->type) {
                        case AGENT_STUN_ENTRY_TYPE_RELAY:
#if TURN
                            ret = agent_send_turn_allocate_request(entry, STUN_METHOD_ALLOCATE);
#endif
                            break;

                        default:
                            ret = agent_send_stun_binding(entry, STUN_CLASS_REQUEST, 0, NULL, NULL);
                            break;
                    };

                    if (ret >= 0) {
                        --entry->retransmissions;
                        if (entry->retransmissions < 0) {
                            entry->next_transmission = now + LAST_STUN_RETRANSMISSION_TIMEOUT;
                        } else {
                            entry->next_transmission = now + entry->retransmission_timeout;
                            entry->retransmission_timeout *= 2;
                        }
                        continue;
                    }
                }

                // Failure sending or end of retransmissions
                SDebug << "AgentNo " << agentNo << "STUN entry " << i << " Failed";
                entry->state = AGENT_STUN_ENTRY_STATE_FAILED;
                entry->next_transmission = 0;

                switch (entry->type) {
                    case AGENT_STUN_ENTRY_TYPE_RELAY:
                        LTrace("TURN allocation failed");
                        agent_update_gathering_done();
                        break;

                    case AGENT_STUN_ENTRY_TYPE_SERVER:
                        STrace << "AgentNo " << agentNo << " STUN server binding failed";
                        agent_update_gathering_done();
                        break;

                    default:
                        if (entry->pair) {
                            SWarn << "AgentNo " << agentNo << " Candidate pair check failed";
                            entry->pair->state = ICE_CANDIDATE_PAIR_STATE_FAILED;
                        }
                        break;
                }
            }// STUN keepalives
            else if (entry->state == AGENT_STUN_ENTRY_STATE_SUCCEEDED_KEEPALIVE) {
#if JUICE_DISABLE_CONSENT_FRESHNESS
                // No expiration
#else
                // Consent freshness expiration
                if (entry->pair && entry->pair->consent_expiry <= now) {
                    SDebug << "AgentNo " << agentNo << "STUN entry " << i << " Consent expired for candidate pair";
                    entry->pair->state = ICE_CANDIDATE_PAIR_STATE_FAILED;
                    entry->state = AGENT_STUN_ENTRY_STATE_FAILED;
                    entry->next_transmission = 0;
                    continue;
                }
#endif

                if (entry->next_transmission > now)
                    continue;

                SDebug << "AgentNo " << agentNo << "STUN entry " << i << " Sending keepalive";

                random_bytes(entry->transaction_id, STUN_TRANSACTION_ID_SIZE);
                entry->transaction_id_expired = false;

                int ret;
                switch (entry->type) {
                    case AGENT_STUN_ENTRY_TYPE_RELAY:
                        // RFC 8445 5.1.1.4. Keeping Candidates Alive:
                        // Refreshes for allocations are done using the Refresh transaction, as described in
                        // [RFC5766]
#if TURN                        
                        ret = agent_send_turn_allocate_request(entry, STUN_METHOD_REFRESH);
#endif                        
                        break;
                    case AGENT_STUN_ENTRY_TYPE_SERVER:
                        // RFC 8445 5.1.1.4. Keeping Candidates Alive:
                        // For server-reflexive candidates learned through a Binding request, the bindings
                        // MUST be kept alive by additional Binding requests to the server.
                        ret = agent_send_stun_binding(entry, STUN_CLASS_REQUEST, 0, NULL, NULL);
                        break;
                    default:
#if JUICE_DISABLE_CONSENT_FRESHNESS
                        // RFC 8445 11. Keepalives:
                        // All endpoints MUST send keepalives for each data session. [...] STUN keepalives
                        // MUST be used when an ICE agent is a full ICE implementation and is communicating
                        // with a peer that supports ICE (lite or full). [...] When STUN is being used for
                        // keepalives, a STUN Binding Indication is used [RFC5389].
                        ret = agent_send_stun_binding(agent, entry, STUN_CLASS_INDICATION, 0, NULL, NULL);
#else
                        // RFC 7675 4. Design Considerations:
                        // STUN binding requests sent for consent freshness also serve the keepalive purpose
                        // (i.e., to keep NAT bindings alive). Because of that, dedicated keepalives (e.g.,
                        // STUN Binding Indications) are not sent on candidate pairs where consent requests
                        // are sent, in accordance with Section 20.2.3 of [RFC5245].
                        ret = agent_send_stun_binding(entry, STUN_CLASS_REQUEST, 0, NULL, NULL);
#endif
                        break;
                }

                if (ret < 0) {
                    SWarn << "AgentNo " << agentNo << "Sending keepalive failed";
                    agent_arm_transmission(entry, STUN_KEEPALIVE_PERIOD);
                    continue;
                }

                agent_arm_keepalive(entry);

            } else {
                // Entry does not transmit, unset next transmission
                entry->next_transmission = 0;
            }
        }

        int pending_count = 0;
        ice_candidate_pair_t *nominated_pair = NULL;
        ice_candidate_pair_t *selected_pair = NULL;
        for (int i = 0; i < m_candidate_pairs_count; ++i) {
            ice_candidate_pair_t *pair = m_ordered_pairs[i];
            if (pair->nominated) {
                // RFC 8445 8.1.1. Nominating Pairs:
                // If more than one candidate pair is nominated by the controlling agent, and if the
                // controlled agent accepts multiple nominations requests, the agents MUST produce the
                // selected pairs and use the pairs with the highest priority.
                if (!nominated_pair) {
                    nominated_pair = pair;
                    selected_pair = pair;
                }
            } else if (pair->state == ICE_CANDIDATE_PAIR_STATE_SUCCEEDED) {
                if (!selected_pair)
                    selected_pair = pair;
            } else if (pair->state == ICE_CANDIDATE_PAIR_STATE_PENDING) {
                if (m_mode == AGENT_MODE_CONTROLLING && selected_pair) {
                    // A higher-priority pair will be used, we can stop checking.
                    // Entries will be synchronized after the current loop.
                    SDebug << "AgentNo " << agentNo << " Cancelling check for lower-priority pair";
                    pair->state = ICE_CANDIDATE_PAIR_STATE_FROZEN;
                } else {
                    ++pending_count;
                }
            }
        }

        if (m_mode == AGENT_MODE_CONTROLLING && nominated_pair) {
            // RFC 8445 8.1.1. Nominating Pairs:
            // Once the controlling agent has successfully nominated a candidate pair, the agent MUST
            // NOT nominate another pair for same component of the data stream within the ICE session.
            for (int i = 0; i < m_candidate_pairs_count; ++i) {
                ice_candidate_pair_t *pair = m_ordered_pairs[i];
                if (pair != nominated_pair && pair->state == ICE_CANDIDATE_PAIR_STATE_PENDING) {
                    // Entries will be synchronized after the current loop.
                    SDebug << "AgentNo " << agentNo << " Cancelling check for non-nominated pair";
                    pair->state = ICE_CANDIDATE_PAIR_STATE_FROZEN;
                }
            }
            pending_count = 0;
        }

        // Cancel entries of frozen pairs
        for (int i = 0; i < m_entriesStun_count; ++i) {
            agent_stun_entry_t *entry = m_entriesStun + i;
            if (entry->pair && entry->pair->state == ICE_CANDIDATE_PAIR_STATE_FROZEN &&
                    entry->state != AGENT_STUN_ENTRY_STATE_IDLE &&
                    entry->state != AGENT_STUN_ENTRY_STATE_CANCELLED) {
                SDebug << "AgentNo " << agentNo << "STUN entry " << i << " Cancelled";
                entry->state = AGENT_STUN_ENTRY_STATE_CANCELLED;
                entry->next_transmission = 0;
            }
        }

        if (nominated_pair && nominated_pair->state == ICE_CANDIDATE_PAIR_STATE_FAILED) {
            SWarn << "AgentNo " << agentNo << " Lost connectivity";
            agent_change_state(AGENT_STATE_FAILED);
            //atomic_store(&selected_entry, NULL); // disallow sending
            m_selected_entry = NULL;


            SInfo << "\033[31m" << "Share this ip to your peer " << localdesp.dump(); // print color  red
            // Set text color to blue and background to yellow

            SInfo << "\033[0m" << "AgentNo " << agentNo << " AGENT_STATE_FAILED timer " << (m_next_timestamp - now); //reset color to default

            //start_timer(m_next_timestamp - now);
            return 0;
        }

        if (selected_pair) {
            // Change selected entry if this is a new selected pair
            if (m_selected_pair != selected_pair) {
                LInfo(selected_pair->nominated ? "New selected and nominated pair"
                        : "New selected pair");
                m_selected_pair = selected_pair;



                // Start nomination timer if controlling
                if (m_mode == AGENT_MODE_CONTROLLING)
                    nomination_timestamp = now + 2000;

                for (int i = 0; i < m_entriesStun_count; ++i) {
                    agent_stun_entry_t *entry = m_entriesStun + i;
                    if (entry->pair == selected_pair) {
                        //atomic_store(&agent->selected_entry, entry);
                        m_selected_entry = entry;
                        break;
                    }
                }

                SInfo << "\033[35m" << "AgentNo " << agentNo << "  final selected and nominated pair " << selected_pair->dump() << " " << (m_selected_entry->tuple ? m_selected_entry->tuple->Dump() : "") << "\033[0m";
            }

            if (nominated_pair) {
                // Completed
                // Do not allow direct transition from connecting to completed
                if (m_state == AGENT_STATE_CONNECTING)
                    agent_change_state(AGENT_STATE_CONNECTED);

                agent_change_state(AGENT_STATE_COMPLETED);

                SInfo << "\033[35m" << "AgentNo ""Nominated pair are Completed " << nominated_pair->dump() << "\033[0m";


                agent_stun_entry_t *nominated_entry = NULL;
                agent_stun_entry_t *relay_entry = NULL;
                for (int i = 0; i < m_entriesStun_count; ++i) {
                    agent_stun_entry_t *entry = m_entriesStun + i;
                    if (entry->pair && entry->pair == nominated_pair) {
                        nominated_entry = entry;
                        relay_entry = nominated_entry->relay_entry;
                        break;
                    }
                }

                // Enable keepalive for the entry of the nominated pair
                if (nominated_entry &&
                        nominated_entry->state != AGENT_STUN_ENTRY_STATE_SUCCEEDED_KEEPALIVE) {
                    nominated_entry->state = AGENT_STUN_ENTRY_STATE_SUCCEEDED_KEEPALIVE;
                    agent_arm_keepalive(nominated_entry);
                }

                // If the entry of the nominated candidate is relayed locally, we need also to
                // refresh the corresponding TURN session regularly
                if (relay_entry && relay_entry->state != AGENT_STUN_ENTRY_STATE_SUCCEEDED_KEEPALIVE) {
                    relay_entry->state = AGENT_STUN_ENTRY_STATE_SUCCEEDED_KEEPALIVE;
                    agent_arm_keepalive(relay_entry);
                }

                // Disable keepalives for other entries
                for (int i = 0; i < m_entriesStun_count; ++i) {
                    agent_stun_entry_t *entry = m_entriesStun + i;
                    if (entry != nominated_entry && entry != relay_entry &&
                            entry->state == AGENT_STUN_ENTRY_STATE_SUCCEEDED_KEEPALIVE)
                        entry->state = AGENT_STUN_ENTRY_STATE_SUCCEEDED;
                }

            } else {
                // Connected
                agent_change_state(AGENT_STATE_CONNECTED);

                if (m_mode == AGENT_MODE_CONTROLLING && !selected_pair->nomination_requested) {
                    if (pending_count == 0 ||
                            (nomination_timestamp && now >= nomination_timestamp)) {
                        // Nominate selected
                        SDebug << "AgentNo " << agentNo << " Requesting pair nomination (controlling)";
                        selected_pair->nomination_requested = true;
                        for (int i = 0; i < m_entriesStun_count; ++i) {
                            agent_stun_entry_t *entry = m_entriesStun + i;
                            if (entry->pair && entry->pair == selected_pair) {
                                entry->state =
                                        AGENT_STUN_ENTRY_STATE_PENDING; // we don't want keepalives
                                entry->transaction_id_expired = true; // this is a new request
                                agent_arm_transmission(entry, 0); // transmit now
                                break;
                            }
                        }
                    } else if (nomination_timestamp &&
                            m_next_timestamp > nomination_timestamp) {
                        m_next_timestamp = nomination_timestamp;
                    }
                }
            }

        } else if (pending_count == 0 && pac_timestamp) {
            // RFC 8863: While the timer is still running, the ICE agent MUST NOT update a checklist
            // state from Running to Failed, even if there are no pairs left in the checklist to check.
            if (now >= pac_timestamp) {
                SWarn << "AgentNo " << agentNo << " Connectivity timer expired";
                agent_change_state(AGENT_STATE_FAILED);
                //atomic_store(&selected_entry, NULL); // disallow sending
                m_selected_entry = NULL;
                // SDebug << "\033[31m" << "Share this ip to your peer " << localdesp.dump(); // red color
                SDebug << "\033[0m" << "AgentNo " << agentNo << " AGENT_STATE_FAILED timer " << (m_next_timestamp - now); // reset to default color
                //start_timer(m_next_timestamp - now);
                return 0;
            } else if (m_next_timestamp > pac_timestamp) {
                m_next_timestamp = pac_timestamp;
            }
        }

        for (int i = 0; i < m_entriesStun_count; ++i) {
            agent_stun_entry_t *entry = m_entriesStun + i;
            if (entry->next_transmission && m_next_timestamp > entry->next_transmission)
                m_next_timestamp = entry->next_transmission;

#if JUICE_DISABLE_CONSENT_FRESHNESS
            // No expiration
#else
            if (entry->state == AGENT_STUN_ENTRY_STATE_SUCCEEDED_KEEPALIVE && entry->pair &&
                    m_next_timestamp > entry->pair->consent_expiry)
                m_next_timestamp = selected_pair->consent_expiry;
#endif
        }

        SDebug << "\033[34m" << "AgentNo " << agentNo << " Share this ip to your peer " << localdesp.dump(); // print color  blue
        if (mConfig.api)
            mConfig.api->Insert(mConfig.api->mac_addr, localdesp.dump());

        SDebug << "\033[0m" << "AgentNo " << agentNo << " Bookkeeping end timer " << (m_next_timestamp - now); // reset to default color 
        start_timer(m_next_timestamp - now);
        return 0;
    }


#define ICE_PAC_TIMEOUT 39500 // msecs

    /* perform connectivity check*/
    void Agent::agent_update_pac_timer() {
        if (pac_timestamp)
            return;

        // RFC 8863: The ICE agent will start its timer once it believes ICE connectivity checks are
        // starting. This occurs when the agent has sent the values needed to perform connectivity
        // checks (e.g., the Username Fragment and Password [...]) and has received some indication that
        // the remote side is ready to start connectivity checks, typically via receipt of the values
        // mentioned above.
        if (*remotedesp.ice_ufrag != '\0' && m_gathering_done) {
            LInfo("Connectivity timer started");
            pac_timestamp = current_timestamp() + ICE_PAC_TIMEOUT;
        }
    }

    int Agent::agent_set_remote_description(const char *sdp) {

        STrace << "AgentNo " << agentNo << " agent_set_remote_description";


        ice_description_t remote;
        int ret = ice_parse_sdp(sdp, &remote);
        if (ret < 0) {
            switch (ret) {
                case ICE_PARSE_MISSING_UFRAG:
                    SError << "Missing ICE user fragment in remote description";
                    break;
                case ICE_PARSE_MISSING_PWD:
                    SError << "Missing ICE password in remote description";
                    break;
                default:
                    SError << "Failed to parse remote SDP description";
                    break;
            }

            return -1;
        }

        if (remotedesp.ice_ufrag[0] != '\0') {
            // There is already a remote description
            if (strcmp(remotedesp.ice_ufrag, remote.ice_ufrag) == 0 &&
                    strcmp(remotedesp.ice_pwd, remote.ice_pwd) == 0) {
                SDebug << "Remote description is already set, ignoring";

                return -1;
            }

            SWarn << "ICE restart is not supported";
            return -1;
        }

        remotedesp = remote;


        // std::sort(remotedesp.candidates,remotedesp.candidates +remotedesp.candidates_count , comp);

        agent_update_pac_timer();

        if (remotedesp.ice_lite && m_mode != AGENT_MODE_CONTROLLING) {
            // RFC 8445 6.1.1. Determining Role:
            // The full agent MUST take the controlling role, and the lite agent MUST take the
            // controlled role.
            SDebug << "AgentNo " << agentNo << " Remote ICE agent is lite,  assuming controlling mode";
            m_mode = AGENT_MODE_CONTROLLING;
        } else if (m_mode == AGENT_MODE_UNKNOWN) {
            SDebug << "AgentNo " << agentNo << "Assuming controlled mode";
            m_mode = AGENT_MODE_CONTROLLED;
        }

        // There is only one component, therefore we can unfreeze already existing pairs now
        SDebug << "AgentNo " << agentNo << " Unfreezing " << (int) m_candidate_pairs_count << " existing candidate pairs ";

        for (int i = 0; i < m_candidate_pairs_count; ++i) {
            agent_unfreeze_candidate_pair(m_candidate_pairs + i);
        }


        SDebug << "AgentNo " << agentNo << " Adding " << (int) remotedesp.candidates_count << " candidates from remote description";
        for (int i = 0; i < remotedesp.candidates_count; ++i) {
            Candidate *remote_cand = &remotedesp.candidates[ i];
            if (agent_add_candidate_pairs_for_remote(remote_cand))
                LWarn("Failed to add candidate pair");
        }

        start_timer(0);
        return 0;

    }

    int Agent::agent_resolve_servers(addrinfo* start) // resolve local server
    {


        addrinfo* res = start;
        int i = 0;
        for (; res != NULL; res = res->ai_next) {

            STrace << "AgentNo " << agentNo << " Registering STUN server request  " << m_entriesStun_count;

            agent_stun_entry_t *entry = m_entriesStun + m_entriesStun_count;
            entry->type = AGENT_STUN_ENTRY_TYPE_SERVER;
            entry->state = AGENT_STUN_ENTRY_STATE_PENDING;
            entry->pair = NULL;

            //entry->record = records[i];

            IP::CopyAddress(res->ai_addr, entry->record);

            random_bytes(entry->transaction_id, STUN_TRANSACTION_ID_SIZE);
            entry->transaction_id_expired = false;
            ++m_entriesStun_count;


            //char ip[40];  uint16_t port;
            // IP::AddressToString(entry->record, ip, port) ;
            //SDebug << "AgentNo " << agentNo << " add " << ip << ":" <<port;

            agent_arm_transmission(entry, STUN_PACING_TIME * i++);


            STrace << "AgentNo " << agentNo << " timer Resolved severs" << entry->dump();
            //start_timer(200);



            //break; // Arvind remote it later
        }

        if (i)
            start_timer(0); // m_next_timestamp = 0; onTimer();



        return 0;
    }

    int Agent::agent_get_selected_candidate_pair(Candidate *local, Candidate *remote) {

        ice_candidate_pair_t *pair = m_selected_pair;
        if (!pair) {

            return -1;
        }

        if (local)
            *local = pair->local ? *pair->local : localdesp.candidates[0];
        if (remote)
            *remote = *pair->remote;


        return 0;
    }

    int Agent::agent_send(uint8_t* data, uint32_t nbytes, int ds) {
        // Try not to lock in the send path
        agent_stun_entry_t *selected_entry = m_selected_entry;
        if (!selected_entry) {
            SError << "AgentNo " << agentNo << " Send while ICE is not connected ";
            return -1;
        }

#if TURN
        if (m_selected_entry->relay_entry) {
            // The datagram should be sent through the relay, use a channel to minimize overhead
            //conn_lock(agent); // We have to lock  // TBD // Arvind Ravind 
            int ret = agent_channel_send(selected_entry->relay_entry, &selected_entry->record, data, nbytes, ds);
            //conn_unlock(agent);
            return ret;
        }
#endif
        if (selected_entry->tuple) {
            selected_entry->tuple->Send(data, nbytes);
            return 0;
        }

        return socket->agent_direct_send(data, nbytes, selected_entry->record);

        //return agent_direct_send(agent, &selected_entry->record, data, size, ds);
    }

#if AGENT_DEBUG

    std::string agent_stun_entry::dump() {
        std::string ret = " stun state ";
        switch (state) {
            case AGENT_STUN_ENTRY_STATE_PENDING:
                ret += "pending";
                break;

            case AGENT_STUN_ENTRY_STATE_CANCELLED:
                ret += "canceled";
                break;

            case AGENT_STUN_ENTRY_STATE_FAILED:
                ret += "failed";
                break;

            case AGENT_STUN_ENTRY_STATE_SUCCEEDED:
                ret += "succeded";
                break;

            case AGENT_STUN_ENTRY_STATE_SUCCEEDED_KEEPALIVE:
                ret += "succeded keep live";
                break;

            case AGENT_STUN_ENTRY_STATE_IDLE:
                ret += "idle";
                break;
        };




        ret += ", stun type  ";
        switch (type) {

            case AGENT_STUN_ENTRY_TYPE_EMPTY:
                ret += "empty";
                break;

            case AGENT_STUN_ENTRY_TYPE_SERVER:
                ret += "server";
                break;

            case AGENT_STUN_ENTRY_TYPE_RELAY:
                ret += "relay";
                break;

            case AGENT_STUN_ENTRY_TYPE_CHECK:
                ret += "check";
                break;


        };


        ret += ", mode  ";
        switch (mode) {
            case AGENT_MODE_UNKNOWN:
                ret += "unknown";
                break;

            case AGENT_MODE_CONTROLLED:
                ret += "controlled";
                break;

            case AGENT_MODE_CONTROLLING:
                ret += "controlling";
                break;

        };

        ret += " to ";

        char ip[40];
        uint16_t port;
        IP::AddressToString(record, ip, 40, port);

        ret += ip + std::string(":") + std::to_string(port);


        if (pair)
            ret += " pair dump " + pair->dump();


        if (tuple)
            ret += " tuple " + tuple->Dump();


        return ret;

    }

    std::string ice_candidate_pair::dump() {
        std::string ret = " candidate state pair ";
        switch (state) {
            case ICE_CANDIDATE_PAIR_STATE_PENDING:
                ret += "pending";
                break;

            case ICE_CANDIDATE_PAIR_STATE_SUCCEEDED:
                ret += "succeded";
                break;

            case ICE_CANDIDATE_PAIR_STATE_FAILED:
                ret += "failed";
                break;

            case ICE_CANDIDATE_PAIR_STATE_FROZEN:
                ret += "frozen";
                break;


        };

        ret += " pair ";

        std::string transport = "UDP";
        if (local && !local->mTransportString.empty()) {
            transport = local->mTransportString;
        } else if (remote && !remote->mTransportString.empty()) {
            transport = remote->mTransportString;
        }

        ret += "Transport:" + transport + " ";


        char ip[40];
        uint16_t port;

        if (local) {

            IP::AddressToString(local->resolved, ip, 40, port);
            ret += std::string("Local:") + ip + std::string(":") + std::to_string(port);

            ret += " < > ";
        } else
            ret += "Local:Xored local stun request < > ";

        if (remote) {
            IP::AddressToString(remote->resolved, ip, 40, port);
            ret += std::string("Remote:") + ip + std::string(":") + std::to_string(port);
        }


        return ret;
    }

    std::string Agent::dump() {
        std::string ret = " Agent state ";
        switch (m_state) {
            case AGENT_STATE_DISCONNECTED:
                ret += "disconnected";
                break;

            case AGENT_STATE_GATHERING:
                ret += "gathering";
                break;

            case AGENT_STATE_CONNECTING:
                ret += "connecting";
                break;

            case AGENT_STATE_CONNECTED:
                ret += "connected";
                break;

            case AGENT_STATE_COMPLETED:
                ret += "completed";
                break;

            case AGENT_STATE_FAILED:
                ret += "failed";
                break;


        };

        return ret;
    }

    int Agent::parse_sdp_line(const char *line, ice_description_t *description) {
        const char *arg;
        if (match_prefix1(line, "a=ice-ufrag:", &arg)) {
            sscanf(arg, "%256s", description->ice_ufrag);
            return 0;
        }
        if (match_prefix1(line, "a=ice-pwd:", &arg)) {
            sscanf(arg, "%256s", description->ice_pwd);
            return 0;
        }
        if (match_prefix1(line, "a=ice-lite", &arg)) {
            description->ice_lite = true;
            return 0;
        }
        if (match_prefix1(line, "a=end-of-candidates", &arg)) {
            description->finished = true;
            return 0;
        }
        Candidate candidate;

        //    candidate.parse(line);
        //    if (ice_parse_candidate_sdp(line, &candidate) == 0) {
        //            if( ice_add_candidate(&candidate, description) != nullptr);  
        //            return 0;
        //    }

        if (!ice_add_remote_candidate(line)) {
            return 0;
        }

        return ICE_PARSE_IGNORED;
    }

    int Agent::ice_parse_sdp(const char *sdp, ice_description_t *description) {
        //memset(description, 0, sizeof(*description));
        description->ice_lite = false;
        description->candidates_count = 0;
        description->finished = false;

        char buffer[1024];
        size_t size = 0;
        while (*sdp) {
            if (*sdp == '\n') {
                if (size) {
                    buffer[size++] = '\0';
                    if (parse_sdp_line(buffer, description) == ICE_PARSE_ERROR)
                        return ICE_PARSE_ERROR;

                    size = 0;
                }
            } else if (*sdp != '\r' && size + 1 < 1024) {
                buffer[size++] = *sdp;
            }
            ++sdp;
        }
        //ice_sort_candidates(description);

        std::sort(description->candidates, description->candidates + description->candidates_count, comp);

        STrace << "Parsed remote description: ufrag= " << description->ice_ufrag << " pwd= " << description->ice_pwd << " candidates= " << description->candidates_count;

        if (*description->ice_ufrag == '\0')
            return ICE_PARSE_MISSING_UFRAG;

        if (*description->ice_pwd == '\0')
            return ICE_PARSE_MISSING_PWD;

        return 0;
    }

    int Agent::parse_sdp_candidate(const char *line, Candidate *candidate) {
        //memset(candidate, 0, sizeof(*candidate));

        line = skip_prefix(line, "a=");
        line = skip_prefix(line, "candidate:");

        char transport[32 + 1] = {0};
        char type[32 + 1] = {0};


        char foundation[32 + 1] = {0}; // 1 to 32 characters
        char hostname[256 + 1] = {0};
        char service[32 + 1] = {0};

        if (sscanf(line, "%32s %d %32s %u %256s %32s typ %32s",
                foundation, &candidate->mComponent, transport,
                &candidate->mPriority, hostname, service, type) != 7) {
            SWarn << "Failed to parse candidate: " << line;
            return ICE_PARSE_ERROR;
        }

        candidate->mFoundation.assign(foundation);
        candidate->mNode.assign(hostname);
        candidate->mService.assign(service);
        for (int i = 0; transport[i]; ++i)
            transport[i] = toupper((unsigned char) transport[i]);

        for (int i = 0; type[i]; ++i)
            type[i] = tolower((unsigned char) type[i]);

        candidate->mTransportString = transport;

        if (strcmp(type, "host") == 0)
            candidate->mType = Candidate::Type::Host;
        else if (strcmp(type, "srflx") == 0)
            candidate->mType = Candidate::Type::ServerReflexive;
        else if (strcmp(type, "relay") == 0)
            candidate->mType = Candidate::Type::Relayed;
        else if (strcmp(type, "prflx") == 0)
            candidate->mType = Candidate::Type::PeerReflexive;
        else {
            SWarn << "Ignoring candidate with unknown type " << type;
            return ICE_PARSE_IGNORED;
        }

        if (strcmp(transport, "UDP") != 0 && strcmp(transport, "TCP") != 0) {
            SWarn << "Ignoring candidate with unsupported transport " << transport;
            return ICE_PARSE_IGNORED;
        }

        if (strcmp(transport, "UDP") == 0) {
            candidate->mTransportType = Candidate::TransportType::Udp;
        } else if (strcmp(transport, "TCP") == 0) {
            candidate->mTransportType = Candidate::TransportType::TcpUnknown;
            const char *tcptype_ptr = strstr(line, "tcptype ");
            if (tcptype_ptr) {
                char tcptype_str[32 + 1] = {0};
                if (sscanf(tcptype_ptr, "tcptype %32s", tcptype_str) == 1) {
                    for (int i = 0; tcptype_str[i]; ++i)
                        tcptype_str[i] = tolower((unsigned char) tcptype_str[i]);

                    if (strcmp(tcptype_str, "active") == 0) {
                        candidate->mTransportType = Candidate::TransportType::TcpActive;
                    } else if (strcmp(tcptype_str, "passive") == 0) {
                        candidate->mTransportType = Candidate::TransportType::TcpPassive;
                    } else if (strcmp(tcptype_str, "so") == 0) {
                        candidate->mTransportType = Candidate::TransportType::TcpSo;
                    }
                }
            }
        }

        return 0;
    }

    int Agent::ice_parse_candidate_sdp(const char *line, Candidate *candidate) {
        const char *arg;
        if (match_prefix1(line, "a=candidate:", &arg)) {
            int ret = parse_sdp_candidate(line, candidate);
            if (ret < 0)
                return ret;
            //ice_resolve_candidate(candidate, ICE_RESOLVE_MODE_SIMPLE);

            //  candidate->resolve();


            return 0;
        }
        return ICE_PARSE_ERROR;
    }

    void Agent::resolveHostname(Candidate *cand) {


        SDebug << "resolve " << cand->mNode << ":" << cand->mService;

        CDNResolve *cdnResolve = new CDNResolve();

        cdnResolve->type = CDNResolve::Type::CANDIDATE;
        cdnResolve->cand = cand;

        resolve(cand->mNode, std::stoi(cand->mService), Application::uvGetLoop(), cdnResolve);
        //break;


    }

    void Agent::resolveStunServer() {

        for (const IceServer_conf &icesv : mConfig.iceServers) {
            SDebug << "resolve " << icesv.hostname << ":" << icesv.port;
            if (icesv.type == IceServer_conf::Type::Stun) {
                CDNResolve *cdnResolve = new CDNResolve();

                cdnResolve->type = CDNResolve::Type::ICESERVER;
                cdnResolve->icesv = &icesv;
                resolve(icesv.hostname, icesv.port, Application::uvGetLoop(), cdnResolve, true);
            }
            //break;
        }

    }

    void Agent::resolveTurnServer() {

        for (const IceServer_conf &icesv : mConfig.iceServers) {
            SDebug << "resolve " << icesv.hostname << ":" << icesv.port;
            if (icesv.type == IceServer_conf::Type::Turn) {
                CDNResolve *cdnResolve = new CDNResolve();
                cdnResolve->type = CDNResolve::Type::ICESERVER;
                cdnResolve->icesv = &icesv;

                resolve(icesv.hostname, icesv.port, Application::uvGetLoop(), cdnResolve, true);
            }
            //break;
        }

    }

    void Agent::cbDnsResolve(addrinfo* res, void* ptr) // paired with resolveStunServer and resolveHostname
    {
        SDebug << "AgentNo " << agentNo << " On Candidate Address resolved ";

        // SDebug <<  "IceServer_conf" <<  ip << ":" << port  ;

        // IceServer_conf *icesv = (IceServer_conf *)ptr;
        // icesv->ip = ip;

        //StartAgent( icesv->ip,  icesv->port);

        CDNResolve *cdnResolve = (CDNResolve*) ptr;


        Candidate * tmp{nullptr};
        IceServer_conf * icesv{nullptr};
        ;

        if (cdnResolve->type == CDNResolve::Type::CANDIDATE) {
            tmp = cdnResolve->cand;
        } else if (cdnResolve->type == CDNResolve::Type::ICESERVER) {
            icesv = cdnResolve->icesv;
        }


        if (!res) {
            SDebug << "AgentNo " << agentNo << " Failed to : " << tmp->mNode << ":" << tmp->mService;
            if (tmp)
                delete tmp;


            return;
        } else if (tmp) {
            Candidate *candStored = ice_add_candidate(tmp, &remotedesp);
            if (tmp)
                delete tmp;

            agent_resolve_hostname(res, candStored); // resolve remote candidate

        } else if (icesv) {
            if (icesv->type == IceServer_conf::Type::Turn) {
#if TURN
                agent_resolve_TurnServers(res, icesv);
#endif
            } else if (icesv->type == IceServer_conf::Type::Stun)
                agent_resolve_servers(res); // google stun://google server resolve for local ice candidate

        } else {
            SError << "Not a valid state.";
            exit(0);
        }

        delete cdnResolve;

    }

    //void Agent::resolveIp( Candidate *cand )
    //{
    //    SDebug << "resolveName " <<  cand->mNode  << ":" << cand->port() << " addd " << cand;
    //    
    //   resolveIP(cand->resolved.addr,   Application::uvGetLoop(),  cand) ;
    //}


    //void Agent::cbNameResolve(  const char* hostname, const char* service,  void* ptr) // paired with resolveIp;
    //{
    //     //SDebug <<  "cbNameResolve " <<  hostname << ":" << service  ;
    //     
    //     
    //    Candidate *cand = (Candidate *)ptr;
    //     
    //   // STrace << "AgentNo " << agentNo << " On Candidate Name resolved " <<  hostname << ":" << service <<  " "  << string(*cand) << " " <<  cand ;
    //    
    //    SDebug << "AgentNo " << agentNo << " About to pair remote candidate: " << cand->address() << ":" << cand->port()  ;
    //    
    //       
    //   // cand->bResolved = true;
    //    
    //    
    //     
    //}

    int Agent::agent_resolve_hostname(addrinfo* start, void *ptr) {



        addrinfo* res = start;
        //    int i = 0 ;
        for (; res != NULL; res = res->ai_next) {

            // STrace << "AgentNo " << agentNo <<  " Registering STUN server request  " <<   m_entriesStun_count ;

            Candidate *cand = (Candidate *) ptr;

            IP::CopyAddress(res->ai_addr, cand->resolved);


            STrace << "AgentNo " << agentNo << " Resolved hostname" << cand->mNode << " ->" << cand->address() << ":" << cand->port();
            //start_timer(200);

            ice_add_remote_candidate(cand);

            break; // Arvind remote it later
        }


        return 0;
    }

    int Agent::start_timer(int64_t timeout_ms) {

        if (timeout_ms < 0 && timeout_ms > 30000) {
            SError << "AgentNo " << agentNo << " Stun timer can no be negative or very large > than 30000ms. timeout_ms: " << timeout_ms;
            exit(0);
        }

        if (bTimerActive) {
            _timer.Start(timeout_ms, 0);
        }
        return 0;
    }

    void Agent::close_timer() {
        bTimerActive = false;
    }


    /////////////////////////////// turn code //////////////////////////////////////////////////////
#if TURN  

    int Agent::agent_process_turn_allocate(stun::MessageStun *msg, agent_stun_entry_t *entry) {



        if (msg->msg_method != STUN_METHOD_ALLOCATE && msg->msg_method != STUN_METHOD_REFRESH)
            return -1;

        if (entry->type != AGENT_STUN_ENTRY_TYPE_RELAY) {
            SWarn << "AgentNo " << agentNo << " Received TURN " << (msg->msg_method == STUN_METHOD_ALLOCATE ? "Allocate" : "Refresh")
                    << " message for a non-relay entry, ignoring";
            return -1;
        }
        if (!entry->turn) {
            SError << "Missing TURN state on relay entry";
            return -1;
        }

        switch (msg->msg_class) {
            case STUN_CLASS_RESP_SUCCESS:
            {
                SDebug << "AgentNo " << agentNo << " Received TURN " << (msg->msg_method == STUN_METHOD_ALLOCATE ? "Allocate" : "Refresh")
                        << " success response";

                if (msg->msg_method == STUN_METHOD_REFRESH) {
                    SDebug << "TURN refresh successful";
                    break;
                }

                SDebug << "TURN allocate successful";

                if (!msg->relayed.len) {
                    SError << "Expected relayed address in TURN Allocate response";
                    entry->state = AGENT_STUN_ENTRY_STATE_FAILED;
                    return -1;
                }

                if (entry->state != AGENT_STUN_ENTRY_STATE_SUCCEEDED_KEEPALIVE) {
                    entry->state = AGENT_STUN_ENTRY_STATE_SUCCEEDED;
                    entry->next_transmission = 0;
                }

                if (!m_selected_pair || !m_selected_pair->nominated) {
                    entry->state = AGENT_STUN_ENTRY_STATE_SUCCEEDED_KEEPALIVE;
                    agent_arm_keepalive(entry);
                }

                if (msg->mapped.len) {
                    SDebug << "AgentNo " << agentNo << " Response has mapped address";

                    // Fixed C structures printing via customized SInfo streams
                    SInfo << "Got STUN mapped address from TURN server";

                    Candidate reflex_cand;
                    reflex_cand.mType = Candidate::Type::ServerReflexive;
                    reflex_cand.resolved = msg->mapped;
                    if (agent_add_local_reflexive_candidate(&reflex_cand)) {
                        SWarn << "Failed to add local peer reflexive candidate from TURN mapped address";
                    }
                }

                entry->relayed = msg->relayed;
                if (agent_add_local_relayed_candidate(&msg->relayed)) {
                    SWarn << "Failed to add local relayed candidate from TURN relayed address";
                    return -1;
                }

                SInfo << "AgentNo " << agentNo << " Allocated TURN relayed address successfully";

#if 1 
                {

                    char ip[40];
                    uint16_t port;
                    IP::AddressToString((addr_record_t &) entry->relayed, ip, 40, port);
                    SDebug << "AgentNo " << agentNo << " Allocated TURN relayed address " << ip << ":" << port;

                }
#endif

                agent_update_gathering_done(); //  Arvind TBD 
                break;
            }
            case STUN_CLASS_RESP_ERROR:
            {
                if (msg->error_code == 401) {
                    SDebug << "Got TURN " << (msg->msg_method == STUN_METHOD_ALLOCATE ? "Allocate" : "Refresh")
                            << " Unauthorized response";
                    if (*entry->turn->credentials.realm != '\0') {
                        SError << "TURN authentication failed";
                        entry->state = AGENT_STUN_ENTRY_STATE_FAILED;
                        agent_update_gathering_done();
                        return -1;
                    }
                    if (*msg->credentials.realm == '\0' || *msg->credentials.nonce == '\0') {
                        SError << "Expected realm and nonce in TURN error response";
                        entry->state = AGENT_STUN_ENTRY_STATE_FAILED;
                        agent_update_gathering_done();
                        return -1;
                    }

                    stun_process_credentials(&msg->credentials, &entry->turn->credentials);
                    agent_arm_transmission(entry, 0);

                } else if (msg->error_code == 438) {
                    SDebug << "Got TURN " << (msg->msg_method == STUN_METHOD_ALLOCATE ? "Allocate" : "Refresh")
                            << " Stale Nonce response";
                    if (*msg->credentials.realm == '\0' || *msg->credentials.nonce == '\0') {
                        SError << "Expected realm and nonce in TURN error response";
                        entry->state = AGENT_STUN_ENTRY_STATE_FAILED;
                        agent_update_gathering_done();
                        return -1;
                    }

                    stun_process_credentials(&msg->credentials, &entry->turn->credentials);
                    agent_arm_transmission(entry, 0);

                } else if (msg->msg_method == STUN_METHOD_ALLOCATE && msg->error_code == 300) {
                    if (!msg->alternate_server.len ||
                            IP::addr_record_is_equal(&msg->alternate_server, &entry->record, true)) {
                        SError << "Expected alternate server in TURN Allocate 300 Try Alternate response";
                        entry->state = AGENT_STUN_ENTRY_STATE_FAILED;
                        agent_update_gathering_done();
                        return -1;
                    }
                    if (entry->turn_redirections >= 3) { // MAX_TURN_REDIRECTIONS baseline configuration fallback
                        SError << "Too many redirections for TURN Allocate";
                        entry->state = AGENT_STUN_ENTRY_STATE_FAILED;
                        agent_update_gathering_done();
                        return -1;
                    }

                    SInfo << "Trying alternate TURN server destination";

                    ++entry->turn_redirections;
                    entry->record = msg->alternate_server;
                    agent_arm_transmission(entry, 0);

                } else {
                    if (msg->error_code != STUN_ERROR_INTERNAL_VALIDATION_FAILED)
                        SWarn << "Got TURN " << (msg->msg_method == STUN_METHOD_ALLOCATE ? "Allocate" : "Refresh")
                        << " error response, code=" << (unsigned int) msg->error_code;

                    SInfo << "TURN allocation failed";
                    entry->state = AGENT_STUN_ENTRY_STATE_FAILED;
                    agent_update_gathering_done();
                }
                break;
            }
            default:
            {
                SWarn << "Got unexpected TURN " << (msg->msg_method == STUN_METHOD_ALLOCATE ? "Allocate" : "Refresh")
                        << " message, class=" << (unsigned int) msg->msg_class;
                return -1;
            }
        }
        return 0;
    }

    int Agent::agent_send_turn_allocate_request(agent_stun_entry_t *entry, stun_method_t method) {
        if (method != STUN_METHOD_ALLOCATE && method != STUN_METHOD_REFRESH)
            return -1;


        SDebug << "AgentNo " << agentNo << " Sending TURN " << (method == STUN_METHOD_ALLOCATE ? "Allocate" : "Refresh") << " request";

        if (entry->type != AGENT_STUN_ENTRY_TYPE_RELAY) {
            SError << "Attempted to send a TURN " << (method == STUN_METHOD_ALLOCATE ? "Allocate" : "Refresh")
                    << " request for a non-relay entry";
            return -1;
        }
        if (!entry->turn) {
            SError << "Missing TURN state on relay entry";
            return -1;
        }

        // Instantiate stun::MessageStun object locally
        stun::MessageStun msg(STUN_CLASS_REQUEST, method);
        msg.setTransactionID((uint8_t*) entry->transaction_id);

        SInfo << "AgentNo " << agentNo << " transaction id " << msg.printTransactionID();


        msg.lifetime = TURN_LIFETIME / 1000; // seconds

        // Include allocation attributes in Allocate request only
        if (method == STUN_METHOD_ALLOCATE) {
            msg.requested_transport = true;
        }

        const char *password = NULL;
        if (*entry->turn->credentials.nonce != '\0') {
            msg.credentials = entry->turn->credentials;
            password = entry->turn->password;

            SInfo << "AgentNo " << agentNo << " username " << msg.credentials.username;
        }

        //        if (password) {
        //            msg.has_integrity = true;
        //            msg.message_integrity_sz = 20;
        //        }
        //
        //        msg.has_fingerprint = true;
        // Serialize and write using C++ stun::Writer

        stun::Writer writer;
        if (writer.writeMessage(&msg, password) < 0) {
            SError << "STUN message write failed";
            return -1;
        }



#if PRINTDEBUG
        stun::MessageStun msgTmp;

        stun::Reader reader;

        int ret = reader.process((uint8_t*) writer.buffer.data(), writer.buffer.size(), &msgTmp);

        if (ret > 0 && password) {
            bool ret = reader.stun_check_integrity((uint8_t*) writer.buffer.data(), writer.buffer.size(), &msgTmp, password);
            if (!ret) {
                SWarn << "STUN integrity check failed, password";
            }
        }

        bool test = is_stun_datagram(writer.buffer.data(), writer.buffer.size());
        if (!test)
            SWarn << "Not stun packet";

        char ip[40];
        uint16_t port;
        IP::AddressToString(entry->record, ip, 40, port);
        SDebug << "Sending TURN allocation request for " << ip << ":" << port;

        int x = writer.buffer.size();

#endif



        if (socket->agent_direct_send((uint8_t*) writer.buffer.data(), writer.buffer.size(), entry->record) < 0) {
            SWarn << "STUN message send failed";
            return -1;
        }

        return 0;
    }

    int Agent::agent_process_turn_create_permission(stun::MessageStun *msg, agent_stun_entry_t *entry) {
        if (entry->type != AGENT_STUN_ENTRY_TYPE_RELAY) {
            SWarn << "AgentNo " << agentNo << " Received TURN CreatePermission message for a non-relay entry, ignoring";
            return -1;
        }
        if (!entry->turn) {
            SError << "Missing TURN state on relay entry";
            return -1;
        }

        switch (msg->msg_class) {
            case STUN_CLASS_RESP_SUCCESS:
            {
                SDebug << "AgentNo " << agentNo << " Received TURN CreatePermission success response";
                if (!turn_set_permission(&entry->turn->map, msg->transaction_id, NULL, 30000)) // 30 sec baseline timeout fallback
                    SWarn << "Transaction ID from TURN CreatePermission response does not match";
                break;
            }
            case STUN_CLASS_RESP_ERROR:
            {
                if (msg->error_code == 438) {
                    SDebug << "AgentNo " << agentNo << " Got TURN CreatePermission Stale Nonce response";
                    if (*msg->credentials.realm == '\0' || *msg->credentials.nonce == '\0') {
                        SError << "Expected realm and nonce in TURN error response";
                        return -1;
                    }

                    stun_process_credentials(&msg->credentials, &entry->turn->credentials);

                    // Resend
                    addr_record_t record;
                    if (turn_retrieve_transaction_id(&entry->turn->map, msg->transaction_id, &record))
                        agent_send_turn_create_permission_request(entry, &record, 0);
                } else if (msg->error_code != STUN_ERROR_INTERNAL_VALIDATION_FAILED) {
                    SWarn << "AgentNo " << agentNo << " Got TURN CreatePermission error response, code=" << (unsigned int) msg->error_code;
                }
                break;
            }
            default:
            {
                SWarn << "AgentNo " << agentNo << " Got unexpected TURN CreatePermission message, class=" << (unsigned int) msg->msg_class;
                return -1;
            }
        }
        return 0;
    }

    int Agent::agent_send_turn_create_permission_request(agent_stun_entry_t *entry, const addr_record_t *record, int ds) {
        if (true) {
            char record_str[256];
            // addr_record_to_string(record, record_str, 256);
            SDebug << "Sending TURN CreatePermission request";
        }

        if (entry->type != AGENT_STUN_ENTRY_TYPE_RELAY) {
            SError << "AgentNo " << agentNo << " Attempted to send a TURN CreatePermission request for a non-relay entry";
            return -1;
        }
        if (!entry->turn) {
            SError << "AgentNo " << agentNo << " Missing TURN state on relay entry";
            return -1;
        }
        const stun_credentials_t *credentials = &entry->turn->credentials;

        if (*credentials->realm == '\0' || *credentials->nonce == '\0') {
            SError << "AgentNo " << agentNo << " Missing realm and nonce to send TURN CreatePermission request";
            return -1;
        }

        // Instantiate stun::MessageStun object
        stun::MessageStun msg(STUN_CLASS_REQUEST, STUN_METHOD_CREATE_PERMISSION);


        if (!turn_set_random_permission_transaction_id(&entry->turn->map, record, msg.transaction_id))
            return -1;

        // msg.setTransactionID(transaction_id);

        // Set credentials and peer information
        msg.credentials = entry->turn->credentials;
        msg.peers_size = 1;
        msg.peers[0] = *record;

        //        const char *password = entry->turn->password;
        //        if (password && *password != '\0') {
        //            msg.has_integrity = true;
        //            msg.message_integrity_sz = 20;
        //            msg.has_fingerprint = true;
        //        }

        // Serialize using stun::Writer
        stun::Writer writer;
        if (writer.writeMessage(&msg, entry->turn->password) < 0) {
            SError << "AgentNo " << agentNo << " STUN message write failed";
            return -1;
        }

        if (socket->agent_direct_send((uint8_t*) writer.buffer.data(), writer.buffer.size(), entry->record) < 0) {
            SWarn << "AgentNo " << agentNo << " STUN message send failed";
            return -1;
        }

        return 0;
    }

#define BIND_LIFETIME 600000 // ms

    int Agent::agent_process_turn_channel_bind(stun::MessageStun *msg, agent_stun_entry_t *entry) {
        if (entry->type != AGENT_STUN_ENTRY_TYPE_RELAY) {
            SWarn << "AgentNo " << agentNo << " Received TURN ChannelBind message for a non-relay entry, ignoring";
            return -1;
        }
        if (!entry->turn) {
            SError << "Missing TURN state on relay entry";
            return -1;
        }

        switch (msg->msg_class) {
            case STUN_CLASS_RESP_SUCCESS:
            {
                SDebug << "AgentNo " << agentNo << " Received TURN ChannelBind success response";
                if (!turn_bind_current_channel(&entry->turn->map, msg->transaction_id, NULL,
                        BIND_LIFETIME / 2))
                    SWarn << "Transaction ID from TURN ChannelBind response does not match";
                break;
            }
            case STUN_CLASS_RESP_ERROR:
            {
                if (msg->error_code == 438) { // Stale Nonce
                    SDebug << "Got TURN ChannelBind Stale Nonce response";
                    if (*msg->credentials.realm == '\0' || *msg->credentials.nonce == '\0') {
                        SError << "Expected realm and nonce in TURN error response";
                        return -1;
                    }

                    stun_process_credentials(&msg->credentials, &entry->turn->credentials);

                    // Resend
                    addr_record_t record;
                    if (turn_retrieve_transaction_id(&entry->turn->map, msg->transaction_id, &record))
                        agent_send_turn_channel_bind_request(entry, &record, 0, NULL);

                } else if (msg->error_code != STUN_ERROR_INTERNAL_VALIDATION_FAILED) {
                    SWarn << "Got TURN ChannelBind error response, code=" << (unsigned int) msg->error_code;
                }
                break;
            }
            default:
            {
                SWarn << "Got STUN unexpected ChannelBind message, class=%u" << (unsigned int) msg->msg_class;
                return -1;
            }
        }
        return 0;
    }

    int Agent::agent_send_turn_channel_bind_request(agent_stun_entry_t *entry, const addr_record_t *record, int ds, uint16_t *out_channel) {
#if 1 
        {
            // char ip[40]; uint16_t port;
            //IP::AddressToString((addr_record_t &)*record, ip,40, port) ;
            SDebug << "Sending TURN ChannelBind request for " << record->dump();
        }
#endif

        if (entry->type != AGENT_STUN_ENTRY_TYPE_RELAY) {
            SError << "Attempted to send a TURN ChannelBind request for a non-relay entry";
            return -1;
        }
        if (!entry->turn) {
            SError << "Missing TURN state on relay entry";
            return -1;
        }
        const stun_credentials_t *credentials = &entry->turn->credentials;
        const char *password = entry->turn->password;

        if (*credentials->realm == '\0' || *credentials->nonce == '\0') {
            SError << "Missing realm and nonce to send TURN ChannelBind request";
            return -1;
        }

        uint16_t channel;
        if (!turn_get_channel(&entry->turn->map, record, &channel))
            if (!turn_bind_random_channel(&entry->turn->map, record, &channel, 0))
                return -1;

        // Instantiate stun::MessageStun object
        stun::MessageStun msg(STUN_CLASS_REQUEST, STUN_METHOD_CHANNEL_BIND);

        if (!turn_set_random_channel_transaction_id(&entry->turn->map, record, msg.transaction_id))
            return -1;

        // msg.setTransactionID(transaction_id);

        // Set credentials, channel, and peer information
        msg.credentials = entry->turn->credentials;
        msg.channel_number = channel;
        msg.peers_size = 1;
        msg.peers[0] = *record;

        if (out_channel)
            *out_channel = channel;

        //        if (password && *password != '\0') {
        //            msg.has_integrity = true;
        //            msg.message_integrity_sz = 20;
        //            msg.has_fingerprint = true;
        //        }

        // Serialize using stun::Writer
        stun::Writer writer;
        if (writer.writeMessage(&msg, password) < 0) {
            SError << "STUN message write failed";
            return -1;
        }

        if (socket->agent_direct_send((uint8_t*) writer.buffer.data(), writer.buffer.size(), entry->record) < 0) {
            SWarn << "STUN message send failed";
            return -1;
        }

        return 0;
    }

    int Agent::agent_process_turn_data(stun::MessageStun *msg, agent_stun_entry_t *entry, TransportTuple *tuple) {
        if (entry->type != AGENT_STUN_ENTRY_TYPE_RELAY) {
            SWarn << "Received TURN Data message for a non-relay entry, ignoring";
            return -1;
        }
        if (msg->msg_class != STUN_CLASS_INDICATION) {
            SWarn << "Received non-indication TURN Data message, ignoring";
            return -1;
        }

        SDebug << "Received TURN Data indication";
        if (msg->data_size == 0) {
            SWarn << "Missing data in TURN Data indication";
            return -1;
        }
        if (!msg->peers_size) {
            SWarn << "Missing peer address in TURN Data indication";
            return -1;
        }
        const addr_record_t *peer = msg->peers;
        return onMessage((unsigned char *) msg->data, msg->data_size, peer, &entry->relayed, tuple);
    }

    int Agent::agent_add_local_relayed_candidate(const addr_record_t *record) {
        if (localdesp.ice_find_candidate_from_addr(record, Candidate::Type::Relayed, "UDP")) {
            SDebug << "The relayed local candidate already exists";
            return 0;
        }
        Candidate candidate;
        candidate.mType = Candidate::Type::Relayed;
        candidate.resolved = *record;

        if (ice_create_local_candidate(1, localdesp.candidates_count, &candidate)) {
            SError << "Failed to create relayed candidate";
            return -1;
        }
        if (!ice_add_candidate(&candidate, &localdesp)) {
            SError << "Failed to add candidate to local description";
            return -1;
        }

        //char buffer[1500];
        // if (ice_generate_candidate_sdp(&candidate, buffer, 1500) < 0) {
        //     SError << "Failed to generate SDP for local candidate";
        //     return -1;
        // }
        SDebug << "Gathered relayed candidate";

        // Relayed candidates must be differenciated, so match them with already known remote candidates
        Candidate *local = localdesp.candidates + localdesp.candidates_count - 1;
        for (int i = 0; i < remotedesp.candidates_count; ++i) {
            Candidate *remote = remotedesp.candidates + i;
            if (local->resolved.addr.ss_family == remote->resolved.addr.ss_family)
                agent_add_candidate_pair(local, remote);
        }

        if (iceList)
            iceList->onCandidateCallback(local);

        return 0;
    }

    int Agent::agent_process_channel_data(agent_stun_entry_t *entry, char *buf, size_t len, TransportTuple *tuple) {
        if (len < sizeof (struct channel_data_header)) {
            LWarn("ChannelData is too short");
            return -1;
        }

        const struct channel_data_header *header = (const struct channel_data_header *) buf;
        buf += sizeof (struct channel_data_header);
        len -= sizeof (struct channel_data_header);
        uint16_t channel = ntohs(header->channel_number);
        uint16_t length = ntohs(header->length);
        SDebug << "Received ChannelData, channel=" << channel << " length= " << length;
        if (length > len) {
            LWarn("ChannelData has invalid length");
            return -1;
        }

        addr_record_t src;
        if (!turn_find_channel(&entry->turn->map, channel, &src)) {
            LWarn("Channel not found");
            return -1;
        }

        return onMessage((unsigned char *) buf, length, &src, &entry->relayed, tuple);
    }

    int Agent::agent_resolve_TurnServers(addrinfo* start, IceServer_conf *icesv) // resolve turn server
    {


        addrinfo* res = start;
        int i = 0;
        for (; res != NULL; res = res->ai_next) {

            STrace << "AgentNo " << agentNo << " Registering TURN server request  " << m_entriesStun_count;

            agent_stun_entry_t *entry = m_entriesStun + m_entriesStun_count;
            entry->type = AGENT_STUN_ENTRY_TYPE_RELAY;
            entry->state = AGENT_STUN_ENTRY_STATE_PENDING;
            entry->pair = NULL;

            entry->turn_redirections = 0;
            entry->turn = (agent_turn_state_t *) calloc(1, sizeof (agent_turn_state_t));
            IP::CopyAddress(res->ai_addr, entry->record);


            if (!entry->turn) {
                STrace << "Memory allocation for TURN state failed";
                break;
            }
            if (turn_init_map(&entry->turn->map, ICE_MAX_CANDIDATES_COUNT) < 0) {
                free(entry->turn);
                break;
            }

            snprintf(entry->turn->credentials.username, STUN_MAX_USERNAME_LEN, "%s", icesv->username.c_str());
            entry->turn->password = icesv->password.c_str();

            random_bytes(entry->transaction_id, STUN_TRANSACTION_ID_SIZE);
            entry->transaction_id_expired = false;
            ++m_entriesStun_count;


            //char ip[40];  uint16_t port;
            // IP::AddressToString(entry->record, ip, port) ;
            //SDebug << "AgentNo " << agentNo << " add " << ip << ":" <<port;

            agent_arm_transmission(entry, STUN_PACING_TIME * i++);


            STrace << "AgentNo " << agentNo << " timer Resolved turn severs" << entry->dump();
            //start_timer(200);

            break; // Arvind remote it later
        }

        if (i)
            start_timer(0); // m_next_timestamp = 0; onTimer();  // Arvind Ravind TBD



        return 0;
    }

    int Agent::agent_relay_send(agent_stun_entry_t *entry, const addr_record_t *dst, const char *data, size_t size, int ds) {
        if (!entry->turn) {
            SWarn << "Missing TURN state on relay entry";
            return -1;
        }

        SDebug << "Sending datagram via TURN Send Indication, size=" << size;

        // Send CreatePermission if necessary
        if (!turn_has_permission(&entry->turn->map, dst))
            if (agent_send_turn_create_permission_request(entry, dst, ds))
                return -1;

        // Send the data in a TURN Send indication using stun::MessageStun
        stun::MessageStun msg(STUN_CLASS_INDICATION, STUN_METHOD_SEND);
        msg.setRandomTransactionID();

        msg.peers_size = 1;
        msg.peers[0] = *dst;
        msg.data = data;
        msg.data_size = size;

        // Serialize using stun::Writer
        stun::Writer writer;
        if (writer.writeMessage(&msg, nullptr) < 0) {
            SError << "STUN message write failed";
            return -1;
        }

        if (socket->agent_direct_send((uint8_t*) writer.buffer.data(), writer.buffer.size(), entry->record) < 0) {
            SWarn << "STUN message send failed";
            return -1;
        }

        return 0;
    }
#define BUFFER_SIZE 4096

    int Agent::agent_channel_send(agent_stun_entry_t *entry, const addr_record_t *record, const char *data, size_t size, int ds) {
        if (!entry->turn) {
            SWarn << "Missing TURN state on relay entry";
            return -1;
        }

        // Send ChannelBind if necessary
        uint16_t channel;
        if (!turn_get_bound_channel(&entry->turn->map, record, &channel))
            if (agent_send_turn_channel_bind_request(entry, record, ds, &channel) < 0)
                return -1;

        SDebug << "Sending datagram via TURN ChannelData, channel=0x" << std::hex << channel << std::dec << ", size=" << size;

        // Send the data wrapped as ChannelData
        char buffer[BUFFER_SIZE];
        int len = turn_wrap_channel_data(buffer, BUFFER_SIZE, data, size, channel);
        if (len <= 0) {
            SError << "TURN ChannelData wrapping failed";
            return -1;
        }

        if (socket->agent_direct_send((uint8_t*) buffer, len, entry->record) < 0) {
            SWarn << "TURN ChannelData send failed";
            return -1;
        }

        return 0;
    }

#endif// TURN 


#endif

} /* namespace stun */
