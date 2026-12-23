#include <Canis/Network.hpp>

#include <Canis/App.hpp>
#include <Canis/Debug.hpp>
#include <Canis/FloatConversion.hpp>

#include <SDL3/SDL.h>
#ifdef __EMSCRIPTEN__
#include "WebRelayLink.hpp"
#else
#include <SDL3_net/SDL_net.h>
#endif

#include <algorithm>
#include <array>
#include <memory>
#include <string_view>
#include <charconv>
#include <cstdint>
#include <sstream>
#include <utility>
#include <type_traits>

namespace Canis
{
    namespace
    {
#ifndef __EMSCRIPTEN__
        struct NetworkEndpoint
        {
            NET_Address *address = nullptr;
            Uint16 port = 0;
        };

        void ResetEndpoint(NetworkEndpoint &_endpoint)
        {
            if (_endpoint.address != nullptr)
            {
                NET_UnrefAddress(_endpoint.address);
                _endpoint.address = nullptr;
            }

            _endpoint.port = 0;
        }

        void AssignEndpoint(NetworkEndpoint &_endpoint, NET_Address *_address, Uint16 _port)
        {
            if (_endpoint.address == _address && _endpoint.port == _port)
                return;

            ResetEndpoint(_endpoint);
            if (_address != nullptr)
                _endpoint.address = NET_RefAddress(_address);
            _endpoint.port = _port;
        }

        std::string AddressKey(NET_Address *_address, Uint16 _port)
        {
            const char *addressText = (_address != nullptr) ? NET_GetAddressString(_address) : nullptr;
            return std::string(addressText != nullptr ? addressText : "unknown") + ":" + std::to_string(_port);
        }

#endif

        std::vector<std::string> Split(const std::string &_text, char _delimiter)
        {
            std::vector<std::string> parts = {};
            std::stringstream stream(_text);
            std::string part;
            while (std::getline(stream, part, _delimiter))
                parts.push_back(part);
            return parts;
        }

        template <typename T>
        T ParseNumber(const std::string &_text, T _fallback)
        {
            T value = _fallback;
            if constexpr (std::is_floating_point_v<T>)
                ParseFiniteFloat(_text, value);
            else
                std::from_chars(_text.data(), _text.data() + _text.size(), value);
            return value;
        }

        std::string FormatFloat(float _value)
        {
            std::ostringstream stream;
            stream.imbue(std::locale::classic());
            stream << _value;
            return stream.str();
        }

        std::string SanitizeToken(std::string _value)
        {
            for (char &c : _value)
            {
                if (c == '|' || c == ';' || c == ',')
                    c = '_';
            }
            return _value;
        }

        constexpr std::size_t RelayHeaderLength = 36;
        constexpr std::size_t RelayMaxDatagram = 1200;
        constexpr std::size_t RelayMaxPayload = RelayMaxDatagram - RelayHeaderLength;
        constexpr std::uint16_t RelayBroadcastFlag = 0x0001;

        enum class RelayPacketKind : std::uint8_t
        {
            Create = 1,
            Created = 2,
            Join = 3,
            Joined = 4,
            Data = 5,
            KeepAlive = 6,
            Leave = 7,
            Error = 8,
            LobbyClosed = 9,
            Ping = 10,
            Pong = 11,
            ParticipantLeft = 12
        };

        void AppendU16(std::vector<std::uint8_t> &_bytes, std::uint16_t _value)
        {
            _bytes.push_back(static_cast<std::uint8_t>(_value >> 8));
            _bytes.push_back(static_cast<std::uint8_t>(_value));
        }

        void AppendU32(std::vector<std::uint8_t> &_bytes, std::uint32_t _value)
        {
            for (int shift = 24; shift >= 0; shift -= 8)
                _bytes.push_back(static_cast<std::uint8_t>(_value >> shift));
        }

        void AppendU64(std::vector<std::uint8_t> &_bytes, std::uint64_t _value)
        {
            for (int shift = 56; shift >= 0; shift -= 8)
                _bytes.push_back(static_cast<std::uint8_t>(_value >> shift));
        }

        std::uint16_t ReadU16(const std::uint8_t *_bytes)
        {
            return (static_cast<std::uint16_t>(_bytes[0]) << 8) |
                static_cast<std::uint16_t>(_bytes[1]);
        }

        std::uint32_t ReadU32(const std::uint8_t *_bytes)
        {
            std::uint32_t value = 0;
            for (int index = 0; index < 4; ++index)
                value = (value << 8) | _bytes[index];
            return value;
        }

        std::uint64_t ReadU64(const std::uint8_t *_bytes)
        {
            std::uint64_t value = 0;
            for (int index = 0; index < 8; ++index)
                value = (value << 8) | _bytes[index];
            return value;
        }

        std::vector<std::uint8_t> BuildRelayPacket(
            RelayPacketKind _kind,
            std::uint16_t _flags,
            std::uint32_t _requestId,
            std::uint32_t _lobbyCode,
            std::uint32_t _participantId,
            std::uint32_t _targetId,
            std::uint64_t _sessionToken,
            const std::string &_payload)
        {
            if (_payload.size() > RelayMaxPayload)
                return {};
            std::vector<std::uint8_t> bytes = {'C', 'R', 'L', 'Y', 1, static_cast<std::uint8_t>(_kind)};
            bytes.reserve(RelayHeaderLength + _payload.size());
            AppendU16(bytes, _flags);
            AppendU32(bytes, _requestId);
            AppendU32(bytes, _lobbyCode);
            AppendU32(bytes, _participantId);
            AppendU32(bytes, _targetId);
            AppendU64(bytes, _sessionToken);
            AppendU16(bytes, static_cast<std::uint16_t>(_payload.size()));
            AppendU16(bytes, 0);
            bytes.insert(bytes.end(), _payload.begin(), _payload.end());
            return bytes;
        }
        enum class LinkStatus { Connecting, Ready, Failed };
        using IncomingPacket = std::pair<std::string, std::string>;

        class PacketTransport
        {
        public:
            virtual ~PacketTransport() = default;
            virtual bool OpenDirect(std::uint16_t _port) = 0;
            virtual bool ResolveServer(const std::string &_address, std::uint16_t _port) = 0;
            virtual bool OpenRelay(const std::string &_address, std::uint16_t _port) = 0;
            virtual bool IsServer(const std::string &_sender) const = 0;
            virtual void Send(const std::string &_recipient, std::string_view _bytes) = 0;
            virtual std::optional<IncomingPacket> Receive() = 0;
            virtual LinkStatus Status() const = 0;
            virtual void Forget(const std::string &_sender) = 0;
            virtual void Close() = 0;
        };

#ifdef __EMSCRIPTEN__
        class WebRtcTransport final : public PacketTransport
        {
        public:
            ~WebRtcTransport() override { Close(); }
            bool OpenDirect(std::uint16_t) override { return false; }
            bool ResolveServer(const std::string &, std::uint16_t) override { return false; }

            bool OpenRelay(const std::string &_address, std::uint16_t) override
            {
                Close();
                if (_address.empty())
                    return false;
                std::string endpoint = _address;
                if (endpoint.find("://") == std::string::npos)
                    endpoint.insert(0, "https://");
                while (endpoint.ends_with('/'))
                    endpoint.pop_back();
                endpoint += "/webrtc/offer";
                m_id = OpenBrowserRelay(endpoint.c_str());
                return m_id != 0;
            }

            bool IsServer(const std::string &_sender) const override { return _sender == "relay"; }
            void Forget(const std::string &) override {}

