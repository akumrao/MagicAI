#include "peerconnection.h"
#include "base/logger.h"

#include "net/certificate.h"

#include "icetransport.hpp"
//#include "internals.hpp"
//#include "peerconnection_imp.hpp"
#include "sctptransport.hpp"
//#include "threadpool.hpp"

//#include "datachannel.h"

//#include "rtp/rtcpheader.hpp"  // or whatever path contains your RTCP structures

#include "rtp.hpp"

#if RTC_MEDIA
//#include "impl/dtlssrtptransport.hpp"
#include "track.hpp"
#endif

#include <iomanip>
#include <set>
#include <thread>


using namespace base;

using namespace std::placeholders;

namespace rtc {

//PeerConnection::PeerConnection() : PeerConnection(Configuration()) {}

PeerConnection::PeerConnection( Configuration &config1): config(config1)
{
       
    STrace << "Creating PeerConnection";
       if(!config.gconfig->mCertificate)
	if (config.gconfig->certificatePemFile.size() && config.gconfig->keyPemFile.size()) {
           config.gconfig->mCertificate =  
		    config.gconfig->certificatePemFile.find(PemBeginCertificateTag) != string::npos
		        ? Certificate::FromString(config.gconfig->certificatePemFile, config.gconfig->keyPemFile)
		        : Certificate::FromFile(config.gconfig->certificatePemFile, config.gconfig->keyPemFile,
		                                config.gconfig->keyPemPass);
	} else if (!config.gconfig->certificatePemFile.size() && !config.gconfig->keyPemFile.size()) {
		config.gconfig->mCertificate = make_certificate(config.certificateType);
	} else {
		throw std::invalid_argument(
		    "Either none or both certificate and key PEM files must be specified");
	}

	if (config.portRangeEnd && config.portRangeBegin > config.portRangeEnd)
		throw std::invalid_argument("Invalid port range");

	if (config.mtu)
        {
		if (config.mtu < 576) // Min MTU for IPv4
			throw std::invalid_argument("Invalid MTU value");

		if (config.mtu > 1500) { // Standard Ethernet
			SWarn << "MTU set to " << config.mtu;
		} else {
			STrace << "MTU set to " << config.mtu;
		}
	}
}

#if RTC_MEDIA

void PeerConnection::iterateRemoteTracks(std::function<void(shared_ptr<Track> track)> func) {
	auto remote = remoteDescription();
	if(!remote)
		return;

	std::vector<shared_ptr<Track>> locked;
	{
//		std::shared_lock lock(mTracksMutex); // read-only
		locked.reserve(remote->mediaCount());
		for(int i = 0; i < remote->mediaCount(); ++i) {
			if (std::holds_alternative<Description::Media *>(remote->media(i))) {
				auto remoteMedia = std::get<Description::Media *>(remote->media(i));
				if (!remoteMedia->isRemoved())
					if (auto it = mTracks.find(remoteMedia->mid()); it != mTracks.end())
                                        {
                                            SInfo << it->first << " mid " <<  remoteMedia->mid();
                                            
					    if (auto track = it->second.lock())
						locked.push_back(std::move(track));
                                        }
			}
		}
	}

	for (auto &track : locked) {
		try {
			func(std::move(track));
		} catch (const std::exception &e) {
			SWarn << e.what();
		}
	}
}


void PeerConnection::openTracks() {
  

#if RTC_ENABLE_MEDIA

        auto transport = std::atomic_load(&mIceTransport);
       	if (!transport)
		return;
       
               
 	WebRtcTransport* webRTCsocketTransport =  transport->agent.socket;

         if (!webRTCsocketTransport || !webRTCsocketTransport->IsConnected() ) {
             SWarn << "DTLS not connected yet";

            return;
        }
        
	iterateRemoteTracks([&](shared_ptr<Track> track) {
		if(!track->isOpen()) {
			if (webRTCsocketTransport) {
				//track->open(websocketTransport); 
                            
                                SInfo << "AgentNo " <<  webRTCsocketTransport->agentNo  <<" openTracks  track->open";
                            
                                track->open(webRTCsocketTransport);
			} else {
				// A track was added during a latter renegotiation, whereas SRTP transport was
				// not initialized. This is an optimization to use the library with data
				// channels only. Set forceMediaTransport to true to initialize the transport
				// before dynamically adding tracks.
				auto errorMsg = "The connection has no webrtc transport yet";
				SError << errorMsg;
				track->triggerError(errorMsg);
			}
		}
	});
#endif
}



void PeerConnection::iterateTracks(std::function<void(shared_ptr<Track> track)> func) {
	std::vector<shared_ptr<Track>> locked;
	{
//		std::shared_lock lock(mTracksMutex); // read-only
		locked.reserve(mTrackLines.size());
		for (auto it = mTrackLines.begin(); it != mTrackLines.end(); ++it) {
			auto track = it->lock();
			if (track && !track->isClosed())
                        {
                              //PLOG_INFO << it->first << " mid " <<  remoteMedia->mid();
                              
				locked.push_back(std::move(track));
                        }
		}
	}

	for (auto &track : locked) {
		try {
			func(std::move(track));
		} catch (const std::exception &e) {
			SWarn << e.what();
		}
	}
}


void PeerConnection::closeTracks() {
//	std::shared_lock lock(mTracksMutex); // read-only
	iterateTracks([&](shared_ptr<Track> track) { track->close(); });
}


void PeerConnection::triggerTrack(weak_ptr<Track> weakTrack) {
	auto track = weakTrack.lock();
	if (track) {
		track->resetOpenCallback(); // might be set internally
		mPendingTracks.push(std::move(track));
	}
	triggerPendingTracks();
}

void PeerConnection::triggerPendingTracks() {
	if (!trackCallback)
		return;
std::vector<shared_ptr<Track>> tracksToTrigger;
	while (auto next = mPendingTracks.pop()) {
		tracksToTrigger.push_back(std::move(*next));
	}

	// Push copies back so mPendingTracks keeps the shared_ptr alive (use_count >= 1)
	for (const auto &track : tracksToTrigger) {
		mPendingTracks.push(track);
	}

	// Invoke callbacks safely outside the queue
	for (auto &track : tracksToTrigger) {
		try {
			trackCallback(track);
		} catch (const std::exception &e) {
			SWarn << "Uncaught exception in track callback: " << e.what();
		}
	}
}

#endif

PeerConnection::~PeerConnection() {
	SInfo << "~PeerConnection()";
	close();
	//delete mCertificate;
}

void PeerConnection::close() {
	SInfo << "Closing PeerConnection";

	mNegotiationNeeded = false;
        
        auto ice = std::atomic_exchange(&mIceTransport, decltype(mIceTransport)(nullptr));

	// Close data channels asynchronously
	//mProcessor->enqueue(&PeerConnection::closeDataChannels, this);

	//closeTransports();
}


bool PeerConnection::negotiationNeeded() const {
	auto description = localDescription();

	{
		std::shared_lock lock(mDataChannelsMutex);
		if (!mDataChannels.empty() || !mUnassignedDataChannels.empty())
			if(!description || !description->hasApplication())
				return true;
	}

	{
		std::shared_lock lock(mTracksMutex);
		for(const auto &[mid, weakTrack] : mTracks)
			if (auto track = weakTrack.lock())
				if (!description || !description->hasMid(track->mid()))
					return true;
	}

	return false;
}

optional<Description> PeerConnection::localDescription() const {
	std::lock_guard<std::recursive_mutex> lock(mLocalDescriptionMutex);
	return mLocalDescription;
}

optional<Description> PeerConnection::remoteDescription() const {
	std::lock_guard<std::recursive_mutex> lock(mRemoteDescriptionMutex);
	return mRemoteDescription;
}

#if DATACHANNEL

size_t PeerConnection::remoteMaxMessageSize() const { 

const size_t localMax = config.maxMessageSize;

size_t remoteMax = DEFAULT_REMOTE_MAX_MESSAGE_SIZE;
	std::lock_guard lock(mRemoteDescriptionMutex);
	//if (mRemoteDescription)
		if (auto *application = mRemoteDescription->application())
			if (auto max = application->maxMessageSize()) {
				// RFC 8841: If the SDP "max-message-size" attribute contains a maximum message
				// size value of zero, it indicates that the SCTP endpoint will handle messages
				// of any size, subject to memory capacity, etc.
				remoteMax = max > 0 ? max : std::numeric_limits<size_t>::max();
			}

	return std::min(remoteMax, localMax);

}

#endif

//bool PeerConnection::hasMedia() const {
//	auto local = localDescription();
//	return local && local->hasAudioOrVideo();
//}



//void PeerConnection::processLocalDescription(Description *description) {
//    
//    	const uint16_t localSctpPort = 5000;
//        //const size_t DEFAULT_LOCAL_MAX_MESSAGE_SIZE = 256 * 1024;
//	const size_t localMaxMessageSize = config.maxMessageSize;//(DEFAULT_LOCAL_MAX_MESSAGE_SIZE);
//        
//        
//        description->clearMedia();
//        
//	uint16_t remoteSctpPort;
////	if (auto remote = remoteDescription())
////		remoteSctpPort = remote->sctpPort();
//
////	//std::lock_guard lock(mLocalDescriptionMutex);
////	mLocalDescription.emplace(std::move(description));
//        
//        
//        	// Add application for data channels
//        if (!description->hasApplication())
//        {
//                    //std::shared_lock<std::mutex> lock(mDataChannelsMutex);
//                    if (!mDataChannels.size() || !mUnassignedDataChannels.size()) {
//                            // Prevents mid collision with remote or local tracks
//                            unsigned int m = 0;
//                            while (description->hasMid(std::to_string(m)))
//                                    ++m;
//
//                            Description::Application app(std::to_string(m));
//                            app.setSctpPort(localSctpPort);
//                            app.setMaxMessageSize(localMaxMessageSize);
//
//                            SDebug << "Adding application to local description, mid=\"" << app.mid()      << "\"";
//
//                            description->addMedia(std::move(app));
//                    }
//        }
//
//        // There might be no media at this point, for instance if the user deleted tracks
//        if (description->mediaCount() == 0)
//                throw std::runtime_error("No DataChannel or Track to negotiate");
//
//
//	// Set local fingerprint (wait for certificate if necessary)
//	description->setFingerprint(mCertificate->fingerprint());
//        
//       
//        //std::cout << "Issuing local description: " << description->generateSdp("\r\n") << std::endl << std::flush;
//        
//
//	STrace << "Issuing local description: " << description->generateSdp("\r\n");
//
//
//	//updateTrackSsrcCache(description); TBD
//
////	{
////		// Set as local description
////		std::lock_guard<std::recursive_mutex> lock(mLocalDescriptionMutex);
////
////		std::vector<Candidate> existingCandidates;
////		if (mLocalDescription.desc.candidates.size()) {
////			existingCandidates = mLocalDescription.extractCandidates();
////			//mCurrentLocalDescription.emplace(std::move(*mLocalDescription));
////		}
////
////		//mLocalDescription.emplace(description);
////		mLocalDescription.addCandidates(std::move(existingCandidates));
////	}
//
////	mProcessor.enqueue(&PeerConnection::trigger<Description>, shared_from_this(),
////	                   &localDescriptionCallback, std::move(description));
//
////	// Reciprocated tracks might need to be open
////	if (auto dtlsTransport = std::atomic_load(&mDtlsTransport);
////	    dtlsTransport && dtlsTransport->state() == Transport::State::Connected)
////		mProcessor.enqueue(&PeerConnection::openTracks, shared_from_this());
//                     
//         //   description->setFingerprint(mCertificate.get()->fingerprint());
//        
//        
//        
//
//	mLocalDescriptionCallback(*description);
//}



void PeerConnection::populateLocalDescription(Description &description) const {
	const uint16_t localSctpPort = DEFAULT_SCTP_PORT;
	const size_t localMaxMessageSize =
	    config.maxMessageSize ? config.maxMessageSize : DEFAULT_LOCAL_MAX_MESSAGE_SIZE;

	description.clearMedia();

	if (auto remote = remoteDescription()) {
		for (int i = 0; i < remote->mediaCount(); ++i) {
			std::visit(
			    rtc::overloaded{
			        [&](Description::Application *remoteApp) {
				        std::shared_lock lock(mDataChannelsMutex);
				        if (!mDataChannels.empty() || !mUnassignedDataChannels.empty()) {
					        Description::Application app(remoteApp->mid());
					        app.setSctpPort(localSctpPort);
					        app.setMaxMessageSize(localMaxMessageSize);
					        description.addMedia(std::move(app));
				        } else {
							auto reciprocated = remoteApp->reciprocate();
							reciprocated.hintSctpPort(localSctpPort);
							reciprocated.setMaxMessageSize(localMaxMessageSize);
							description.addMedia(std::move(reciprocated));
						}
			        },
			        [&](Description::Media *remoteMedia) {
				        std::shared_lock lock(mTracksMutex);
				        auto it = mTracks.find(remoteMedia->mid());
					    auto track = it != mTracks.end() ? it->second.lock() : nullptr;
						if(track) {
							auto media = track->description();
						    description.addMedia(std::move(media));
					    } else {
							auto reciprocated = remoteMedia->reciprocate();
							reciprocated.markRemoved();
						    description.addMedia(std::move(reciprocated));
					    }
			        },
			    },
			    remote->media(i));
		}
	}

	if (description.type() == Description::Type::Offer) {
		std::shared_lock lock(mTracksMutex);
		for (auto it = mTrackLines.begin(); it != mTrackLines.end(); ++it) {
			if (auto track = it->lock()) {
				if (description.hasMid(track->mid()))
					continue;

				auto media = track->description();
				description.addMedia(std::move(media));
			}
		}

		if (!description.hasApplication()) {
			std::shared_lock lock(mDataChannelsMutex);
			if (!mDataChannels.empty() || !mUnassignedDataChannels.empty()) {
				unsigned int m = 0;
				while (description.hasMid(std::to_string(m)))
					++m;

				Description::Application app(std::to_string(m));
				app.setSctpPort(localSctpPort);
				app.setMaxMessageSize(localMaxMessageSize);
				description.addMedia(std::move(app));
			}
		}
	}

	//  description.setFingerprint(mCertificate.get()->fingerprint()); TBD Arvind 
}

void PeerConnection::processLocalDescription(Description &description) {
    
        SInfo << "processLocalDescription";
        
	const uint16_t localSctpPort = DEFAULT_SCTP_PORT;
	const size_t localMaxMessageSize =0;
	    //config.maxMessageSize.value_or(DEFAULT_LOCAL_MAX_MESSAGE_SIZE);

	// Clean up the application entry the ICE transport might have added already (libnice)
	description.clearMedia();

	if (auto remote = remoteDescription()) {
		for (int i = 0; i < remote->mediaCount(); ++i) {
			std::visit(
			    rtc::overloaded{
			        [&](Description::Application *remoteApp) {
				        std::shared_lock lock(mDataChannelsMutex);
				        if (!mDataChannels.empty() || !mUnassignedDataChannels.empty()) {
					        Description::Application app(remoteApp->mid());
					        app.setSctpPort(localSctpPort);
					        app.setMaxMessageSize(localMaxMessageSize);
					        description.addMedia(std::move(app));
				        } else {
							auto reciprocated = remoteApp->reciprocate();
							reciprocated.hintSctpPort(localSctpPort);
							reciprocated.setMaxMessageSize(localMaxMessageSize);
							description.addMedia(std::move(reciprocated));
						}
			        },
			        [&](Description::Media *remoteMedia) {
				        std::shared_lock lock(mTracksMutex);
				        auto it = mTracks.find(remoteMedia->mid());
					    auto track = it != mTracks.end() ? it->second.lock() : nullptr;
						if(track) {
							auto media = track->description();
						    description.addMedia(std::move(media));
					    } else {
							auto reciprocated = remoteMedia->reciprocate();
							reciprocated.markRemoved();
						    description.addMedia(std::move(reciprocated));
					    }
			        },
			    },
			    remote->media(i));
		}
	}

	if (description.type() == Description::Type::Offer) {
		// This is an offer, add locally created data channels and tracks
		// Add media for local tracks
#if RTC_MEDIA
//		std::shared_lock lock(mTracksMutex);
		for (auto it = mTrackLines.begin(); it != mTrackLines.end(); ++it) {
			if (auto track = it->lock()) {
				if (description.hasMid(track->mid()))
					continue;

				auto media = track->description();

				SDebug << "Adding media to local description, mid=\"" << media.mid()
				           << "\", removed=" << std::boolalpha << media.isRemoved();

				description.addMedia(std::move(media));
			}
		}
#endif

		// Add application for data channels
		if (!description.hasApplication()) {
			std::shared_lock lock(mDataChannelsMutex);
			if (!mDataChannels.empty() || !mUnassignedDataChannels.empty()) {
				// Prevents mid collision with remote or local tracks
				unsigned int m = 0;
				while (description.hasMid(std::to_string(m)))
					++m;

				Description::Application app(std::to_string(m));
				app.setSctpPort(localSctpPort);
				app.setMaxMessageSize(localMaxMessageSize);

				SDebug << "Adding application to local description, mid=\"" << app.mid()
				           << "\"";

				description.addMedia(std::move(app));
			}
		}

		// There might be no media at this point, for instance if the user deleted tracks
		if (description.mediaCount() == 0)
			throw std::runtime_error("No DataChannel or Track to negotiate");
	}

	// Set local fingerprint (wait for certificate if necessary)
	description.setFingerprint(config.gconfig->mCertificate->fingerprint());

	STrace << "Issuing local description: " << description;

	if (description.mediaCount() == 0)
		throw std::logic_error("Local description has no media line");

	//updateTrackSsrcCache(description);

	{
		// Set as local description
		std::lock_guard lock(mLocalDescriptionMutex);

		std::vector<Candidate> existingCandidates;
		if (mLocalDescription) {
			existingCandidates = mLocalDescription->extractCandidates();
			//mCurrentLocalDescription.emplace(std::move(*mLocalDescription));
		}

		mLocalDescription.emplace(description);
		mLocalDescription->addCandidates(std::move(existingCandidates));
	}

//	mProcessor.enqueue(&PeerConnection::trigger<Description>, shared_from_this(),
//	                   &localDescriptionCallback, std::move(description));
        
        //localDescriptionCallback(description);
        mLocalDescriptionCallback(description);
        #if RTC_MEDIA
        openTracks();
        #endif

	// Reciprocated tracks might need to be open
//	if (auto dtlsTransport = std::atomic_load(&mDtlsTransport);
//	    dtlsTransport && dtlsTransport->state() == Transport::State::Connected)
//		mProcessor.enqueue(&PeerConnection::openTracks, shared_from_this());
}




string PeerConnection::localBundleMid() {
	//std::lock_guard lock(mLocalDescriptionMutex);
	return  mLocalDescription->bundleMid();
}


void PeerConnection::setLocalDescription(Description::Type type) {
	

        std::unique_lock signalingLock(signalingMutex); 
                
	SignalingState signalingState = mSignalingState.load();
	if (type == Description::Type::Rollback) {
		if (signalingState == SignalingState::HaveLocalOffer ||
		    signalingState == SignalingState::HaveLocalPranswer) {
			SDebug << "Rolling back pending local description";

			std::unique_lock< std::recursive_mutex> lock(mLocalDescriptionMutex);
//			if (mCurrentLocalDescription) {
//				std::vector<Candidate> existingCandidates;
//				if (mLocalDescription)
//					existingCandidates = mLocalDescription->extractCandidates();
//
//				mLocalDescription.emplace(std::move(*mCurrentLocalDescription));
//				mLocalDescription->addCandidates(std::move(existingCandidates));
//				mCurrentLocalDescription.reset();
//			}
			lock.unlock();

//			changeSignalingState(SignalingState::Stable);
		}
		return;
	}

	// Guess the description type if unspecified
	if (type == Description::Type::Unspec) {
		if (mSignalingState == SignalingState::HaveRemoteOffer)
			type = Description::Type::Answer;
		else
			type = Description::Type::Offer;
	}

//	// Only a local offer resets the negotiation needed flag
//	if (type == Description::Type::Offer && !mNegotiationNeeded.exchange(false)) {
//		SDebug << "No negotiation needed";
//		return;
//	}

	// Get the new signaling state
	SignalingState newSignalingState;
	switch (signalingState) {
	case SignalingState::Stable:
		if (type != Description::Type::Offer) {
			std::ostringstream oss;
			oss << "Unexpected local desciption type " << type << " in signaling state "
			    << signalingState;
			throw std::logic_error(oss.str());
		}
		newSignalingState = SignalingState::HaveLocalOffer;
		break;

	case SignalingState::HaveRemoteOffer:
	case SignalingState::HaveLocalPranswer:
		if (type != Description::Type::Answer && type != Description::Type::Pranswer) {
			std::ostringstream oss;
			oss << "Unexpected local description type " << type
			    << " description in signaling state " << signalingState;
			throw std::logic_error(oss.str());
		}
		newSignalingState = SignalingState::Stable;
		break;

	default: {
		std::ostringstream oss;
		oss << "Unexpected local description in signaling state " << signalingState << ", ignoring";
		SWarn << oss.str();
		return;
	}
	}

        
    mIceTransport = initIceTransport();


   char sdp[4096];
   if (mIceTransport->agent.get_local_description(sdp, 4096) < 0)
		    throw std::runtime_error("Failed to generate local SDP");

			// RFC 5763: The endpoint that is the offerer MUST use the setup
			// attribute value of setup:actpass. See
			// https://www.rfc-editor.org/rfc/rfc5763.html#section-5
	Description local(string(sdp), type,
							type == Description::Type::Offer
								? Description::Role::ActPass
                                              : mIceTransport->mRole);
	local.addIceOption("trickle");

		
    //mIceTransport->getLocalDescription(type, local);
        
	processLocalDescription(local);

	changeSignalingState(newSignalingState);

    if (mGatheringState == GatheringState::New) 
    {
		mIceTransport->gatherLocalCandidates(localBundleMid());
    }
        
     STrace << "AgentNo " << mIceTransport->agent.agentNo << " SetLocalDescription, type=" << Description::typeToString(type);
}


bool PeerConnection::changeSignalingState(SignalingState newState) {
	if (mSignalingState.exchange(newState) == newState)
		return false;

	std::ostringstream s;
	s << newState;
 	SInfo << "Changed signaling state to " << s.str();
	//mProcessor.enqueue(&PeerConnection::trigger<SignalingState>, shared_from_this(),
	//				   &signalingStateChangeCallback, newState);

	return true;
}

void PeerConnection::setRemoteDescription(Description &description) {
    
          std::unique_lock signalingLock(signalingMutex);
        
       validateRemoteDescription(description);

	// Get the new signaling state
	SignalingState signalingState = mSignalingState.load();
	SignalingState newSignalingState;
	switch (signalingState) {
	case SignalingState::Stable:
		description.hintType(Description::Type::Offer);
		if (description.type() != Description::Type::Offer) {
			std::ostringstream oss;
			oss << "Unexpected remote " << description.type() << " description in signaling state "
			    << signalingState;
			throw std::logic_error(oss.str());
		}
		newSignalingState = SignalingState::HaveRemoteOffer;
		break;

	case SignalingState::HaveLocalOffer:
		description.hintType(Description::Type::Answer);
		if (description.type() == Description::Type::Offer) {
			// The ICE agent will automatically initiate a rollback when a peer that had previously
			// created an offer receives an offer from the remote peer
                    
                        setLocalDescription(Description::Type::Rollback);
			newSignalingState = SignalingState::HaveRemoteOffer;
			break;
		}
		if (description.type() != Description::Type::Answer &&
		    description.type() != Description::Type::Pranswer) {
			std::ostringstream oss;
			oss << "Unexpected remote " << description.type() << " description in signaling state "
			    << signalingState;
			throw std::logic_error(oss.str());
		}
		newSignalingState = SignalingState::Stable;
		break;

	case SignalingState::HaveRemotePranswer:
		description.hintType(Description::Type::Answer);
		if (description.type() != Description::Type::Answer &&
		    description.type() != Description::Type::Pranswer) {
			std::ostringstream oss;
			oss << "Unexpected remote " << description.type() << " description in signaling state "
			    << signalingState;
			throw std::logic_error(oss.str());
		}
		newSignalingState = SignalingState::Stable;
		break;

	default: {
		std::ostringstream oss;
		oss << "Unexpected remote description in signaling state " << signalingState;
		throw std::logic_error(oss.str());
	}
	}

	// Candidates will be added at the end, extract them for now
	auto remoteCandidates = description.extractCandidates();

	mIceTransport = initIceTransport();
	if (!mIceTransport)
		return; // closed

	mIceTransport->setRemoteDescription(description); // ICE transport might reject the description

	processRemoteDescription(std::move(description));
	changeSignalingState(newSignalingState);
	signalingLock.unlock();

	for ( auto &candidate : remoteCandidates)
		addRemoteCandidate(candidate);

	if (!config.disableAutoNegotiation) {
		switch (newSignalingState) {
		case SignalingState::Stable:
			// We might need to make a new offer
			if (negotiationNeeded())
				setLocalDescription(Description::Type::Offer);
			break;

		case SignalingState::HaveRemoteOffer:
			// We need to answer
			setLocalDescription(Description::Type::Answer);
			break;

		default:
			break;
		}
	}
        
        
        
        
        
        
        
}

void PeerConnection::addRemoteCandidate(Candidate& candidate) {
    
        std::unique_lock signalingLock(signalingMutex);
	
	processRemoteCandidate(candidate);
}





bool isLocalIPOnlyInDebug(const std::string& ip_str) {
// Most compilers (GCC, Clang, MSVC) define _DEBUG or leave NDEBUG undefined in debug builds

    struct in_addr addr;
    if (inet_pton(AF_INET, ip_str.c_str(), &addr) != 1) {
        return false; 
    }

    uint32_t ip = ntohl(addr.s_addr);
    uint8_t o1 = (ip >> 24) & 0xFF;
    uint8_t o2 = (ip >> 16) & 0xFF;

    if (o1 == 10) return true;                           
    if (o1 == 172 && (o2 >= 16 && o2 <= 31)) return true; 
    if (o1 == 192 && o2 == 168) return true;             
    if (o1 == 127) return true;                          
    if (o1 == 169 && o2 == 254) return true;             

    return false; // Public IP


}


void PeerConnection::processRemoteCandidate(Candidate& candidate) {

    Candidate *cand = nullptr;

    auto iceTransport = initIceTransport();
    
   
    
    if( config.noPivateIP)
       if(  isLocalIPOnlyInDebug(candidate.mNode))
           return ;
   
     SInfo << "AgentNo " << iceTransport->agent.agentNo << " Adding remote candidate: " << string(candidate);
           
    
	{
		// Set as remote candidate
		std::lock_guard lock(mRemoteDescriptionMutex);
		if (!mRemoteDescription)
			throw std::logic_error("Got a remote candidate without remote description");

		if (!iceTransport)
			throw std::logic_error("Got a remote candidate without ICE transport");

		candidate.hintMid(mRemoteDescription->bundleMid());

		if (mRemoteDescription->hasCandidate(candidate))
			return; // already in description, ignore

		//if(candidate.resolve())
		//{
                   cand = mRemoteDescription->addCandidate(candidate);
               // }
	}

	if (cand )
        {
           
	     iceTransport->addRemoteCandidate(candidate);
	} else {
		// We might need a lookup, do it asynchronously
//		// We don't use the thread pool because we have no control on the timeout
//		if ((iceTransport = std::atomic_load(&mIceTransport))) {
//			weak_ptr<IceTransport> weakIceTransport{iceTransport};
//			std::thread t([weakIceTransport, candidate = std::move(candidate)]() mutable {
//				utils::this_thread::set_name("RTC resolver");
//				if (candidate.isResolved())
//					if (auto iceTransport = weakIceTransport.lock())
//						iceTransport->addRemoteCandidate(std::move(candidate));
//			});
//			t.detach();
//		}
            
            //exit(0);
	}
}
//void PeerConnection::setMediaHandler(shared_ptr<MediaHandler> handler) {
//	impl()->setMediaHandler(std::move(handler));
//};
//
//shared_ptr<MediaHandler> PeerConnection::getMediaHandler() { return impl()->getMediaHandler(); };
//
//optional<string> PeerConnection::localAddress() const {
//	auto iceTransport = impl()->getIceTransport();
//	return iceTransport ? iceTransport->getLocalAddress() : nullopt;
//}
//
//optional<string> PeerConnection::remoteAddress() const {
//	auto iceTransport = impl()->getIceTransport();
//	return iceTransport ? iceTransport->getRemoteAddress() : nullopt;
//}
//

#if DATACHANNEL
uint16_t PeerConnection::maxDataChannelId() const { return maxDataChannelStream(); }




uint16_t PeerConnection::maxDataChannelStream() const {
	auto sctpTransport = std::atomic_load(&mSctpTransport);
	return sctpTransport ? sctpTransport->maxStream() : (MAX_SCTP_STREAMS_COUNT - 1);
}

shared_ptr<DataChannel> PeerConnection::emplaceDataChannel(string label, DataChannelInit init) {
	std::unique_lock lock(mDataChannelsMutex); // we are going to emplace

	// If the DataChannel is user-negotiated, do not negotiate it in-band
	auto channel =
	    init.negotiated
	        ? std::make_shared<DataChannel>(weak_from_this(), std::move(label),
	                                        std::move(init.protocol), std::move(init.reliability))
	        : std::make_shared<OutgoingDataChannel>(weak_from_this(), std::move(label),
	                                                std::move(init.protocol),
	                                                std::move(init.reliability));

	// If the user supplied a stream id, use it, otherwise assign it later
	if (init.id) {
		uint16_t stream = *init.id;
		if (stream > maxDataChannelStream())
			throw std::invalid_argument("DataChannel stream id is too high");

		channel->assignStream(stream);
		mDataChannels.emplace(std::make_pair(stream, channel));

	} else {
		mUnassignedDataChannels.push_back(channel);
	}

	lock.unlock(); // we are going to call assignDataChannels()

	// If SCTP is connected, assign and open now
	auto sctpTransport = std::atomic_load(&mSctpTransport);
	if (sctpTransport && sctpTransport->state() == SctpTransport::State::Connected) {
		assignDataChannels();
		channel->open(sctpTransport);
	}

        
	return channel;
}


void PeerConnection::assignDataChannels() {
	std::unique_lock lock(mDataChannelsMutex); // we are going to emplace

        auto iceTransport = initIceTransport();
            
	//auto iceTransport = std::atomic_load(&iceTransport);
	if (!iceTransport)
		throw std::logic_error("Attempted to assign DataChannels without ICE transport");

	const uint16_t maxStream = maxDataChannelStream();
	for (auto it = mUnassignedDataChannels.begin(); it != mUnassignedDataChannels.end(); ++it) {
		auto channel = it->lock();
		if (!channel)
			continue;

		// RFC 8832: The peer that initiates opening a data channel selects a stream identifier
		// for which the corresponding incoming and outgoing streams are unused.  If the side is
		// acting as the DTLS client, it MUST choose an even stream identifier; if the side is
		// acting as the DTLS server, it MUST choose an odd one. See
		// https://www.rfc-editor.org/rfc/rfc8832.html#section-6
		uint16_t stream = (iceTransport->role() == Description::Role::Active) ? 0 : 1;
		while (true) {
			if (stream > maxStream)
				throw std::runtime_error("Too many DataChannels");

			if (mDataChannels.find(stream) == mDataChannels.end())
				break;

			stream += 2;
		}

		SDebug << "Assigning stream " << stream << " to DataChannel";

		channel->assignStream(stream);
		mDataChannels.emplace(std::make_pair(stream, channel));
	}

	mUnassignedDataChannels.clear();
}

shared_ptr<DataChannel> PeerConnection::createDataChannel(string label, DataChannelInit init) {
	auto channel = emplaceDataChannel(std::move(label), std::move(init));
	return channel;
}

// Helper for PeerConnection::initXTransport methods: start and emplace the transport
template <typename T>
shared_ptr<T> emplaceTransport(PeerConnection *pc, shared_ptr<T> *member, shared_ptr<T> transport) {
	std::atomic_store(member, transport);
	try {
		//transport->start();
	} catch (...) {
		std::atomic_store(member, decltype(transport)(nullptr));
		throw;
	}

	return transport;
}

void PeerConnection::onDataChannel(
   std::function<void(std::shared_ptr<DataChannel> dataChannel)> callback) {
	mDataChannelCallback = callback;
}

//void PeerConnection::triggerPendingDataChannels() {
////	while (mDataChannelCallback) {
////		auto next = mPendingDataChannels.pop();
////		if (!next)
////			break;
////
////		auto impl = std::move(*next);
////
////		try {
////			dataChannelCallback(std::make_shared<rtc::DataChannel>(impl));
////		} catch (const std::exception &e) {
////			PLOG_WARNING << "Uncaught exception in callback: " << e.what();
////		}
////
////		impl->triggerOpen();
////	}
//    
//    //mDataChannelCallback.triggerOpen();
//    
//  
//}

#endif 

void PeerConnection::onLocalDescription(std::function<void(Description &description)> callback) {
	mLocalDescriptionCallback = callback;
}

void PeerConnection::onLocalCandidate(std::function<void(Candidate &candidate)> callback) {
	mLocalCandidateCallback = callback;
}

void PeerConnection::onStateChange(std::function<void(State state)> callback) {
	mStateChangeCallback = callback;
}

void PeerConnection::onGatheringStateChange(std::function<void(GatheringState state)> callback) {

    mGatheringStateChangeCallback = callback;
	
}

#ifdef STUN_TURN_AGENT_TEST
void PeerConnection::onRecv(recv_callback callback) {
	mRecvChangeCallback = callback;
}
#endif

int PeerConnection::send(unsigned char * data , size_t size)
{
     auto transport = std::atomic_load(&mIceTransport);
    return transport->agent.agent_send(data, size,0);
}

void PeerConnection::onSignalingStateChange(std::function<void(SignalingState state)> callback) {
	mSignalingStateChangeCallback = callback;
}

void PeerConnection::onIceStateChange(std::function<void(IceState state)> callback) {
	mKIceStateChangeCallback = callback;
}


//std::shared_ptr<Track> PeerConnection::addTrack(Description::Media description) {
//#if !RTC_ENABLE_MEDIA
//	if (mTracks.empty()) {
//		PLOG_WARNING << "Tracks will be inative (not compiled with media support)";
//	}
//#endif
//
//	std::shared_ptr<Track> track;
//	if (auto it = mTracks.find(description.mid()); it != mTracks.end())
//		if (track = it->second.lock(); track)
//			track->setDescription(std::move(description));
//
//	if (!track) {
//		track = std::make_shared<Track>(std::move(description));
//		mTracks.emplace(std::make_pair(track->mid(), track));
//		mTrackLines.emplace_back(track);
//	}
//
//	// Renegotiation is needed for the new or updated track
//	mNegotiationNeeded = true;
//
//	return track;
//}
//
//void PeerConnection::onTrack(std::function<void(std::shared_ptr<Track>)> callback) {
//	mTrackCallback = callback;
//}
//

