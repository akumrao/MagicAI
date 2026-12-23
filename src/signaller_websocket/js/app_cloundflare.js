const CF_SIGNALING_URL = 'https://webrtc-signaling.webrtc-signaling-arvind.workers.dev/prod';

let myRole = null;
const myClientId = 'client_' + Math.random().toString(36).substr(2, 9);

let activeDataChannel = null;
let pc = null;
let roomTopic = '';

let remoteDescriptionSet = false;
const remoteIceQueue = [];

let receivedChannel;
let pollTimer = null;
let heartbeatTimer = null;
let offerSent = false;
let isShuttingDown = false;

async function cfPost(path, body) {
  const url = `${CF_SIGNALING_URL}${path}`;
  console.log('[HTTP POST ->]', url, body);

  const res = await fetch(url, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(body)
  });

  const text = await res.text();
  let parsed = {};
  if (text) {
    try {
      parsed = JSON.parse(text);
    } catch {
      parsed = text;
    }
  }
  console.log('[HTTP POST <-]', res.status, path, parsed);

  if (!res.ok) {
    throw new Error(`POST ${path} failed with HTTP ${res.status}`);
  }
  return typeof parsed === 'object' && parsed !== null ? parsed : {};
}

async function cfDelete(path, body) {
  const url = `${CF_SIGNALING_URL}${path}`;
  console.log('[HTTP DELETE ->]', url, body);

  const res = await fetch(url, {
    method: 'DELETE',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(body)
  });

  console.log('[HTTP DELETE <-]', res.status, path);
  if (!res.ok && res.status !== 204) {
    throw new Error(`DELETE ${path} failed with HTTP ${res.status}`);
  }
}

async function sendSignalMessage(targetId, signalPayload) {
  try {
    await cfPost('/messages', {
      room_id: roomTopic,
      sender_id: myClientId,
      target_id: targetId,
      text: signalPayload
    });
  } catch (err) {
    console.error('[CF Signaling] Failed to send message:', err);
  }
}