            void Send(const std::string &, std::string_view _bytes) override
            {
                if (_bytes.size() < RelayHeaderLength || _bytes.size() > RelayMaxDatagram)
                    return;
                const auto payload = _bytes.substr(RelayHeaderLength);
                const bool transient = static_cast<unsigned char>(_bytes[5]) ==
                    static_cast<unsigned char>(RelayPacketKind::Data) &&
                    (payload.starts_with("GAMEACTION|") || payload.starts_with("GAMESTATE|"));
                SendBrowserRelay(m_id, reinterpret_cast<const unsigned char *>(_bytes.data()),
                    static_cast<int>(_bytes.size()), transient);
            }

            std::optional<IncomingPacket> Receive() override
            {
                std::array<unsigned char, RelayMaxDatagram> bytes{};
                const int size = ReceiveBrowserRelay(m_id, bytes.data());
                if (size <= 0)
                    return std::nullopt;
                return IncomingPacket{std::string(reinterpret_cast<const char *>(bytes.data()), size), "relay"};
            }

            LinkStatus Status() const override
            {
                const int status = BrowserRelayStatus(m_id);
                return status > 0 ? LinkStatus::Ready : status == 0 ? LinkStatus::Connecting : LinkStatus::Failed;
            }

            void Close() override
            {
                if (m_id)
                    CloseBrowserRelay(std::exchange(m_id, 0));
            }

        private:
            int m_id = 0;
        };

        std::unique_ptr<PacketTransport> MakePacketTransport()
        {
            return std::make_unique<WebRtcTransport>();
        }
#else
        class UdpTransport final : public PacketTransport
        {
        public:
            ~UdpTransport() override
            {
                Close();
                if (m_initialized)
                    NET_Quit();
            }

            bool OpenDirect(std::uint16_t _port) override
            {
                Close();
                if (!m_initialized)
                    m_initialized = NET_Init();
                if (!m_initialized)
                    return false;
                m_socket = NET_CreateDatagramSocket(nullptr, _port);
                return m_socket != nullptr;
            }

            bool ResolveServer(const std::string &_address, std::uint16_t _port) override
            {
                NET_Address *address = NET_ResolveHostname(_address.c_str());
                if (!address)
                    return false;
                const bool resolved = NET_WaitUntilResolved(address, 2000) == NET_SUCCESS;
                if (resolved)
                    AssignEndpoint(m_server, address, _port);
                NET_UnrefAddress(address);
                return resolved;
            }

            bool OpenRelay(const std::string &_address, std::uint16_t _port) override
            {
                m_relay = OpenDirect(0) && ResolveServer(_address.empty() ? "127.0.0.1" : _address, _port);
                return m_relay;
            }

            bool IsServer(const std::string &_sender) const override
            {
                return m_server.address && _sender == AddressKey(m_server.address, m_server.port);
            }

            void Send(const std::string &_recipient, std::string_view _bytes) override
            {
                const auto peer = m_peers.find(_recipient);
                const NetworkEndpoint *endpoint = _recipient.empty() ? &m_server :
                    peer == m_peers.end() ? nullptr : &peer->second;
                if (m_socket && endpoint && endpoint->address && !_bytes.empty())
                    NET_SendDatagram(m_socket, endpoint->address, endpoint->port,
                        _bytes.data(), static_cast<int>(_bytes.size()));
            }

            std::optional<IncomingPacket> Receive() override
            {
                if (!m_socket)
                    return std::nullopt;
                NET_Datagram *packet = nullptr;
                if (!NET_ReceiveDatagram(m_socket, &packet) || !packet)
                    return std::nullopt;

                const auto sender = AddressKey(packet->addr, packet->port);
                if (!m_relay)
                    AssignEndpoint(m_peers[sender], packet->addr, packet->port);
                IncomingPacket result{std::string(reinterpret_cast<const char *>(packet->buf), packet->buflen), sender};
                NET_DestroyDatagram(packet);
                return result;
            }

            LinkStatus Status() const override
            {
                return m_socket ? LinkStatus::Ready : LinkStatus::Failed;
            }

            void Forget(const std::string &_sender) override
            {
                const auto peer = m_peers.find(_sender);
                if (peer != m_peers.end())
                {
                    ResetEndpoint(peer->second);
                    m_peers.erase(peer);
                }
            }

            void Close() override
            {
                if (m_socket)
                    NET_DestroyDatagramSocket(std::exchange(m_socket, nullptr));
                ResetEndpoint(m_server);
                for (auto &[_, endpoint] : m_peers)
                    ResetEndpoint(endpoint);
                m_peers.clear();
                m_relay = false;
            }

        private:
            bool m_initialized = false;
            bool m_relay = false;
            NET_DatagramSocket *m_socket = nullptr;
            NetworkEndpoint m_server;
            std::unordered_map<std::string, NetworkEndpoint> m_peers;
        };

        std::unique_ptr<PacketTransport> MakePacketTransport()
        {
            return std::make_unique<UdpTransport>();
        }
#endif

    }

    namespace
    {
        constexpr std::string_view heartbeatCapability = "heartbeat";

        std::string HelloMessage(const std::string &_name, const std::string &_scene)
        {
            return "HELLO|" + _name + "|" + _scene + "|" + std::string(heartbeatCapability);
        }
    }

    struct NetworkSession::Impl
    {
        std::unique_ptr<PacketTransport> link = MakePacketTransport();
        std::unordered_map<NetworkClientId, std::string> clientPeerKeys;
        bool relayTransport = false;
        bool relayReady = false;
        std::uint32_t relayLobbyCode = 0;
        std::uint32_t relayParticipantId = 0;
        std::uint64_t relaySessionToken = 0;
        std::uint32_t nextRelayMessageId = 1;
        std::uint32_t hostPingId = 0;
        unsigned missedHostPings = 0;

        struct RelayFragments
        {
            std::vector<std::string> chunks;
            std::size_t received = 0;
        };
        std::unordered_map<std::string, RelayFragments> relayFragments;

        void Close()
        {
            link->Close();
            clientPeerKeys.clear();
            relayTransport = false;
            relayReady = false;
            relayLobbyCode = 0;
            relayParticipantId = 0;
            relaySessionToken = 0;
            nextRelayMessageId = 1;
            hostPingId = 0;
            missedHostPings = 0;
            relayFragments.clear();
        }

        void SendBytes(const std::vector<std::uint8_t> &_bytes)
        {
            if (!_bytes.empty())
                link->Send({}, {reinterpret_cast<const char *>(_bytes.data()), _bytes.size()});
        }

        void SendRelayControl(RelayPacketKind _kind, std::uint32_t _requestId, std::uint32_t _lobbyCode, std::uint8_t _capacity = 0)
        {
            const std::string payload = _kind == RelayPacketKind::Create
                ? std::string(1, static_cast<char>(_capacity)) : std::string();
            SendBytes(BuildRelayPacket(
                _kind, 0, _requestId, _lobbyCode, 0, 0, 0, payload));
        }

        void SendRelaySessionPacket(RelayPacketKind _kind)
        {
            if (!relayReady)
                return;
            SendBytes(BuildRelayPacket(
                _kind, 0, 0, relayLobbyCode, relayParticipantId, 0,
                relaySessionToken, {}));
        }