 void PeerConnection::processDtlsState(DtlsTransport::DtlsState state)
 {
    if( state == DtlsTransport::DtlsState::CONNECTED)
    {
     
        auto transport = std::atomic_load(&mIceTransport);

        auto remote = remoteDescription();
        auto local = localDescription();

        if( remote->application())
        {

           SctpTransport::Ports ports = {};
           ports.local = local->application()->sctpPort();
           ports.remote = remote->application()->sctpPort();
           mSctpTransport.reset( transport->agent.socket->Connected(ports));

        }
        #if RTC_MEDIA
        openTracks();
        #endif
     
    }
	
 }

 
  void PeerConnection::processSctpState(SctpTransport::State  state)
 {
      	    switch (state) {
            case SctpTransport::State::Connected:
                    changeState(State::Connected);
                    assignDataChannels();
                    openDataChannels();
                    break;
            case SctpTransport::State::Failed:
                    break;
            case SctpTransport::State::Disconnected:
                    break;
            default:
                    {
                            // Ignore
                            break;
                    }
            };
	
 }
  
void PeerConnection::processLocalCandidate(Candidate candidate) 
{
        auto iceTransport = initIceTransport();
	STrace << "AgentNo " << iceTransport->agent.agentNo << " Issuing local candidate: " << candidate;
    
        STrace << "processLocalCandidate" <<   std::string(candidate);
        
	std::lock_guard lock(mLocalDescriptionMutex);
	if (!mLocalDescription)
		throw std::logic_error("Got a local candidate without local description");

	if (config.iceTransportPolicy == TransportPolicy::Relay &&
	    candidate.type() != Candidate::Type::Relayed) {
		STrace << "Not issuing local candidate because of transport policy: " << candidate;
		return;
	}   

          Candidate  *cand  =  mLocalDescription->addCandidate(candidate);
          if(cand)
	  {
              if(mLocalCandidateCallback)
              mLocalCandidateCallback(*cand);
          }
}

void PeerConnection::iceState(IceTransport::State state) {

    switch (state) {
        case IceTransport::State::Connecting:
            changeIceState(IceState::Checking);
            changeState(State::Connecting);
            break;
        case IceTransport::State::Connected:
            changeIceState(IceState::Connected);
            break;
        case IceTransport::State::Completed:
            changeIceState(IceState::Completed);
            break;
        case IceTransport::State::Failed:
            changeIceState(IceState::Failed);
            changeState(State::Failed);
            break;
        case IceTransport::State::Disconnected:
            changeIceState(IceState::Disconnected);
            changeState(State::Disconnected);
            break;
        default:
            // Ignore
            break;
    };
       
}


bool PeerConnection::changeIceState(IceState newState) 
{
	if (mIceState == newState)
		return false;

        mIceState = newState;
        
         if(mKIceStateChangeCallback)
            mKIceStateChangeCallback(newState);
	
	return true;
}



bool PeerConnection::changeState(State newState) 
{
	if(mState == newState)
        {
            return false;
        }
               
     mState =  newState;
   
     if(mStateChangeCallback)
    mStateChangeCallback(newState);
     
	return true;
}


bool PeerConnection::changeGatheringState(GatheringState newState) {
	if (mGatheringState == newState)
		return false;
        
     mGatheringState =  newState;
   
     if(mGatheringStateChangeCallback)
    mGatheringStateChangeCallback(newState);
            
	return true;
}

void PeerConnection::iceGathering(IceTransport::GatheringState state) {
    switch (state) {
        case IceTransport::GatheringState::InProgress:
            changeGatheringState(GatheringState::InProgress);
            break;
        case IceTransport::GatheringState::Complete:
            changeGatheringState(GatheringState::Complete);
            break;
        default:
            // Ignore
            break;
    }
}

shared_ptr<IceTransport> PeerConnection::initIceTransport() {
		if (auto transport = std::atomic_load(&mIceTransport))
			return transport;

		STrace << "Starting ICE transport";

               auto transport = std::make_shared<IceTransport>(
		    config,  weak_bind(&PeerConnection::processDtlsState, this, _1), weak_bind(&PeerConnection::processSctpState, this, _1), weak_bind(&PeerConnection::forwardMessage, this, _1),weak_bind(&PeerConnection::forwardMedia, this, _1),  weak_bind(&PeerConnection::processLocalCandidate, this, _1),
		    [this, weak_this = weak_from_this()](IceTransport::State transportState) {
			    auto shared_this = weak_this.lock();
			    if (!shared_this)
				    return;
			    switch (transportState) {
			    case IceTransport::State::Connecting:
				    changeIceState(IceState::Checking);
				    changeState(State::Connecting);
				    break;
			    case IceTransport::State::Connected:
                            {
                                      auto iceTransport = initIceTransport();

                                        bool is_controlling = iceTransport->agent.m_mode == AGENT_MODE_CONTROLLING;
                                         bool is_server =   iceTransport->mRole == Description::Role::Passive;

                                        SInfo << "\033[36m" << "AgentNo " << iceTransport->agent.agentNo <<  " initDtlsTransport "  << " is_controlling " << is_controlling << "\033[0m";
                                         if(iceTransport->agent.m_selected_entry)
                                       iceTransport->agent.socket->InitDtls( is_server, iceTransport->agent.m_selected_entry->pair->local->address() ,   iceTransport->agent.m_selected_entry->record,  iceTransport->agent.m_selected_entry->tuple,   mRemoteDescription->fingerprint());

				    changeIceState(IceState::Connected);
				    break;
                            }
			    case IceTransport::State::Completed:
				    changeIceState(IceState::Completed);
				    break;
			    case IceTransport::State::Failed:
				    changeIceState(IceState::Failed);
				    changeState(State::Failed);
				    mProcessor.enqueue(&PeerConnection::remoteClose, shared_from_this());
				    break;
			    case IceTransport::State::Disconnected:
				    changeIceState(IceState::Disconnected);
				    changeState(State::Disconnected);
				    mProcessor.enqueue(&PeerConnection::remoteClose, shared_from_this());
				    break;
			    default:
				    // Ignore
				    break;
			    }
		    },
		    [this, weak_this = weak_from_this()](IceTransport::GatheringState gatheringState) {
			    auto shared_this = weak_this.lock();
			    if (!shared_this)
				    return;
			    switch (gatheringState) {
			    case IceTransport::GatheringState::InProgress:
				    changeGatheringState(GatheringState::InProgress);
				    break;
			    case IceTransport::GatheringState::Complete:
				    endLocalCandidates();
				    changeGatheringState(GatheringState::Complete);
				    break;
			    default:
				    // Ignore
				    break;
			    }
		    });
                    
                   
                    return transport;
}
//void PeerConnection::onLocalCandidate(std::function<void(Candidate candidate)> callback) {
//	impl()->localCandidateCallback = callback;
//}
//
//void PeerConnection::onStateChange(std::function<void(State state)> callback) {
//	impl()->stateChangeCallback = callback;
//}
//
//
//void PeerConnection::onGatheringStateChange(std::function<void(GatheringState state)> callback) {
//	impl()->gatheringStateChangeCallback = callback;
//}
//
//void PeerConnection::onSignalingStateChange(std::function<void(SignalingState state)> callback) {
//	impl()->signalingStateChangeCallback = callback;
//}
//
//void PeerConnection::resetCallbacks() { impl()->resetCallbacks(); }
//
//bool PeerConnection::getSelectedCandidatePair(Candidate *locauto iceTransport = std::atomic_load(&mIceTransport);auto iceTransport = impl()->getIceTransport();
//	return iceTransport ? iceTransport->getSelectedCandidatePair(local, remote) : false;
//}

//void PeerConnection::clearStats() {
//	auto sctpTransport = std::atomic_load(&mSctpTransport);
//	if (sctpTransport)
//		return sctpTransport->clearStats();
//}

//size_t PeerConnection::bytesSent() {
//	auto sctpTransport = std::atomic_load(&mSctpTransport);
//	if (sctpTransport)
//		return sctpTransport->bytesSent();
//	return 0;
//}
//
//size_t PeerConnection::bytesReceived() {
//	auto sctpTransport = std::atomic_load(&mSctpTransport);
//	if (sctpTransport)
//		return sctpTransport->bytesReceived();
//	return 0;
//}

//std::optional<std::chrono::milliseconds> PeerConnection::rtt() {
//	auto sctpTransport = std::atomic_load(&mSctpTransport);
//	if (sctpTransport)
//		return sctpTransport->rtt();
//	return std::nullopt;
//}

//CertificateFingerprint PeerConnection::remoteFingerprint() {
//	return impl()->remoteFingerprint();
//}

bool PeerConnection::getSelectedCandidatePair(Candidate *local, Candidate *remote)
{
    auto iceTransport = initIceTransport();
    return iceTransport->getSelectedCandidatePair(local, remote);
}


#ifdef STUN_TURN_AGENT_TEST
void PeerConnection::recv(unsigned char * data , size_t size)
{
     mRecvChangeCallback( data, size );
}
#endif
//int PeerConnection::send(unsigned char * data , size_t size)
//{
//    return miceTransport->agent.agent_send(data, size,0);
//}

std::ostream &operator<<(std::ostream &out, PeerConnection::State state) {
	using State = PeerConnection::State;
	const char *str;
	switch (state) {
	case State::New:
		str = "new";
		break;
	case State::Connecting:
		str = "connecting";
		break;
	case State::Connected:
		str = "connected";
		break;
	case State::Disconnected:
		str = "disconnected";
		break;
	case State::Failed:
		str = "failed";
		break;
	case State::Closed:
		str = "closed";
		break;
	default:
		str = "unknown";
		break;
	}
	return out << str;
}

std::ostream &operator<<(std::ostream &out, PeerConnection::IceState state) {
	using IceState = PeerConnection::IceState;
	const char *str;
	switch (state) {
	case IceState::New:
		str = "new";
		break;
	case IceState::Checking:
		str = "checking";
		break;
	case IceState::Connected:
		str = "connected";
		break;
	case IceState::Completed:
		str = "completed";
		break;
	case IceState::Failed:
		str = "failed";
		break;
	case IceState::Disconnected:
		str = "disconnected";
		break;
	case IceState::Closed:
		str = "closed";
		break;
	default:
		str = "unknown";
		break;
	}
	return out << str;
}

std::ostream &operator<<(std::ostream &out, agent_state_t state) {
	//using GatheringState = PeerConnection::GatheringState;
	const char *str;
	switch (state) {
	case AGENT_STATE_DISCONNECTED:
		str = "disconnecte";
		break;
	case AGENT_STATE_GATHERING:
		str = "gathering";
		break;
	case AGENT_STATE_CONNECTING:
		str = "connecting";
		break;
                
        case AGENT_STATE_CONNECTED:
                str = "connected";
                 break;
                
        case AGENT_STATE_COMPLETED:
		str = "complete";
		break;  
                
         case AGENT_STATE_FAILED:
		str = "failed";
		break;          
	default:
		str = "unknown";
		break;
	}
	return out << str;
}

std::ostream &operator<<(std::ostream &out, PeerConnection::SignalingState state) {
	using SignalingState = PeerConnection::SignalingState;
	const char *str;
	switch (state) {
	case SignalingState::Stable:
		str = "stable";
		break;
	case SignalingState::HaveLocalOffer:
		str = "have-local-offer";
		break;
	case SignalingState::HaveRemoteOffer:
		str = "have-remote-offer";
		break;
	case SignalingState::HaveLocalPranswer:
		str = "have-local-pranswer";
		break;
	case SignalingState::HaveRemotePranswer:
		str = "have-remote-pranswer";
		break;
	default:
		str = "unknown";
		break;
	}
	return out << str;
}