// ==========================================
// VIEWER ENGINE CODE (INITIATOR)
// ==========================================
async function initiateViewerConnection() {
  console.log('[Viewer PeerConnection] Constructing new RTCPeerConnection instance...');

  remoteDescriptionSet = false;
  remoteIceQueue.length = 0;

  if (pc) {
    pc.close();
    pc = null;
  }

  pc = new RTCPeerConnection({
    iceServers: [{ urls: 'stun:stun.l.google.com:19302' }],
    iceTransportPolicy: 'all',
    bundlePolicy: 'max-bundle',
    rtcpMuxPolicy: 'require',
    sdpSemantics: 'unified-plan'
  });

  console.log("[Viewer DataChannel] Generating 'bidirectional-chat' transmission track...");
  activeDataChannel = pc.createDataChannel('bidirectional-chat', { ordered: true });
  setupDataChannelListeners(activeDataChannel);

  // DETECTION LAYER 1: Monitors standard peer state drop events
  pc.onconnectionstatechange = () => {
    console.log(
      `WebRTC Link Pipeline State: ${pc.connectionState} | ICE Connection: ${pc.iceConnectionState} | ICE Gathering: ${pc.iceGatheringState}`
    );

    if (pc.connectionState === 'disconnected' || pc.connectionState === 'failed' || pc.connectionState === 'closed') {
      handleServerDisconnect('WebRTC pipeline dropped/failed.');
    }
  };

  pc.oniceconnectionstatechange = () => {
    console.log(`[Viewer ICE Connection State] ${pc.iceConnectionState}`);
  };

  pc.onicegatheringstatechange = () => {
    console.log(`[Viewer ICE Gathering State] ${pc.iceGatheringState}`);
  };

  pc.onicecandidateerror = (event) => {
    console.error('[Viewer ICE Error Event]:', {
      address: event.address,
      port: event.port,
      url: event.url,
      errorCode: event.errorCode,
      errorText: event.errorText
    });
  };

  pc.onicecandidate = (event) => {
    if (event.candidate) {
      console.log('[Viewer ICE] Local Candidate Generated:', {
        candidate: event.candidate.candidate,
        sdpMid: event.candidate.sdpMid,
        sdpMLineIndex: event.candidate.sdpMLineIndex,
        type: event.candidate.type,
        protocol: event.candidate.protocol,
        address: event.candidate.address,
        port: event.candidate.port
      });
      sendSignalMessage('ALL', {
        type: 'ice',
        mid: event.candidate.sdpMid || '0',
        mline_index: event.candidate.sdpMLineIndex ?? 0,
        candidate: event.candidate.candidate
      });
    } else {
      console.log('[Viewer ICE] End of local ICE candidates (null candidate received).');
    }
  };

  pc.ondatachannel = (event) => {
    receivedChannel = event.channel;
    receivedChannel.binaryType = 'arraybuffer';

    receivedChannel.onopen = () => {
      console.log('Received channel is open and ready to use.');
      term.write('\r\n\x1b[32m*** WebRTC Channel Open ***\x1b[0m\r\n\r\n');

      const emptyJsonBuffer = encoder.encode('{}').buffer;
      receivedChannel.send(emptyJsonBuffer);
    };

    receivedChannel.onclose = () => {
      console.log('Received data channel is closed.');
      term.write('\r\n\x1b[31m*** Session Closed. Cleaning up... ***\x1b[0m\r\n');
      window.removeEventListener('resize', fitAddon.fit);
      term.dispose();
    };

    receivedChannel.onmessage = (event) => {
      const buffer = event.data;
      if (!buffer || buffer.byteLength === 0) return;

      const cmd = String.fromCharCode(new Uint8Array(buffer)[0]);
      const payloadBytes = buffer.slice(1);

      switch (cmd) {
        case CMD_SERVER.OUTPUT:
          term.write(decoder.decode(payloadBytes));
          break;

        case CMD_SERVER.SET_WINDOW_TITLE: {
          const title = decoder.decode(payloadBytes);
          document.title = title;
          const pageTitle = document.getElementById('page-title');
          if (pageTitle) pageTitle.textContent = title;
          break;
        }

        case CMD_SERVER.SET_PREFERENCES:
          try {
            const prefs = JSON.parse(decoder.decode(payloadBytes));
            Object.keys(prefs).forEach((key) => {
              term.options[key] = prefs[key];
            });
            fitAddon.fit();
          } catch (err) {
            console.error('Failed to parse preferences payload:', err);
          }
          break;

        default:
          console.warn('Unknown Server Command Opcode:', cmd);
          break;
      }
    };
  };

  console.log('[Viewer PeerConnection] Creating local SDP Offer payload...');
  const offer = await pc.createOffer({ offerToReceiveAudio: false, offerToReceiveVideo: false });
  console.log('[Viewer SDP Offer] Created:', offer.type, '\n' + offer.sdp);
  await pc.setLocalDescription(offer);

  console.log('Signaling: Routing SDP Offer payload to Host via Cloudflare...');
  await sendSignalMessage('ALL', {
    type: offer.type,
    sdp: offer.sdp
  });
}

// Handler function to process server exit updates cleanly across layout frames
function handleServerDisconnect(reason) {
  const errorMessage = `[CRITICAL] Server Disconnected! Reason: ${reason}`;
  console.error(errorMessage);

  const titleDisplay = document.getElementById('roleTitle');
  if (titleDisplay) {
    titleDisplay.innerText = 'Status: Server Offline / Disconnected';
    titleDisplay.style.color = '#ff3333';
  }

  activeDataChannel = null;
  if (pc) {
    pc.close();
    pc = null;
  }
}

async function processRemoteIceQueue() {
  console.log(`[Viewer ICE Pipeline] Flushing ${remoteIceQueue.length} queued remote candidates.`);
  while (remoteIceQueue.length > 0) {
    const candidatePayload = remoteIceQueue.shift();
    try {
      await pc.addIceCandidate(candidatePayload);
      console.log('[Viewer ICE Success] Queued Remote Candidate applied:', candidatePayload.candidate);
    } catch (e) {
      console.error('[Viewer ICE Error] Failed to process queued candidate:', e, candidatePayload);
    }
  }
}