        void SendRelayData(std::uint32_t _targetId, bool _broadcast, const std::string &_message)
        {
            if (!relayReady || _message.empty())
                return;

            const std::string messagePrefix = "@F|" + std::to_string(nextRelayMessageId++) + "|";
            const std::size_t maximumChunk = RelayMaxPayload > messagePrefix.size() + 24u
                ? RelayMaxPayload - messagePrefix.size() - 24u : 512u;
            const std::size_t count = std::max<std::size_t>(1u, (_message.size() + maximumChunk - 1u) / maximumChunk);
            for (std::size_t index = 0; index < count; ++index)
            {
                const std::string payload = count == 1u
                    ? _message
                    : messagePrefix + std::to_string(index) + "|" + std::to_string(count) + "|" +
                        _message.substr(index * maximumChunk, maximumChunk);
                SendBytes(BuildRelayPacket(
                    RelayPacketKind::Data,
                    _broadcast ? RelayBroadcastFlag : 0,
                    0,
                    relayLobbyCode,
                    relayParticipantId,
                    _broadcast ? 0 : _targetId,
                    relaySessionToken,
                    payload));
            }
        }

        void SendToPeer(const std::string &_peerKey, const std::string &_message)
        {
            if (relayTransport && _peerKey.rfind("relay:", 0) == 0)
            {
                SendRelayData(ParseNumber<std::uint32_t>(_peerKey.substr(6), 0), false, _message);
                return;
            }
            link->Send(_peerKey, _message);
        }

        std::optional<std::string> AcceptRelayFragment(
            std::uint32_t _senderId,
            const std::string &_payload)
        {
            if (_payload.rfind("@F|", 0) != 0)
                return _payload;
            const std::size_t idEnd = _payload.find('|', 3);
            const std::size_t indexEnd = idEnd == std::string::npos ? idEnd : _payload.find('|', idEnd + 1);
            const std::size_t countEnd = indexEnd == std::string::npos ? indexEnd : _payload.find('|', indexEnd + 1);
            if (idEnd == std::string::npos || indexEnd == std::string::npos || countEnd == std::string::npos)
                return std::nullopt;
            const std::uint32_t messageId = ParseNumber<std::uint32_t>(_payload.substr(3, idEnd - 3), 0);
            const std::size_t index = ParseNumber<std::size_t>(_payload.substr(idEnd + 1, indexEnd - idEnd - 1), 0);
            const std::size_t count = ParseNumber<std::size_t>(_payload.substr(indexEnd + 1, countEnd - indexEnd - 1), 0);
            if (messageId == 0 || count == 0 || count > 256 || index >= count)
                return std::nullopt;
            const std::string key = std::to_string(_senderId) + ":" + std::to_string(messageId);
            RelayFragments &fragments = relayFragments[key];
            if (fragments.chunks.empty())
                fragments.chunks.resize(count);
            if (fragments.chunks.size() != count)
                return std::nullopt;
            if (fragments.chunks[index].empty())
            {
                fragments.chunks[index] = _payload.substr(countEnd + 1);
                ++fragments.received;
            }
            if (fragments.received != count)
                return std::nullopt;
            std::string message;
            for (const std::string &chunk : fragments.chunks)
                message += chunk;
            relayFragments.erase(key);
            return message;
        }

        std::vector<std::pair<std::string, std::string>> Poll()
        {
            std::vector<std::pair<std::string, std::string>> packets;
            for (unsigned int index = 0; index < 4096; ++index)
            {
                auto packet = link->Receive();
                if (!packet)
                    break;
                if (!relayTransport)
                {
                    packets.push_back(std::move(*packet));
                    continue;
                }

                const auto &[raw, sender] = *packet;
                if (!link->IsServer(sender) || raw.size() < RelayHeaderLength ||
                    raw.compare(0, 5, "CRLY\1", 5) != 0)
                    continue;

                const auto *bytes = reinterpret_cast<const std::uint8_t *>(raw.data());
                const RelayPacketKind kind = static_cast<RelayPacketKind>(bytes[5]);
                const auto requestId = ReadU32(bytes + 8);
                const auto lobbyCode = ReadU32(bytes + 12);
                const auto participantId = ReadU32(bytes + 16);
                const auto payloadLength = ReadU16(bytes + 32);
                if (RelayHeaderLength + payloadLength != raw.size())
                    continue;

                const std::string payload = raw.substr(RelayHeaderLength);
                if (kind == RelayPacketKind::Created || kind == RelayPacketKind::Joined)
                {
                    if (relayReady)
                        continue;
                    relayReady = true;
                    relayLobbyCode = lobbyCode;
                    relayParticipantId = participantId;
                    relaySessionToken = ReadU64(bytes + 24);
                    packets.push_back({
                        (kind == RelayPacketKind::Created ? "@RELAY_CREATED|" : "@RELAY_JOINED|") +
                            std::to_string(lobbyCode), "relay"});
                }
                else if (kind == RelayPacketKind::Pong && requestId == hostPingId && hostPingId != 0)
                    missedHostPings = 0;
                else if (kind == RelayPacketKind::Data)
                {
                    if (relayReady && lobbyCode == relayLobbyCode)
                        missedHostPings = 0;
                    if (auto message = AcceptRelayFragment(participantId, payload))
                        packets.push_back({std::move(*message), "relay:" + std::to_string(participantId)});
                }
                else if (kind == RelayPacketKind::ParticipantLeft)
                    packets.push_back({"BYE", "relay:" + std::to_string(participantId)});
                else if (kind == RelayPacketKind::Error)
                    packets.push_back({"@RELAY_ERROR|" + std::to_string(requestId) + "|" +
                        std::to_string(payload.empty() ? 0 : static_cast<unsigned char>(payload[0])), "relay"});
                else if (kind == RelayPacketKind::LobbyClosed)
                    packets.push_back({"@RELAY_CLOSED", "relay"});
            }
            return packets;
        }
    };

    NetworkSession::NetworkSession(App &_app)
        : m_app(_app)
        , m_impl(new Impl())
    {
    }

    NetworkSession::~NetworkSession()
    {
        Disconnect();
        delete m_impl;
        m_impl = nullptr;
    }

    bool NetworkSession::Host(std::uint16_t _port, const std::string &_playerName, const std::string &_lobbyScenePath)
    {
        Disconnect();
        m_lastNetworkError.clear();

        m_playerName = SanitizeToken(_playerName.empty() ? "Host" : _playerName);
        if (!_lobbyScenePath.empty())
            m_lobbyScenePath = _lobbyScenePath;
        m_mode = NetworkMode::Host;
        m_phase = NetworkPhase::Lobby;
        m_localClientId = 1;
        m_nextClientId = 2;
        m_players.clear();
        m_transformStates.clear();
        m_inputStates.clear();
        m_rigidbodyStates.clear();
        m_combatStates.clear();
        m_gameStates.clear();
        m_gameActions.clear();
        m_players.push_back(NetworkPlayer{ .id = 1, .name = m_playerName, .ready = true, .host = true, .connected = true });

        if (!m_impl->link->OpenDirect(_port))
        {
            m_lastNetworkError = "Could not open host port (already in use?)";
            Disconnect();
            return false;
        }
        else
            Debug::Log("Hosting network session on UDP port %u.", static_cast<unsigned int>(_port));

        LoadLobbyScene();
        return true;
    }

