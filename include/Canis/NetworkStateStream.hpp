#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Canis::NetworkStateStream
{
    inline constexpr std::size_t maxBytes = 65536;
    inline constexpr std::size_t chunkBytes = 480;
    inline constexpr std::size_t maxChunks = (maxBytes + chunkBytes - 1) / chunkBytes;

    class TokenReader
    {
    public:
        explicit TokenReader(std::string_view _packet) : m_remaining(_packet) {}
        std::string_view Read();

    private:
        std::string_view m_remaining;
    };

    bool ReadSequence(std::string_view _text, std::uint64_t &_sequence);
    std::string EncodeToken(std::string_view _text);
    bool DecodeToken(std::string_view _encoded, std::string &_text);

    // Split a revision into bounded packets for a datagram transport.
    std::vector<std::string> Pack(std::uint64_t _revision, const std::string &_data);

    // Number of packets required for a newer revision, or zero for stale or malformed headers.
    std::size_t PacketCount(std::string_view _firstPacket, std::uint64_t _currentRevision);

    class Assembly
    {
    public:
        // Updates the caller's revision only after receiving and validating every packet.
        bool Accept(const std::string &_packet, std::uint64_t &_revision, std::string &_complete);

    private:
        std::uint64_t m_pendingRevision = 0;
        std::uint64_t m_checksum = 0;
        std::size_t m_bytes = 0;
        std::vector<std::string> m_chunks;
    };
}