function setupDataChannelListeners(dc) {
  dc.onopen = () => {
    console.log('SCTP Link: Data stream channel successfully established.');
    const titleDisplay = document.getElementById('roleTitle');
    if (titleDisplay) {
      titleDisplay.innerText = 'Role: Viewer (Connected to Server)';
      titleDisplay.style.color = '';
    }
  };

  dc.onmessage = (msgEvent) => {
    console.log(`Server message: ${msgEvent.data}`);
  };

  dc.onerror = (error) => {
    console.error('[Viewer DataChannel Error]:', error);
  };

  dc.onclose = () => {
    console.log('SCTP Link: Data stream closed by server terminal.');
    handleServerDisconnect('SCTP Data channel pipeline severed by remote endpoint.');
  };
}

async function handleIncomingSignalingMessage(msg) {
  if (!msg || msg.sender_id === myClientId) return;

  let payload = msg.text;
  if (typeof payload === 'string') {
    if (!payload.trim().startsWith('{')) return;
    try {
      payload = JSON.parse(payload);
    } catch (e) {
      console.error('[CF Signaling] Failed to parse message text:', e);
      return;
    }
  }
  if (!payload || typeof payload !== 'object') return;

  console.log('[CF Signaling] Incoming payload from', msg.sender_id, ':', payload);

  if (payload.type === 'peer_left' || payload.type === 'leave') {
    console.log('[CF Signaling] Peer left room.');
    handleServerDisconnect('Peer signaled departure from room.');
    return;
  }

  if (payload.type === 'answer') {
    if (!pc) return;
    console.log('[Viewer PeerConnection] Clean Answer received from Server.');
    console.log('[Viewer SDP Answer] Received:', payload.type, '\n' + payload.sdp);
    try {
      await pc.setRemoteDescription(new RTCSessionDescription({ type: 'answer', sdp: payload.sdp }));
      remoteDescriptionSet = true;
      await processRemoteIceQueue();
    } catch (err) {
      console.error('Critical error setting remote description:', err);
    }
  } else if (payload.type === 'ice' || payload.type === 'candidate') {
    if (!pc) {
      console.warn('[Viewer ICE] Received remote ICE candidate before PeerConnection existed.');
      return;
    }
    const candStr = typeof payload.candidate === 'object' ? payload.candidate.candidate : payload.candidate;
    const sdpMid = payload.mid || (typeof payload.candidate === 'object' ? payload.candidate.sdpMid : '0') || '0';
    const sdpMLineIndex = parseInt(
      payload.mline_index ?? (typeof payload.candidate === 'object' ? payload.candidate.sdpMLineIndex : 0) ?? 0,
      10
    );

    console.log('[Viewer ICE] Remote Candidate Received:', {
      candidate: candStr,
      sdpMid,
      sdpMLineIndex,
      remoteDescriptionSet
    });

    if (!candStr) {
      console.warn('[Viewer ICE] Remote candidate string is empty/end-of-candidates.');
      return;
    }

    const candidateInstance = new RTCIceCandidate({
      candidate: candStr,
      sdpMid,
      sdpMLineIndex
    });

    if (!remoteDescriptionSet) {
      console.log('[Viewer ICE] Remote description not set yet; queueing remote candidate.');
      remoteIceQueue.push(candidateInstance);
    } else {
      try {
        await pc.addIceCandidate(candidateInstance);
        console.log('[Viewer ICE Success] Remote Candidate added immediately:', candStr);
      } catch (e) {
        console.error('[Viewer ICE Error] Error applying remote ice candidate:', e, candidateInstance);
      }
    }
  }
}

function startSignalingLoops() {
  stopSignalingLoops();

  heartbeatTimer = setInterval(async () => {
    if (isShuttingDown) return;
    try {
      await cfPost('/heartbeat', {
        room_id: roomTopic,
        client_id: myClientId
      });
    } catch (err) {
      console.warn('[CF Heartbeat] Warning:', err);
    }
  }, 3000);

  pollTimer = setInterval(async () => {
    if (isShuttingDown) return;
    try {
      const query = `/messages?room_id=${encodeURIComponent(roomTopic)}&client_id=${encodeURIComponent(myClientId)}`;
      const url = `${CF_SIGNALING_URL}${query}`;
      console.log('[HTTP GET ->]', url);

      const res = await fetch(url);
      console.log('[HTTP GET <-]', res.status, query);
      if (!res.ok) return;

      const messages = await res.json();
      console.log('[HTTP GET data]', messages);

      if (Array.isArray(messages)) {
        for (const msg of messages) {
          await handleIncomingSignalingMessage(msg);
        }
      }
    } catch (err) {
      console.error('[CF Poll] Error fetching messages:', err);
    }
  }, 1000);
}