    bool NetworkSession::Join(const std::string &_address, std::uint16_t _port, const std::string &_playerName, const std::string &_lobbyScenePath)
    {
        Disconnect();
        m_lastNetworkError.clear();

        m_playerName = SanitizeToken(_playerName.empty() ? "Player" : _playerName);
        if (!_lobbyScenePath.empty())
            m_lobbyScenePath = _lobbyScenePath;
        m_mode = NetworkMode::Client;
        m_phase = NetworkPhase::Start;
        m_localClientId = 0;
        m_players.clear();
        m_transformStates.clear();
        m_inputStates.clear();
        m_rigidbodyStates.clear();
        m_combatStates.clear();
        m_gameStates.clear();
        m_gameActions.clear();

        const std::string address = _address.empty() ? "127.0.0.1" : _address;

        if (!m_impl->link->OpenDirect(0))
        {
            m_lastNetworkError = "Could not open client socket";
            Disconnect();
            return false;
        }

        if (!m_impl->link->ResolveServer(address, _port))
        {
            m_lastNetworkError = "Could not resolve host address";
            Debug::Warning("NetworkSession could not resolve host '%s:%u' through SDL3_net.", address.c_str(), static_cast<unsigned int>(_port));
            Disconnect();
            return false;
        }

        SendMessageToServer(HelloMessage(m_playerName, m_lobbyScenePath));
        Debug::Log(
            "Connecting to network host %s:%u.",
            address.c_str(),
            static_cast<unsigned int>(_port));
        return true;
    }

    bool NetworkSession::HostRelay(
        const std::string &_relayAddress,
        std::uint16_t _relayPort,
        const std::string &_playerName,
        const std::string &_lobbyScenePath,
        std::uint8_t _capacity)
    {
        Disconnect();
        m_lastNetworkError.clear();
        m_transport = NetworkTransport::Relay;
        m_playerName = SanitizeToken(_playerName.empty() ? "Host" : _playerName);
        if (!_lobbyScenePath.empty())
            m_lobbyScenePath = _lobbyScenePath;
        m_mode = NetworkMode::Host;
        m_phase = NetworkPhase::Start;
        m_localClientId = 1;
        m_nextClientId = 2;
        m_relayRequestId = 1;
        m_relayControlAttempts = 1;
        m_relayCapacity = std::clamp<std::uint8_t>(_capacity, 2, 64);
        m_players = {NetworkPlayer{ .id = 1, .name = m_playerName, .ready = true, .host = true, .connected = true }};

        if (!m_impl->link->OpenRelay(_relayAddress, _relayPort))
        {
            m_lastNetworkError = "Could not connect to relay";
            Disconnect();
            return false;
        }
        m_impl->relayTransport = true;
        if (m_impl->link->Status() == LinkStatus::Ready)
            m_impl->SendRelayControl(RelayPacketKind::Create, m_relayRequestId, 0, m_relayCapacity);
        Debug::Log("Creating relay lobby through %s:%u.", _relayAddress.c_str(), static_cast<unsigned int>(_relayPort));
        return true;
    }

    bool NetworkSession::JoinRelay(
        const std::string &_relayAddress,
        std::uint32_t _lobbyCode,
        std::uint16_t _relayPort,
        const std::string &_playerName,
        const std::string &_lobbyScenePath)
    {
        if (_lobbyCode < 100000 || _lobbyCode > 999999)
        {
            m_lastNetworkError = "Relay lobby code must be six digits";
            return false;
        }
        Disconnect();
        m_lastNetworkError.clear();
        m_transport = NetworkTransport::Relay;
        m_playerName = SanitizeToken(_playerName.empty() ? "Player" : _playerName);
        if (!_lobbyScenePath.empty())
            m_lobbyScenePath = _lobbyScenePath;
        m_mode = NetworkMode::Client;
        m_phase = NetworkPhase::Start;
        m_relayLobbyCode = _lobbyCode;
        m_relayRequestId = 1;
        m_relayControlAttempts = 1;

        if (!m_impl->link->OpenRelay(_relayAddress, _relayPort))
        {
            m_lastNetworkError = "Could not connect to relay";
            Disconnect();
            return false;
        }
        m_impl->relayTransport = true;
        if (m_impl->link->Status() == LinkStatus::Ready)
            m_impl->SendRelayControl(RelayPacketKind::Join, m_relayRequestId, _lobbyCode);
        Debug::Log("Joining relay lobby %06u through %s:%u.", _lobbyCode, _relayAddress.c_str(), static_cast<unsigned int>(_relayPort));
        return true;
    }

    void NetworkSession::Disconnect()
    {
        if (m_impl != nullptr && m_impl->link->Status() == LinkStatus::Ready)
        {
            if (m_transport == NetworkTransport::Relay)
                m_impl->SendRelaySessionPacket(RelayPacketKind::Leave);
            else if (m_mode == NetworkMode::Client && m_localClientId != 0)
                SendMessageToServer("BYE|" + std::to_string(m_localClientId));
            else if (m_mode == NetworkMode::Host)
                BroadcastMessage("CLOSED");
        }
        if (m_impl != nullptr)
            m_impl->Close();

        m_mode = NetworkMode::Offline;
        m_phase = NetworkPhase::None;
        m_localClientId = 0;
        m_nextClientId = 2;
        m_players.clear();
        m_departedPlayers.clear();
        m_rosterSerial = 0;
        m_sawLocalRosterEntry = false;
        m_matchScenePath.clear();
        m_matchRemainingSeconds = 0.0f;
        m_transformStates.clear();
        m_inputStates.clear();
        m_rigidbodyStates.clear();
        m_combatStates.clear();
        m_gameStates.clear();
        m_gameActions.clear();
        m_broadcastTimer = 0.0f;
        m_phaseSerial = 0;
        m_heartbeatTimer = 0.0f;
        m_lastServerPacket = m_timeSeconds;
        m_peerLastPacket.clear();
        m_relayControlTimer = 0.0f;
        m_relayKeepAliveTimer = 0.0f;
        m_relayLobbyCode = 0;
        m_relayRequestId = 0;
        m_relayControlAttempts = 0;
        m_transport = NetworkTransport::Direct;
    }

