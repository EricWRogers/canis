#pragma once

#include <emscripten.h>

EM_JS(int, OpenBrowserRelay, (const char *endpoint), {
    let url;
    try {
        url = new URL(UTF8ToString(endpoint), window.location.href);
    } catch {
        return 0;
    }
    const links = Module.canisRelayLinks ||= new Map();
    const id = Module.canisRelayLinkId = (Module.canisRelayLinkId || 0) + 1;
    const abort = new AbortController();
    const link = { status: 0, packets: [], abort, mode: "rtc" };
    links.set(id, link);
    let timer;

    const receive = (event, transient) => {
        const data = event.data;
        if (!(data instanceof ArrayBuffer) || data.byteLength < 36 || data.byteLength > 1200) return;
        if (link.packets.length >= 1024) {
            if (transient) return;
            link.packets.shift();
        }
        link.packets.push(new Uint8Array(data));
    };
    const fail = (error) => {
        if (!links.has(id) || link.status < 0) return;
        clearTimeout(timer);
        link.status = -1;
        abort.abort();
        link.peer?.close();
        link.socket?.close();
        console.warn("Canis browser relay:", error);
    };
    const websocket = (reason) => {
        if (!links.has(id) || link.status !== 0 || link.mode !== "rtc") return;
        link.mode = "socket";
        clearTimeout(timer);
        abort.abort();
        link.peer?.close();
        console.info("Canis relay trying WebSocket:", reason);

        const socketURL = new URL(url);
        socketURL.pathname = socketURL.pathname.slice(0, -"offer".length) + "socket";
        socketURL.protocol = socketURL.protocol === "https:" || socketURL.protocol === "wss:" ? "wss:" : "ws:";
        try {
            const socket = link.socket = new WebSocket(socketURL, "canis-relay-v1");
            socket.binaryType = "arraybuffer";
            socket.onopen = () => {
                if (!links.has(id) || link.status !== 0) return;
                clearTimeout(timer);
                link.status = 1;
                console.info("Canis relay connected over WebSocket");
            };
            socket.onmessage = event => receive(event, false);
            socket.onerror = () => fail("WebSocket connection failed");
            socket.onclose = () => fail("WebSocket connection closed");
            timer = setTimeout(() => fail("WebSocket connection timed out"), 10000);
        } catch (error) {
            fail(error);
        }
    };
    const rtcFailed = (error) => {
        if (!links.has(id) || link.mode !== "rtc") return;
        if (link.status === 0) websocket(error);
        else if (link.status === 1) fail(error);
    };

    if (url.protocol === "ws:" || url.protocol === "wss:") {
        websocket("WebSocket address selected");
        return id;
    }

    timer = setTimeout(() => websocket("WebRTC handshake timed out"), 10000);
    (async () => {
        const peer = link.peer = new RTCPeerConnection();
        const control = link.control = peer.createDataChannel("canis-control");
        const state = link.state = peer.createDataChannel("canis-state", { ordered: false, maxRetransmits: 0 });
        for (const channel of [control, state]) {
            channel.binaryType = "arraybuffer";
            channel.onopen = () => {
                if (!links.has(id) || link.mode !== "rtc" || link.status !== 0) return;
                if (control.readyState === "open" && state.readyState === "open") {
                    clearTimeout(timer);
                    link.status = 1;
                }
            };
            channel.onmessage = event => receive(event, channel === state);
            channel.onclose = () => rtcFailed("WebRTC data channel closed");
        }
        peer.onconnectionstatechange = () => {
            if (peer.connectionState === "failed") rtcFailed("ICE connection failed");
        };
        await peer.setLocalDescription(await peer.createOffer());
        if (peer.iceGatheringState !== "complete") {
            await new Promise((resolve) => {
                const finish = () => {
                    clearTimeout(limit);
                    peer.removeEventListener("icegatheringstatechange", changed);
                    resolve();
                };
                const changed = () => {
                    if (peer.iceGatheringState === "complete") finish();
                };
                const limit = setTimeout(finish, 3500);
                peer.addEventListener("icegatheringstatechange", changed);
            });
        }
        const response = await fetch(url, {
            method: "POST",
            headers: { "Content-Type": "application/json" },
            body: JSON.stringify(peer.localDescription),
            signal: abort.signal
        });
        if (!response.ok) throw new Error("signaling HTTP " + response.status);
        await peer.setRemoteDescription(await response.json());
        if (link.status === 0 && link.mode === "rtc") {
            clearTimeout(timer);
            timer = setTimeout(() => websocket("WebRTC data channels did not open"), 5000);
        }
    })().catch(rtcFailed);
    return id;
});

EM_JS(int, BrowserRelayStatus, (int id), {
    return Module.canisRelayLinks?.get(id)?.status ?? -1;
});

EM_JS(int, ReceiveBrowserRelay, (int id, unsigned char *bytes), {
    const packet = Module.canisRelayLinks?.get(id)?.packets.shift();
    if (!packet) return 0;
    HEAPU8.set(packet, bytes);
    return packet.length;
});

EM_JS(void, SendBrowserRelay, (int id, const unsigned char *bytes, int size, int transient), {
    const link = Module.canisRelayLinks?.get(id);
    if (link?.status !== 1) return;
    const channel = link.mode === "socket" ? link.socket : transient ? link.state : link.control;
    const ready = link.mode === "socket" ? channel.readyState === WebSocket.OPEN : channel.readyState === "open";
    if (!ready || channel.bufferedAmount > (transient ? 16384 : 262144)) return;
    try {
        channel.send(HEAPU8.slice(bytes, bytes + size));
    } catch (error) {
        console.warn("Canis relay send:", error);
    }
});

EM_JS(void, CloseBrowserRelay, (int id), {
    const link = Module.canisRelayLinks?.get(id);
    if (!link) return;
    Module.canisRelayLinks.delete(id);
    link.abort.abort();
    // Give a queued relay LEAVE a chance to reach the server.
    setTimeout(() => {
        link.peer?.close();
        link.socket?.close();
    }, 100);
});