function stopSignalingLoops() {
  if (pollTimer) {
    clearInterval(pollTimer);
    pollTimer = null;
  }
  if (heartbeatTimer) {
    clearInterval(heartbeatTimer);
    heartbeatTimer = null;
  }
}

async function initViewer() {
  let roomId = prompt('Enter camera name:', 'ARVIND');
  if (roomId === '' || !roomId) {
    roomId = 'ARVIND';
  }

  roomTopic = roomId;
  myRole = 'viewer';
  offerSent = false;
  isShuttingDown = false;

  console.log(`[Viewer] Initializing targeting target room tag: ${roomId}`);

  startSignalingLoops();

  try {
    const joinInfo = await cfPost('/join', {
      room_id: roomTopic,
      client_id: myClientId
    });
    console.log('[CF Join] Response:', joinInfo);
    if (!offerSent) {
      offerSent = true;
      await initiateViewerConnection();
    }
  } catch (err) {
    console.error('[CF Join] Failed:', err);
  }
}

window.addEventListener('beforeunload', () => {
  isShuttingDown = true;
  stopSignalingLoops();
  if (roomTopic) {
    const beaconPayload = { room_id: roomTopic, client_id: myClientId };
    console.log('[HTTP BEACON POST ->]', `${CF_SIGNALING_URL}/leave`, beaconPayload);
    const queued = navigator.sendBeacon?.(
      `${CF_SIGNALING_URL}/leave`,
      JSON.stringify(beaconPayload)
    );
    console.log('[HTTP BEACON POST queued]', queued);
    cfDelete('/leave', { room_id: roomTopic, client_id: myClientId }).catch(() => {});
  }
});

function triggerSend() {
  const input = document.getElementById('chatInput');
  const messageText = input.value.trim();

  if (!messageText) return;

  if (activeDataChannel && activeDataChannel.readyState === 'open') {
    activeDataChannel.send(messageText);
    console.log(`Viewer Sent: ${messageText}`);
    input.value = '';
  } else {
    console.log('Error: The active text pipeline channel state is not OPEN.');
  }
}

initViewer();

// --- Protocol Command Identifiers ---
const CMD_CLIENT = {
  INPUT: '0',
  RESIZE_TERMINAL: '1',
  PAUSE: '2',
  RESUME: '3'
};

const CMD_SERVER = {
  OUTPUT: '0',
  SET_WINDOW_TITLE: '1',
  SET_PREFERENCES: '2'
};

const encoder = new TextEncoder();
const decoder = new TextDecoder();

const term = new window.Terminal({
  cursorBlink: true,
  fontFamily: 'Courier New, monospace',
  fontSize: 14
});

const fitAddon = new window.FitAddon.FitAddon();
term.loadAddon(fitAddon);
term.open(document.getElementById('terminal-container'));
fitAddon.fit();

window.addEventListener('resize', () => fitAddon.fit());

term.onData((data) => {
  sendControlCommand(CMD_CLIENT.INPUT, data);
});

// Window resize handler -> Send Command '1'
term.onResize(({ cols, rows }) => {
  sendResizeSignal(cols, rows);
});

// --- UI Control Buttons (Pause / Resume Commands) ---
document.getElementById('btn-pause').addEventListener('click', () => {
  sendControlCommand(CMD_CLIENT.PAUSE);
  term.write('\r\n\x1b[33m[Stream Paused]\x1b[0m\r\n');
});

document.getElementById('btn-resume').addEventListener('click', () => {
  sendControlCommand(CMD_CLIENT.RESUME);
  term.write('\r\n\x1b[32m[Stream Resumed]\x1b[0m\r\n');
});

function sendControlCommand(cmdCode, payload = '') {
  if (receivedChannel && receivedChannel.readyState === 'open') {
    receivedChannel.send(encoder.encode(cmdCode + payload));
  }
}

// Convenience function to package CMD_CLIENT.RESIZE_TERMINAL
function sendResizeSignal(cols, rows) {
  const jsonPayload = JSON.stringify({ cols: cols, rows: rows });
  sendControlCommand(CMD_CLIENT.RESIZE_TERMINAL, jsonPayload);
}