    void NetworkSession::Update(float _deltaTime)
    {
        m_timeSeconds += _deltaTime;

        if (m_impl != nullptr)
        {
            for (const auto &packet : m_impl->Poll())
                HandlePacket(packet.first, packet.second);
        }

        if (m_transport == NetworkTransport::Relay && m_impl != nullptr)
        {
            const auto status = m_impl->link->Status();
            if (status == LinkStatus::Failed)
            {
                m_lastNetworkError = "Relay transport connection failed";
                Disconnect();
                return;
            }
            if (status == LinkStatus::Connecting)
                return;
            if (!m_impl->relayReady)
            {
                m_relayControlTimer += _deltaTime;
                if (m_relayControlTimer >= 0.5f)
                {
                    m_relayControlTimer = 0.0f;
                    if (m_relayControlAttempts >= 6u)
                    {
                        m_lastNetworkError = "Relay timed out";
                        Disconnect();
                        return;
                    }
                    ++m_relayControlAttempts;
                    m_impl->SendRelayControl(
                        m_mode == NetworkMode::Host ? RelayPacketKind::Create : RelayPacketKind::Join,
                        m_relayRequestId,
                        m_relayLobbyCode,
                        m_relayCapacity);
                }
                return;
            }
            m_relayKeepAliveTimer += _deltaTime;
            if (m_relayKeepAliveTimer >= 5.0f)
            {
                m_relayKeepAliveTimer = 0.0f;
                // The browser gateway forwards session packets only. Its WebRTC
                // and WebSocket links report closure through Status() above.
                // Waiting for a raw UDP Pong would expire an idle browser host.
#ifndef __EMSCRIPTEN__
                // KeepAlive is one-way. A silent route can otherwise leave the
                // host advertising an expired room forever. Guests already time
                // out when they stop hearing from their authoritative host.
                if (IsHost())
                {
                    if (m_impl->missedHostPings >= 3)
                    {
                        m_lastNetworkError = "Relay stopped responding. Check the relay address and reconnect.";
                        Disconnect();
                        return;
                    }
                    ++m_impl->missedHostPings;
                    m_impl->hostPingId = ++m_relayRequestId;
                    m_impl->SendRelayControl(RelayPacketKind::Ping, m_impl->hostPingId, 0);
                }
#endif
                m_impl->SendRelaySessionPacket(RelayPacketKind::KeepAlive);
            }
        }

        if (m_mode == NetworkMode::Client)
        {
            if (m_timeSeconds - m_lastServerPacket > 12.f)
            {
                m_lastNetworkError = "Host timed out";
                Disconnect();
                return;
            }
            m_heartbeatTimer += _deltaTime;
            if (m_localClientId != 0 && m_heartbeatTimer >= 1.f)
            {
                m_heartbeatTimer = 0.f;
                SendMessageToServer("PING");
            }
        }
        if (m_mode == NetworkMode::Host)
        {
            std::vector<std::string> expired;
            for (const auto& [peer,time] : m_peerLastPacket)
                if (m_timeSeconds - time > 12.f) expired.push_back(peer);
            for (const auto& peer : expired) HandlePacket("BYE", peer);
        }

        if (m_mode == NetworkMode::Client && m_localClientId == 0)
        {
            m_broadcastTimer += _deltaTime;
            if (m_broadcastTimer >= 0.5f)
            {
                m_broadcastTimer = 0.0f;
                SendMessageToServer(HelloMessage(m_playerName, m_lobbyScenePath));
            }
            return;
        }

        if (m_mode == NetworkMode::Host)
        {
            m_broadcastTimer += _deltaTime;
            if (m_broadcastTimer >= 1.0f)
            {
                m_broadcastTimer = 0.0f;
                BroadcastPlayers();
                // Repeated phase announcements recover a dropped transition packet.
                if (m_phase == NetworkPhase::Match)
                    BroadcastMessage("START|" + m_matchScenePath + "|" + FormatFloat(m_matchRemainingSeconds) + "|" + std::to_string(m_phaseSerial));
                else if (m_phase == NetworkPhase::Lobby)
                    BroadcastMessage("LOBBY|" + m_lobbyScenePath + "|" + std::to_string(m_phaseSerial));
            }

            if (m_phase == NetworkPhase::Match)
            {
                m_matchRemainingSeconds = std::max(0.0f, m_matchRemainingSeconds - _deltaTime);
                if (m_matchRemainingSeconds <= 0.0f)
                    ReturnToLobby();
            }
        }
    }

    bool NetworkSession::IsMine(NetworkClientId _ownerClientId) const
    {
        if (m_mode == NetworkMode::Offline)
            return true;

        return _ownerClientId == m_localClientId;
    }

    std::string NetworkSession::GetStatusText() const
    {
        const char *mode = "Offline";
        if (m_mode == NetworkMode::Host)
            mode = "Host";
        else if (m_mode == NetworkMode::Client)
            mode = "Client";

        const char *phase = "None";
        if (m_phase == NetworkPhase::Start)
            phase = "Start";
        else if (m_phase == NetworkPhase::Lobby)
            phase = "Lobby";
        else if (m_phase == NetworkPhase::Match)
            phase = "Match";

        std::string status = std::string(mode) + " / " + phase + " / players: " + std::to_string(m_players.size());
        if (m_transport == NetworkTransport::Relay)
            status += m_relayLobbyCode != 0 ? " / relay: " + std::to_string(m_relayLobbyCode) : " / relay: connecting";
        if (!m_lastNetworkError.empty())
            status += " / " + m_lastNetworkError;
        return status;
    }

    bool NetworkSession::StartMatch(const std::string &_scenePath, float _durationSeconds)
    {
        if (!IsHost() || _scenePath.empty())
            return false;

        ++m_phaseSerial;
        m_phase = NetworkPhase::Match;
        m_matchScenePath = _scenePath;
        m_matchDurationSeconds = std::max(1.0f, _durationSeconds);
        m_matchRemainingSeconds = m_matchDurationSeconds;
        m_transformStates.clear();
        m_inputStates.clear();
        m_rigidbodyStates.clear();
        m_combatStates.clear();
        m_gameStates.clear();
        m_gameActions.clear();

        BroadcastMessage("START|" + m_matchScenePath + "|" + FormatFloat(m_matchDurationSeconds) + "|" + std::to_string(m_phaseSerial));
        m_app.LoadScene(m_matchScenePath);
        return true;
    }

    void NetworkSession::ReturnToLobby()
    {
        if (m_mode == NetworkMode::Offline)
            return;

        if (IsHost()) ++m_phaseSerial;
        m_phase = NetworkPhase::Lobby;
        m_matchRemainingSeconds = 0.0f;
        m_transformStates.clear();
        m_inputStates.clear();
        m_rigidbodyStates.clear();
        m_combatStates.clear();
        m_gameStates.clear();
        m_gameActions.clear();

        if (m_mode == NetworkMode::Host)
            BroadcastMessage("LOBBY|" + m_lobbyScenePath + "|" + std::to_string(m_phaseSerial));

        LoadLobbyScene();
    }

    void NetworkSession::PublishTransform(const std::string &_key, const Vector3 &_position, const Vector3 &_rotation)
    {
        if (_key.empty())
            return;

        m_transformStates[_key] = NetworkTransformState{ .position = _position, .rotation = _rotation, .receivedTime = m_timeSeconds };

        const std::string message =
            "STATE|" + _key + "|" +
            FormatFloat(_position.x) + "|" + FormatFloat(_position.y) + "|" + FormatFloat(_position.z) + "|" +
            FormatFloat(_rotation.x) + "|" + FormatFloat(_rotation.y) + "|" + FormatFloat(_rotation.z);

        if (m_mode == NetworkMode::Host)
            BroadcastMessage(message);
        else if (m_mode == NetworkMode::Client && m_localClientId != 0)
            SendMessageToServer(message);
    }

    bool NetworkSession::TryGetTransform(const std::string &_key, NetworkTransformState &_outState) const
    {
        const auto it = m_transformStates.find(_key);
        if (it == m_transformStates.end())
            return false;

        _outState = it->second;
        return true;
    }

    void NetworkSession::PublishInput(const std::string &_key, const NetworkInputState &_state)
    {
        if (_key.empty())
            return;

        NetworkInputState state = _state;
        state.receivedTime = m_timeSeconds;
        m_inputStates[_key] = state;

        const std::string message =
            "INPUT|" + _key + "|" +
            FormatFloat(state.throttle) + "|" +
            FormatFloat(state.steer) + "|" +
            FormatFloat(state.lookYaw) + "|" +
            FormatFloat(state.lookPitch) + "|" +
            (state.jump ? "1" : "0") + "|" +
            (state.firePrimary ? "1" : "0") + "|" +
            (state.fireSecondary ? "1" : "0");

        if (m_mode == NetworkMode::Host)
            BroadcastMessage(message);
        else if (m_mode == NetworkMode::Client && m_localClientId != 0)
            SendMessageToServer(message);
    }

    void NetworkSession::PublishInput(const std::string &_key, float _throttle, float _steer)
    {
        NetworkInputState state = {};
        state.throttle = _throttle;
        state.steer = _steer;
        PublishInput(_key, state);
    }