 #if DATACHANNEL

void PeerConnection::forwardMessage(message_ptr message) {
	if (!message) {
		remoteCloseDataChannels();
		return;
	}

	auto iceTransport = initIceTransport();;
	auto sctpTransport = std::atomic_load(&mSctpTransport);
	if (!iceTransport || !sctpTransport)
		return;

	const uint16_t stream = uint16_t(message->stream);
	auto [channel, found] = findDataChannel(stream);

	if (DataChannel::IsOpenMessage(message)) {
		if (found) {
			// The stream is already used, the receiver must close the DataChannel
			SWarn << "Got open message on already used stream " << stream;
			if (channel && !channel->isClosed())
				channel->close();
			else
				sctpTransport->closeStream(message->stream);

			return;
		}

		const uint16_t remoteParity = (iceTransport->role() == Description::Role::Active) ? 1 : 0;
		if (stream % 2 != remoteParity) {
			// The odd/even rule is violated, the receiver must close the DataChannel
			SWarn << "Got open message violating the odd/even rule on stream " << stream;
			sctpTransport->closeStream(message->stream);
			return;
		}

		channel = std::make_shared<IncomingDataChannel>(weak_from_this(), sctpTransport);
		channel->assignStream(stream);
		channel->openCallback =	    weak_bind(&PeerConnection::triggerDataChannel, this, weak_ptr<DataChannel>{channel}); // arvind

		std::unique_lock lock(mDataChannelsMutex); // we are going to emplace
		mDataChannels.emplace(stream, channel);
	} else if (!found) {
		if (message->type == Message::Reset)
			return; // ignore

		// Invalid, close the DataChannel
		SWarn << "Got unexpected message on stream " << stream;
		sctpTransport->closeStream(message->stream);
		return;
	}

	if (message->type == Message::Reset) {
		// Incoming stream is reset, unregister it
		removeDataChannel(stream);
	}

	if (channel) {
		// Forward the message
		channel->incoming(message);
	} else {
		// DataChannel was destroyed, ignore
		SDebug << "Ignored message on stream " << stream << ", DataChannel is destroyed";
	}
}



void PeerConnection::forwardMedia([[maybe_unused]] message_ptr message) {
#if RTC_ENABLE_MEDIA
	if (!message)
		return;

	if (auto handler = getMediaHandler()) {
		message_vector messages{std::move(message)};

		try {
			handler->incomingChain(messages, [this](message_ptr message) {
				// Use mIceTransport instead of mDtlsTransport
				auto iceTransport = std::atomic_load(&mIceTransport);
				if (iceTransport && iceTransport->agent.socket) {
					iceTransport->agent.agent_send(
						reinterpret_cast<uint8_t*>(message->data()), 
						message->size(), 
						0
					);
				}
			});
		} catch (const std::exception &e) {
			SWarn << "Exception in global incoming media handler: " << e.what();
			return;
		}

		for (auto &m : messages)
			dispatchMedia(std::move(m));

	} else {
		dispatchMedia(std::move(message));
	}
#endif
}

void PeerConnection::dispatchMedia([[maybe_unused]] message_ptr message) {
#if RTC_ENABLE_MEDIA
	std::shared_lock lock(mTracksMutex);
	if (mTrackLines.size() == 1) {
		if (auto track = mTrackLines.front().lock())
			track->incoming(message);
		return;
	}

#if 1 
if (message->type == Message::Control) {
		std::set<uint32_t> ssrcs;
		size_t offset = 0;
		while (offset + sizeof(RtcpHeader) <= message->size()) {
			auto header = reinterpret_cast<RtcpHeader *>(message->data() + offset);
			size_t length = header->lengthInBytes();
			if (offset + length > message->size()) {
				//COUNTER_MEDIA_TRUNCATED++;
				break;
			}
			switch(header->payloadType()) {
			case 200: // SR
				if (length >= sizeof(RtcpSr)) {
					auto rtcpsr = reinterpret_cast<RtcpSr *>(header);
					ssrcs.insert(rtcpsr->senderSSRC());
					for (int i = 0; i < rtcpsr->header.reportCount(); ++i)
						if (const auto *reportBlock = rtcpsr->getReportBlock(i))
							ssrcs.insert(reportBlock->getSSRC());
				}
				break;

			case 201: // RR
				if (length >= sizeof(RtcpRr)) {
					auto rtcprr = reinterpret_cast<RtcpRr *>(header);
					ssrcs.insert(rtcprr->senderSSRC());
					for (int i = 0; i < rtcprr->header.reportCount(); ++i)
						if (const auto *reportBlock = rtcprr->getReportBlock(i))
							ssrcs.insert(reportBlock->getSSRC());
				}
				break;

			case 202: // SDES
				if (length >= sizeof(RtcpSdes)) {
					auto sdes = reinterpret_cast<RtcpSdes *>(header);
					if (!sdes->isValid()) {
						SWarn << "RTCP SDES packet is invalid";
						continue;
					}
					for (unsigned int i = 0; i < sdes->chunksCount(); i++) {
						auto chunk = sdes->getChunk(i);
						ssrcs.insert(chunk->ssrc());
					}
				}
				break;


			case 205: // FB
			case 206:
				if (length >= sizeof(RtcpFbHeader)) {
					auto rtcpfb = reinterpret_cast<RtcpFbHeader *>(header);
					ssrcs.insert(rtcpfb->packetSenderSSRC());
					ssrcs.insert(rtcpfb->mediaSourceSSRC());
					if (header->payloadType() == 206 && header->reportCount() == 15 &&
						length >= sizeof(RtcpRemb)) {
						auto remb = reinterpret_cast<RtcpRemb *>(header);
						if (std::memcmp(remb->_id, "REMB", 4) == 0) {
                                                    unsigned int count = remb->getNumSSRC();
                                                    if (offsetof(RtcpRemb, _ssrc) + count * sizeof (SSRC) <= length) {
                                                        for (unsigned int i = 0; i < count; ++i)
                                                            ssrcs.insert(ntohl(remb->_ssrc[i]));
                                                    }
                                               }

					} else if (header->payloadType() == 206 && rtcpfb->header.reportCount() == 4 &&
						length >= sizeof(RtcpFir)) {
						// RFC 5104 FIR (PT=206, FMT=4): have variable number FCIs which is determined by
						// overall rtcpfb length
						auto fir = reinterpret_cast<const RtcpFir *>(header);
                                                unsigned int fciCount = (header->length() >= 2) ? (header->length() - 2) / 2 : 0;
                                                for (unsigned int i = 0; i < fciCount; i++) {
                                                        ssrcs.insert(ntohl(fir->parts[i].ssrc));
                                                }
					}
				}
				break;

			case 204: // APP
				if (length >= 12) {
                                        auto ssrcPtr = reinterpret_cast<const uint32_t *>(
                                                reinterpret_cast<const uint8_t *>(header) + sizeof(RtcpHeader));
                                        ssrcs.insert(ntohl(*ssrcPtr));
                                }
				break;

			default:
				// PT=203 == Goodbye
				// PT=207 == Extended Report
				if (header->payloadType() != 203 &&
				    header->payloadType() != 207) {
					//COUNTER_UNKNOWN_PACKET_TYPE++;
				}
				break;
			}
			offset += header->lengthInBytes();
		}

		if (!ssrcs.empty()) {
			for (uint32_t ssrc : ssrcs) {
				if (auto it = mTracksBySsrc.find(ssrc); it != mTracksBySsrc.end()) {
					if (auto track = it->second.lock())
						track->incoming(message);
				}
			}
			return;
		}
	}
#endif
	uint32_t ssrc = uint32_t(message->stream);
	if (auto it = mTracksBySsrc.find(ssrc); it != mTracksBySsrc.end()) {
		if (auto track = it->second.lock())
			track->incoming(message);
	}
#endif
}

void PeerConnection::forwardBufferedAmount(uint16_t stream, size_t amount) {
	[[maybe_unused]] auto [channel, found] = findDataChannel(stream);
	if (channel)
		channel->triggerBufferedAmount(amount);
}

void PeerConnection::openDataChannels() {
	if (auto transport = std::atomic_load(&mSctpTransport))
		iterateDataChannels([&](shared_ptr<DataChannel> channel) {
			if (!channel->isOpen())
				channel->open(transport);
		});
}

void PeerConnection::closeDataChannels() {
	iterateDataChannels([&](shared_ptr<DataChannel> channel) { channel->close(); });
}

void PeerConnection::remoteCloseDataChannels() {
	iterateDataChannels([&](shared_ptr<DataChannel> channel) { channel->remoteClose(); });
}


void PeerConnection::remoteClose() 
{
	close();
        {
		closeDataChannels();
	}
}

std::pair<shared_ptr<DataChannel>, bool> PeerConnection::findDataChannel(uint16_t stream) {
	std::shared_lock lock(mDataChannelsMutex); // read-only
	if (auto it = mDataChannels.find(stream); it != mDataChannels.end())
		return std::make_pair(it->second.lock(), true);
	else
		return std::make_pair(nullptr, false);
}


void PeerConnection::iterateDataChannels(
    std::function<void(shared_ptr<DataChannel> channel)> func) {
	std::vector<shared_ptr<DataChannel>> locked;
	{
		std::shared_lock lock(mDataChannelsMutex); // read-only
		locked.reserve(mDataChannels.size());
		for (auto it = mDataChannels.begin(); it != mDataChannels.end(); ++it) {
			auto channel = it->second.lock();
			if (channel && !channel->isClosed())
                        {
			    locked.push_back(std::move(channel));
                        }
		}
	}

	for (auto &channel : locked) {
		try {
			func(std::move(channel));
		} catch (const std::exception &e) {
			SWarn << e.what();
		}
	}
}



bool PeerConnection::removeDataChannel(uint16_t stream) {
	std::unique_lock lock(mDataChannelsMutex); // we are going to erase
	return mDataChannels.erase(stream) != 0;
}




void PeerConnection::triggerDataChannel(weak_ptr<DataChannel> weakDataChannel) {
	auto dataChannel = weakDataChannel.lock();
	if (!dataChannel)
		return;
       mDataChannelCallback(dataChannel);  // On remote open
       
       dataChannel->triggerOpen();
}





#endif

void PeerConnection::endLocalCandidates() {
	std::lock_guard lock(mLocalDescriptionMutex);

		mLocalDescription->endCandidates();
}


void PeerConnection::validateRemoteDescription(const Description &description) 
{
	if (*description.desc.ice_ufrag == '\0')
		throw std::invalid_argument("Remote description has no ICE user fragment");

	if (*description.desc.ice_pwd == '\0' )
		throw std::invalid_argument("Remote description has no ICE password");

	if (!description.fingerprint().value.size())
		throw std::invalid_argument("Remote description has no valid fingerprint");

	if (description.mediaCount() == 0)
		throw std::invalid_argument("Remote description has no media line");

	int activeMediaCount = 0;
	for (int i = 0; i < description.mediaCount(); ++i)
		std::visit(rtc::overloaded{[&](const Description::Application *application) {
			                           if (!application->isRemoved())
				                           ++activeMediaCount;
		                           },
		                           [&](const Description::Media *media) {
			                           if (!media->isRemoved() ||
			                               media->direction() != Description::Direction::Inactive)
				                           ++activeMediaCount;
		                           }},
		           description.media(i));

	if (activeMediaCount == 0)
		throw std::invalid_argument("Remote description has no active media");

	STrace << "Remote description looks valid " << description ;
}



void PeerConnection::processRemoteDescription(Description description) 
{
	// Create tracks from remote description
#if RTC_MEDIA
	for (int i = 0; i < description.mediaCount(); ++i) {
		auto media = description.media(i);
		if (std::holds_alternative<Description::Media *>(media)) {
			auto remoteMedia = std::get<Description::Media *>(media);
			if (auto it = mTracks.find(remoteMedia->mid()); it != mTracks.end()) {
				// Existing track — negotiate RTX with remote description
				if (auto track = it->second.lock()) {
					auto desc = track->description();
					if (desc.isRtxEnabled() && !remoteMedia->isRtxEnabled()) {
						desc.disableRtx();
						track->setDescription(std::move(desc));
					}
				}
				continue;
			}

			SDebug << "New remote track, mid=\"" << remoteMedia->mid() << "\"";

			auto reciprocated = remoteMedia->reciprocate();
#if !RTC_ENABLE_MEDIA
			if (!reciprocated.isRemoved()) {
				// No media support, mark as removed
				SWarn << "Rejecting track (not compiled with media support)";
				reciprocated.markRemoved();
			}
#endif

			// Create incoming track
			auto track =
			    std::make_shared<Track>(weak_from_this(), std::move(reciprocated));
			mTracks.emplace(std::make_pair(track->mid(), track));
			mTrackLines.emplace_back(track);
			triggerTrack(track); // The user may modify the track description

			auto handler = getMediaHandler();
			if (handler)
				handler->media(track->description());

			if (track->description().isRemoved())
				track->close();
		}
	}

	// Update the SSRC cache for newly-created incoming tracks
	updateTrackSsrcCache(description);
#endif

	{
		// Set as remote description
		std::lock_guard lock(mRemoteDescriptionMutex);

		std::vector<Candidate> existingCandidates;
		if (mRemoteDescription)
			existingCandidates = mRemoteDescription->extractCandidates();

		mRemoteDescription.emplace(description);
		mRemoteDescription->addCandidates(std::move(existingCandidates));
	}

#if RTC_MEDIA
	openTracks();
#endif
}









#if RTC_MEDIA

