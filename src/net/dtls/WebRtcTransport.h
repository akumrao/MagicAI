#ifndef WEBRTC_TRANSPORT_HPP
#define WEBRTC_TRANSPORT_HPP

#include "DtlsTransport.h"
#include "TransportTuple.h"
//#include "SrtpSession.h"
//#include "RTC/StunPacket.h"
#include "net/netInterface.h"
#include "net/TcpConnection.h"
#include "net/TcpServer.h"

#if SRTP
#include "RTC/SrtpSession.h"
#endif

#include "Transport.h"
#include "TransportTuple.h"
#include "net/UdpSocket.h"
#include <vector>
#include "IceServer.h"

#include <Reader.h>
#include <Writer.h>
#include <mutex>


using namespace stun;

using namespace base::net;

namespace stun {
    class Agent;
}

namespace rtc {

    class WebRtcTransport : public rtc::Transport,
    public base::net::UdpServer::Listener,
    // public rtc::TcpServer::Listener,
    // public rtc::TcpConnection::Listener,
    public base::net::Listener,
    public rtc::DtlsTransport::Listener {
    private:

        struct ListenIp {
            std::string ip;
            std::string announcedIp;
            int port;

        };

        std::string IP;
        int port;
        Agent *agent;
    public:
        UdpServer *m_udpServer{nullptr};

        TcpServer *m_tcpServer{nullptr};
    public:
        /*with stun*/
        WebRtcTransport(const std::string& id, int agentNo, const Configuration &config, rtc::Transport::Listener* listener, std::string IP, int port, Agent *agent);
        /*with static*/
        WebRtcTransport(const std::string& id, int agentNo, const Configuration &config, rtc::Transport::Listener* listener, int localPort, int remotePort, std::string localip, std::string remoteip);

        ~WebRtcTransport() override;

        void SendSctpData(const uint8_t* data, size_t len);

    public:
        void HandleRequest(bool server, CertificateFingerprint &dtlsRemoteFingerprint);
        void InitDtls(bool server, std::string announcedIp, addr_record_t &remotemapped, TransportTuple *tuple, CertificateFingerprint dtlsRemoteFingerprint);
        bool IsConnected() const;
    private:
       
        void MayRunDtlsTransport();

        void OnPacketReceived(base::net::TransportTuple* tuple, addr_record_t &remotesrc, const uint8_t * data, size_t len);
        void OnStunDataReceived(base::net::TransportTuple* tuple, const char* data, size_t len);
        //void OnDtlsDataReceived(const base::net::TransportTuple* tuple, const char* data, size_t len);

        std::queue<std::vector<unsigned char>> binaryPacketQueue;


        /* Pure virtual methods inherited from rtc::UdpSocket::Listener. */
    public:
        void OnUdpSocketPacketReceived(
          base::net::UdpServer* socket, const char* data, size_t len, struct sockaddr* remoteAddr) override;

        /* Pure virtual methods inherited from rtc::TcpServer::Listener. */
    public:
        void OnDtlsDataReceived(const base::net::TransportTuple *tuple, const uint8_t *data, size_t len);
        //void OnRtcTcpConnectionClosed(rtc::TcpServer* tcpServer, rtc::TcpConnection* connection) override;
        void on_close(base::net::Listener* conn);
        /* Pure virtual methods inherited from rtc::TcpConnection::Listener. */
    public:
        //		void OnTcpConnectionPacketReceived(
        //		  rtc::TcpConnection* connection, const uint8_t* data, size_t len) override;  //
        void on_read(base::net::Listener* conn, const char* data, size_t len);
        void on_connect(base::net::Listener* conn);

        /* Pure virtual methods inherited from rtc::IceServer::Listener. */
    public:


        /* Pure virtual methods inherited from rtc::DtlsTransport::Listener. */
    public:
        void OnDtlsTransportConnecting(const rtc::DtlsTransport* dtlsTransport) override;
        void OnDtlsTransportConnected(const rtc::DtlsTransport* /*dtlsTransport*/, rtc::DtlsTransport::Profile srtpProfile, uint8_t* srtpLocalKey, size_t srtpLocalKeyLen, uint8_t* srtpRemoteKey, size_t srtpRemoteKeyLen) override;

        void OnDtlsTransportFailed(const rtc::DtlsTransport* dtlsTransport) override;
        void OnDtlsTransportClosed(const rtc::DtlsTransport* dtlsTransport) override;
        void OnDtlsTransportSendData(
        const rtc::DtlsTransport* dtlsTransport, const uint8_t* data, size_t len) override;
        void OnDtlsTransportApplicationDataReceived(
        const rtc::DtlsTransport* dtlsTransport, const uint8_t* data, size_t len) override;
        int agent_direct_send(uint8_t* data, uint32_t nbytes, addr_record_t record);
        int agent_direct_send_tcp(const uint8_t* data, size_t size, addr_record_t record);

    private:
        // Allocated by this.

        rtc::IceServer* iceServer{ nullptr};
        //  TransportTuple* tuple{ nullptr };
        // Map of UdpSocket/TcpServer and local announced IP (if any).
        std::unordered_map<base::net::UdpServer*, std::string> udpSockets;
        std::unordered_map<base::net::TcpServer*, std::string> tcpServers;
        rtc::DtlsTransport* dtlsTransport{ nullptr};

        // Others.
        bool connectCalled{ false}; // Whether connect() was succesfully called.

        rtc::DtlsTransport::Role dtlsRole{ rtc::DtlsTransport::Role::AUTO};

    public:

        void SendRtpPacket(rtc::RtpPacket* packet, rtc::Transport::onSendCallback cb = nullptr) override;
        void SendRtcpPacket(rtc::RTCP::Packet* packet) override;
        void SendRtcpCompoundPacket(rtc::RTCP::CompoundPacket* packet) override;
        //		void SendSctpData(const uint8_t* data, size_t len) override;
        //		void OnPacketReceived(rtc::TransportTuple* tuple, const uint8_t* data, size_t len);
        //		void OnStunDataReceived(rtc::TransportTuple* tuple, const uint8_t* data, size_t len);
        //		void OnDtlsDataReceived(const rtc::TransportTuple* tuple, const uint8_t* data, size_t len);
        void OnRtpDataReceived(TransportTuple* tuple, const uint8_t* data, size_t len);
        void OnRtcpDataReceived(TransportTuple* tuple, const uint8_t* data, size_t len);

        rtc::SrtpSession* srtpRecvSession{ nullptr};
        rtc::SrtpSession* srtpSendSession{ nullptr};

        /*          
                
                  void SendRtpPacket(rtc::RtpPacket* packet, Track::onSendCallback cb);
                  void SendRtcpPacket(rtc::RTCP::Packet* packet);
                  void SendRtcpCompoundPacket(rtc::RTCP::CompoundPacket* packet);
    
         */
        //    Listener* iceListener{ nullptr };
        std::mutex mutex;
    };
} // namespace rtc

#endif