    bool NetworkSession::TryGetInput(const std::string &_key, NetworkInputState &_outState) const
    {
        const auto it = m_inputStates.find(_key);
        if (it == m_inputStates.end())
            return false;

        _outState = it->second;
        return true;
    }

    void NetworkSession::PublishRigidbody(
        const std::string &_key,
        const Vector3 &_position,
        const Vector3 &_rotation,
        const Vector3 &_linearVelocity,
        const Vector3 &_angularVelocity)
    {
        if (_key.empty())
            return;

        NetworkRigidbodyState state{};
        state.position = _position;
        state.rotation = _rotation;
        state.linearVelocity = _linearVelocity;
        state.angularVelocity = _angularVelocity;
        state.receivedTime = m_timeSeconds;
        m_rigidbodyStates[_key] = state;

        const std::string message =
            "RBSTATE|" + _key + "|" +
            FormatFloat(_position.x) + "|" + FormatFloat(_position.y) + "|" + FormatFloat(_position.z) + "|" +
            FormatFloat(_rotation.x) + "|" + FormatFloat(_rotation.y) + "|" + FormatFloat(_rotation.z) + "|" +
            FormatFloat(_linearVelocity.x) + "|" + FormatFloat(_linearVelocity.y) + "|" + FormatFloat(_linearVelocity.z) + "|" +
            FormatFloat(_angularVelocity.x) + "|" + FormatFloat(_angularVelocity.y) + "|" + FormatFloat(_angularVelocity.z);

        if (m_mode == NetworkMode::Host)
            BroadcastMessage(message);
    }

    bool NetworkSession::TryGetRigidbody(const std::string &_key, NetworkRigidbodyState &_outState) const
    {
        const auto it = m_rigidbodyStates.find(_key);
        if (it == m_rigidbodyStates.end())
            return false;

        _outState = it->second;
        return true;
    }

    void NetworkSession::PublishCombat(const std::string &_key, const NetworkCombatState &_state)
    {
        if (_key.empty())
            return;

        NetworkCombatState state = _state;
        state.receivedTime = m_timeSeconds;
        m_combatStates[_key] = state;

        const std::string message =
            "COMBAT|" + _key + "|" +
            std::to_string(state.health) + "|" +
            std::to_string(state.maxHealth) + "|" +
            std::to_string(state.kills) + "|" +
            std::to_string(state.deaths) + "|" +
            (state.alive ? "1" : "0") + "|" +
            FormatFloat(state.respawnSecondsRemaining) + "|" +
            FormatFloat(state.damageFlash);

        if (m_mode == NetworkMode::Host)
            BroadcastMessage(message);
    }

    bool NetworkSession::TryGetCombat(const std::string &_key, NetworkCombatState &_outState) const
    {
        const auto it = m_combatStates.find(_key);
        if (it == m_combatStates.end())
            return false;

        _outState = it->second;
        return true;
    }

    void NetworkSession::PublishGameState(const std::string &_key, const std::string &_value)
    {
        if (_key.empty() || !IsHost())
            return;

        const std::string key = SanitizeToken(_key);
        const std::string value = SanitizeToken(_value);
        m_gameStates[key] = value;
        BroadcastMessage("GAMESTATE|" + key + "|" + value);
    }

    bool NetworkSession::TryGetGameState(const std::string &_key, std::string &_outValue) const
    {
        const auto it = m_gameStates.find(_key);
        if (it == m_gameStates.end())
            return false;

        _outValue = it->second;
        return true;
    }

    void NetworkSession::SendGameAction(const std::string &_action, const std::string &_payload)
    {
        if (_action.empty() || IsOffline())
            return;

        const std::string action = SanitizeToken(_action);
        const std::string payload = SanitizeToken(_payload);
        if (IsHost())
        {
            m_gameActions.push_back(NetworkGameAction{
                .senderClientId = m_localClientId,
                .action = action,
                .payload = payload });
            return;
        }

        if (m_localClientId != 0)
            SendMessageToServer("GAMEACTION|" + action + "|" + payload);
    }

    std::vector<NetworkGameAction> NetworkSession::ConsumeGameActions()
    {
        std::vector<NetworkGameAction> actions = {};
        actions.swap(m_gameActions);
        return actions;
    }

    NetworkPlayer* NetworkSession::FindPlayer(NetworkClientId _id)
    {
        for (NetworkPlayer &player : m_players)
        {
            if (player.id == _id)
                return &player;
        }

        return nullptr;
    }

    const NetworkPlayer* NetworkSession::FindPlayer(NetworkClientId _id) const
    {
        for (const NetworkPlayer &player : m_players)
        {
            if (player.id == _id)
                return &player;
        }

        return nullptr;
    }

    void NetworkSession::AddOrUpdatePlayer(const NetworkPlayer &_player)
    {
        if (NetworkPlayer *existing = FindPlayer(_player.id))
        {
            *existing = _player;
            return;
        }

        m_players.push_back(_player);
        std::sort(
            m_players.begin(),
            m_players.end(),
            [](const NetworkPlayer &_a, const NetworkPlayer &_b)
            {
                return _a.id < _b.id;
            });
    }

    void NetworkSession::LoadLobbyScene()
    {
        if (!m_lobbyScenePath.empty())
            m_app.LoadScene(m_lobbyScenePath);
    }