    std::shared_ptr<Track> PeerConnection::addTrack(Description::Media description) {
         auto trackImpl = emplaceTrack(std::move(description));
      //   auto track = std::make_shared<Track>(trackImpl);

         return trackImpl;
     }

     void PeerConnection::onTrack(std::function<void(std::shared_ptr<Track>)> callback) {
        trackCallback = callback;
      // call back TBD
        triggerPendingTracks();
     }
     
     

  shared_ptr<Track> PeerConnection::emplaceTrack(Description::Media description) {
    //	std::unique_lock lock(mTracksMutex); // we are going to emplace

#if !RTC_ENABLE_MEDIA
    // No media support, mark as removed
    SWarn << "Tracks are disabled (not compiled with media support)";
    description.markRemoved();
#endif

    shared_ptr<Track> track;
    if (auto it = mTracks.find(description.mid()); it != mTracks.end())
      if (auto t = it->second.lock(); t && !t->isClosed())
        track = std::move(t);

    if (track) {
      track->setDescription(std::move(description));
    } else {
      track = std::make_shared<Track>(weak_from_this(), std::move(description));
      mTracks.emplace(std::make_pair(track->mid(), track));
      mTrackLines.emplace_back(track);
    }

    auto handler = getMediaHandler();
    if (handler)
      handler->media(track->description());

    if (track->description().isRemoved())
      track->close();

    return track;
  }
     
     
     void PeerConnection::setMediaHandler(shared_ptr<MediaHandler> handler) {
	//std::unique_lock lock(mMediaHandlerMutex);
	mMediaHandler = handler;
    }

    shared_ptr<MediaHandler> PeerConnection::getMediaHandler() {
        //    std::shared_lock lock(mMediaHandlerMutex);
            return mMediaHandler;
    }

#endif

void PeerConnection::updateTrackSsrcCache(const Description &description) {
	std::unique_lock lock(mTracksMutex);

	for (int i = 0; i < description.mediaCount(); ++i)
		std::visit(
		    rtc::overloaded{
		        [&](Description::Application const *) { return; },
		        [&](Description::Media const *media) {
			        const auto ssrcs = media->getSSRCs();
			        if (ssrcs.empty())
				        return;

			        std::shared_ptr<Track> track{nullptr};
			        if (auto it = mTracks.find(media->mid()); it != mTracks.end())
				        track = it->second.lock();

			        if (!track)
				        return;

			        for (auto ssrc : ssrcs)
				        mTracksBySsrc.insert_or_assign(ssrc, track);
		        },
		    },
		    description.media(i));
}

} // namespace rtc