    void NetworkSession::HandlePacket(const std::string &_message, const std::string &_peerKey)
    {
        if (_message.rfind("@RELAY_CREATED|", 0) == 0)
        {
            m_relayLobbyCode = ParseNumber<std::uint32_t>(_message.substr(15), 0);
            m_phase = NetworkPhase::Lobby;
            m_lastNetworkError.clear();
            Debug::Log("Relay lobby created with code %06u.", m_relayLobbyCode);
            LoadLobbyScene();
            return;
        }
        if (_message.rfind("@RELAY_JOINED|", 0) == 0)
        {
            m_relayLobbyCode = ParseNumber<std::uint32_t>(_message.substr(14), m_relayLobbyCode);
            m_lastServerPacket = m_timeSeconds;
            m_lastNetworkError.clear();
            SendMessageToServer(HelloMessage(m_playerName, m_lobbyScenePath));
            return;
        }
        if (_message.rfind("@RELAY_ERROR|", 0) == 0)
        {
            const std::vector<std::string> errorParts = Split(_message, '|');
            const int errorCode = errorParts.size() >= 3u ? ParseNumber(errorParts[2], 0) : 0;
            const char *messages[] = {"Relay error", "Bad relay request", "Relay protocol mismatch", "Lobby not found", "Lobby full", "Relay authorization failed", "Relay rate limit reached", "Relay server full", "Relay packet too large", "Relay internal error"};
            m_lastNetworkError = messages[std::clamp(errorCode, 0, 9)];
            Debug::Warning("%s.", m_lastNetworkError.c_str());
            Disconnect();
            return;
        }
        if (_message == "@RELAY_CLOSED")
        {
            m_lastNetworkError = "The host left or the relay lobby closed";
            Disconnect();
            return;
        }

        const std::vector<std::string> parts = Split(_message, '|');
        if (parts.empty())
            return;

        const std::string &type = parts[0];
        if (m_mode == NetworkMode::Client)
        {
            const bool fromHost = m_transport == NetworkTransport::Relay ? _peerKey == "relay:1" :
                                                                          m_impl->link->IsServer(_peerKey);
            if (!fromHost)
                return;
            m_lastServerPacket = m_timeSeconds;
        }
        if (m_mode == NetworkMode::Host)
        {
            bool known = false;
            for (const auto& [id, peer] : m_impl->clientPeerKeys) if (peer == _peerKey) known = true;
            if (!known && type != "HELLO") return;
            if (known && type != "BYE" &&
                (m_transport == NetworkTransport::Direct || m_peerLastPacket.contains(_peerKey) || type == "PING"))
                m_peerLastPacket[_peerKey] = m_timeSeconds;
        }

        if (m_mode == NetworkMode::Host)
        {
            if (type == "HELLO" && parts.size() >= 2u)
            {
                const std::size_t capacity = m_transport == NetworkTransport::Relay ? m_relayCapacity : 4u;
                NetworkClientId clientId = 0;
                for (const auto &entry : m_impl->clientPeerKeys)
                {
                    if (entry.second == _peerKey)
                    {
                        clientId = entry.first;
                        break;
                    }
                }

                if (clientId == 0)
                {
                    if (m_players.size() >= capacity)
                    {
                        m_impl->SendToPeer(_peerKey, "REJECT|Lobby_full");
                        return;
                    }
                    clientId = m_nextClientId++;
                    m_impl->clientPeerKeys[clientId] = _peerKey;
                }
                // Older relay clients already use relay-side keepalives.
                if (m_transport == NetworkTransport::Direct ||
                    (parts.size() >= 4u && parts[3] == heartbeatCapability))
                    m_peerLastPacket[_peerKey] = m_timeSeconds;

                AddOrUpdatePlayer(NetworkPlayer{ .id = clientId, .name = parts[1], .ready = true, .host = false, .connected = true });
                Debug::Log(
                    "Network client %u ('%s') joined; lobby now has %zu/%zu players.",
                    static_cast<unsigned int>(clientId),
                    parts[1].c_str(),
                    m_players.size(),
                    capacity);

                m_impl->SendToPeer(_peerKey, "WELCOME|" + std::to_string(clientId) + "|" + m_lobbyScenePath);
                BroadcastPlayers();
                if (m_phase == NetworkPhase::Match)
                    BroadcastMessage("START|" + m_matchScenePath + "|" + FormatFloat(m_matchRemainingSeconds) + "|" + std::to_string(m_phaseSerial));
            }
            else if (type == "STATE" && parts.size() >= 8u)
            {
                NetworkTransformState state{};
                state.position = Vector3(ParseNumber(parts[2], 0.0f), ParseNumber(parts[3], 0.0f), ParseNumber(parts[4], 0.0f));
                state.rotation = Vector3(ParseNumber(parts[5], 0.0f), ParseNumber(parts[6], 0.0f), ParseNumber(parts[7], 0.0f));
                state.receivedTime = m_timeSeconds;
                m_transformStates[parts[1]] = state;
                BroadcastMessage(_message);
            }
            else if (type == "INPUT" && parts.size() >= 4u)
            {
                NetworkInputState state{};
                state.throttle = ParseNumber(parts[2], 0.0f);
                state.steer = ParseNumber(parts[3], 0.0f);
                if (parts.size() >= 8u)
                {
                    state.lookYaw = ParseNumber(parts[4], 0.0f);
                    state.lookPitch = ParseNumber(parts[5], 0.0f);
                    state.jump = ParseNumber<int>(parts[6], 0) != 0;
                    state.firePrimary = ParseNumber<int>(parts[7], 0) != 0;
                    if (parts.size() >= 9u)
                        state.fireSecondary = ParseNumber<int>(parts[8], 0) != 0;
                }
                state.receivedTime = m_timeSeconds;
                m_inputStates[parts[1]] = state;
                BroadcastMessage(
                    "INPUT|" + parts[1] + "|" +
                    FormatFloat(state.throttle) + "|" +
                    FormatFloat(state.steer) + "|" +
                    FormatFloat(state.lookYaw) + "|" +
                    FormatFloat(state.lookPitch) + "|" +
                    (state.jump ? "1" : "0") + "|" +
                    (state.firePrimary ? "1" : "0") + "|" +
                    (state.fireSecondary ? "1" : "0"));
            }
            else if (type == "COMBAT" && parts.size() >= 9u)
            {
                NetworkCombatState state{};
                state.health = ParseNumber(parts[2], 100);
                state.maxHealth = ParseNumber(parts[3], 100);
                state.kills = ParseNumber(parts[4], 0);
                state.deaths = ParseNumber(parts[5], 0);
                state.alive = ParseNumber<int>(parts[6], 1) != 0;
                state.respawnSecondsRemaining = ParseNumber(parts[7], 0.0f);
                state.damageFlash = ParseNumber(parts[8], 0.0f);
                state.receivedTime = m_timeSeconds;
                m_combatStates[parts[1]] = state;
                BroadcastMessage(_message);
            }
            else if (type == "GAMEACTION" && parts.size() >= 2u)
            {
                NetworkClientId senderClientId = 0;
                for (const auto &entry : m_impl->clientPeerKeys)
                {
                    if (entry.second == _peerKey)
                    {
                        senderClientId = entry.first;
                        break;
                    }
                }

                if (senderClientId != 0)
                {
                    m_gameActions.push_back(NetworkGameAction{
                        .senderClientId = senderClientId,
                        .action = parts[1],
                        .payload = parts.size() >= 3u ? parts[2] : "" });
                }
            }
            else if (type == "BYE")
            {
                NetworkClientId departingId = 0;
                for (const auto &entry : m_impl->clientPeerKeys)
                {
                    if (entry.second == _peerKey)
                    {
                        departingId = entry.first;
                        break;
                    }
                }
                if (departingId != 0)
                {
                    if (const auto *player = FindPlayer(departingId))
                        RememberDeparture(*player);
                    m_players.erase(
                        std::remove_if(
                            m_players.begin(),
                            m_players.end(),
                            [&](const NetworkPlayer &player) { return player.id == departingId; }),
                        m_players.end());
                    m_impl->clientPeerKeys.erase(departingId);
                    m_impl->link->Forget(_peerKey);
                    m_peerLastPacket.erase(_peerKey);
                    BroadcastPlayers();
                }
            }

            return;
        }

        if (m_mode == NetworkMode::Client)
        {
            if (type == "WELCOME" && parts.size() >= 3u)
            {
                if (m_localClientId != 0) return;
                m_localClientId = ParseNumber<NetworkClientId>(parts[1], 0);
                m_lobbyScenePath = parts[2];
                m_phase = NetworkPhase::Lobby;
                Debug::Log(
                    "Joined network session as client %u.",
                    static_cast<unsigned int>(m_localClientId));
                LoadLobbyScene();
            }
            else if (type == "PLAYERS" && parts.size() >= 2u)
            {
                const auto serial = parts.size() >= 3u ? ParseNumber<std::uint64_t>(parts[2], 0) : 0;
                if ((serial && serial <= m_rosterSerial) || (!serial && m_rosterSerial))
                    return;
                m_rosterSerial = serial;
                auto previous = std::move(m_players);
                m_players.clear();
                const std::vector<std::string> playerRows = Split(parts[1], ';');
                for (const std::string &row : playerRows)
                {
                    if (row.empty())
                        continue;

                    const std::vector<std::string> fields = Split(row, ',');
                    if (fields.size() < 5u)
                        continue;

                    AddOrUpdatePlayer(NetworkPlayer{
                        .id = ParseNumber<NetworkClientId>(fields[0], 0),
                        .name = fields[1],
                        .ready = ParseNumber<int>(fields[2], 0) != 0,
                        .host = ParseNumber<int>(fields[3], 0) != 0,
                        .connected = ParseNumber<int>(fields[4], 1) != 0 });
                }
                for (const auto &player : previous)
                    if (player.connected && !FindPlayer(player.id))
                        RememberDeparture(player);

                if (m_localClientId && FindPlayer(m_localClientId))
                    m_sawLocalRosterEntry = true;
                else if (serial && m_sawLocalRosterEntry)
                {
                    m_lastNetworkError = "You lost connection to the host";
                    Disconnect();
                }
            }
            else if (type == "START" && parts.size() >= 3u)
            {
                if (m_localClientId == 0) return;
                // A serial distinguishes retransmission from an intentional restart of
                // the same scene, even if a client missed the intervening lobby.
                const auto serial = parts.size() >= 4u ? ParseNumber<std::uint64_t>(parts[3], 0) : 0;
                if (serial != 0)
                {
                    if (serial <= m_phaseSerial) return;
                    m_phaseSerial = serial;
                }
                else if (m_phase == NetworkPhase::Match && m_matchScenePath == parts[1]) return;
                m_phase = NetworkPhase::Match;
                m_matchScenePath = parts[1];
                m_matchRemainingSeconds = ParseNumber(parts[2], 60.0f);
                m_transformStates.clear();
                m_inputStates.clear();
                m_rigidbodyStates.clear();
                m_combatStates.clear();
                m_gameStates.clear();
                m_gameActions.clear();
                m_app.LoadScene(m_matchScenePath);
            }
            else if (type == "LOBBY" && parts.size() >= 2u)
            {
                if (m_localClientId == 0) return;
                const auto serial = parts.size() >= 3u ? ParseNumber<std::uint64_t>(parts[2], 0) : 0;
                if (serial != 0)
                {
                    if (serial <= m_phaseSerial) return;
                    m_phaseSerial = serial;
                }
                else if (m_phase == NetworkPhase::Lobby) return;
                m_lobbyScenePath = parts[1];
                m_phase = NetworkPhase::Lobby;
                m_transformStates.clear();
                m_inputStates.clear();
                m_rigidbodyStates.clear();
                m_combatStates.clear();
                m_gameStates.clear();
                m_gameActions.clear();
                LoadLobbyScene();
            }
            else if (type == "STATE" && parts.size() >= 8u)
            {
                NetworkTransformState state{};
                state.position = Vector3(ParseNumber(parts[2], 0.0f), ParseNumber(parts[3], 0.0f), ParseNumber(parts[4], 0.0f));
                state.rotation = Vector3(ParseNumber(parts[5], 0.0f), ParseNumber(parts[6], 0.0f), ParseNumber(parts[7], 0.0f));
                state.receivedTime = m_timeSeconds;
                m_transformStates[parts[1]] = state;
            }
            else if (type == "RBSTATE" && parts.size() >= 14u)
            {
                NetworkRigidbodyState state{};
                state.position = Vector3(ParseNumber(parts[2], 0.0f), ParseNumber(parts[3], 0.0f), ParseNumber(parts[4], 0.0f));
                state.rotation = Vector3(ParseNumber(parts[5], 0.0f), ParseNumber(parts[6], 0.0f), ParseNumber(parts[7], 0.0f));
                state.linearVelocity = Vector3(ParseNumber(parts[8], 0.0f), ParseNumber(parts[9], 0.0f), ParseNumber(parts[10], 0.0f));
                state.angularVelocity = Vector3(ParseNumber(parts[11], 0.0f), ParseNumber(parts[12], 0.0f), ParseNumber(parts[13], 0.0f));
                state.receivedTime = m_timeSeconds;
                m_rigidbodyStates[parts[1]] = state;
            }
            else if (type == "INPUT" && parts.size() >= 4u)
            {
                NetworkInputState state{};
                state.throttle = ParseNumber(parts[2], 0.0f);
                state.steer = ParseNumber(parts[3], 0.0f);
                if (parts.size() >= 8u)
                {
                    state.lookYaw = ParseNumber(parts[4], 0.0f);
                    state.lookPitch = ParseNumber(parts[5], 0.0f);
                    state.jump = ParseNumber<int>(parts[6], 0) != 0;
                    state.firePrimary = ParseNumber<int>(parts[7], 0) != 0;
                    if (parts.size() >= 9u)
                        state.fireSecondary = ParseNumber<int>(parts[8], 0) != 0;
                }
                state.receivedTime = m_timeSeconds;
                m_inputStates[parts[1]] = state;
            }
            else if (type == "GAMESTATE" && parts.size() >= 3u)
            {
                m_gameStates[parts[1]] = parts[2];
            }
            else if (type == "REJECT" || type == "CLOSED")
            {
                m_lastNetworkError = type == "REJECT" ? "Lobby full" : "Host closed the session";
                Disconnect();
            }
            else if (type == "COMBAT" && parts.size() >= 9u)
            {
                NetworkCombatState state{};
                state.health = ParseNumber(parts[2], 100);
                state.maxHealth = ParseNumber(parts[3], 100);
                state.kills = ParseNumber(parts[4], 0);
                state.deaths = ParseNumber(parts[5], 0);
                state.alive = ParseNumber<int>(parts[6], 1) != 0;
                state.respawnSecondsRemaining = ParseNumber(parts[7], 0.0f);
                state.damageFlash = ParseNumber(parts[8], 0.0f);
                state.receivedTime = m_timeSeconds;
                m_combatStates[parts[1]] = state;
            }
        }
    }

    void NetworkSession::RememberDeparture(const NetworkPlayer &_player)
    {
        // A single poll may receive a player's final datagrams and BYE together.
        // Nothing queued by that peer should outlive its roster entry.
        std::erase_if(m_gameActions, [&](const NetworkGameAction &action) {
            return action.senderClientId == _player.id;
        });
        if (m_departedPlayers.size() >= 32)
            m_departedPlayers.erase(m_departedPlayers.begin());
        m_departedPlayers.push_back(_player);
    }

    std::vector<NetworkPlayer> NetworkSession::ConsumeDepartedPlayers()
    {
        std::vector<NetworkPlayer> departures;
        departures.swap(m_departedPlayers);
        return departures;
    }

    void NetworkSession::BroadcastPlayers()
    {
        if (m_mode != NetworkMode::Host)
            return;

        std::string message = "PLAYERS|";
        for (const NetworkPlayer &player : m_players)
        {
            message += std::to_string(player.id) + "," +
                SanitizeToken(player.name) + "," +
                (player.ready ? "1" : "0") + "," +
                (player.host ? "1" : "0") + "," +
                (player.connected ? "1" : "0") + ";";
        }

        message += "|" + std::to_string(++m_rosterSerial);
        BroadcastMessage(message);
    }

    void NetworkSession::BroadcastMessage(const std::string &_message)
    {
        if (m_impl == nullptr || m_impl->link->Status() != LinkStatus::Ready)
            return;

        if (m_transport == NetworkTransport::Relay)
        {
            m_impl->SendRelayData(0, true, _message);
            return;
        }
        for (const auto &entry : m_impl->clientPeerKeys)
        {
            m_impl->link->Send(entry.second, _message);
        }
    }

    void NetworkSession::SendMessageToServer(const std::string &_message)
    {
        if (m_impl == nullptr || m_impl->link->Status() != LinkStatus::Ready)
            return;
        if (m_transport == NetworkTransport::Relay)
            m_impl->SendRelayData(1, false, _message);
        else
            m_impl->link->Send({}, _message);
    }
}
