#include <Canis/NetworkStateStream.hpp>
#include <charconv>
#include <utility>

namespace Canis::NetworkStateStream
{
    namespace
    {
        std::uint64_t Hash(std::string_view _text)
        {
            std::uint64_t hash = 14695981039346656037ull;
            for (unsigned char c : _text)
            {
                hash ^= c;
                hash *= 1099511628211ull;
            }
            return hash;
        }
    }

    std::string_view TokenReader::Read()
    {
        const auto isSpace = [](char _character) {
            return _character == ' ' || (_character >= '\t' && _character <= '\r');
        };

        while (!m_remaining.empty() && isSpace(m_remaining.front()))
            m_remaining.remove_prefix(1);

        std::size_t length = 0;
        while (length < m_remaining.size() && !isSpace(m_remaining[length]))
            ++length;

        auto token = m_remaining.substr(0, length);
        m_remaining.remove_prefix(length);
        return token;
    }

    bool ReadSequence(std::string_view _text, std::uint64_t &_sequence)
    {
        if (_text.empty())
            return false;
        auto r = std::from_chars(_text.data(), _text.data() + _text.size(), _sequence);
        return r.ec == std::errc{} && r.ptr == _text.data() + _text.size();
    }
    std::string EncodeToken(std::string_view _text)
    {
        constexpr char digits[] = "0123456789abcdef";
        std::string out;
        out.reserve(_text.size() * 2);
        for (unsigned char c : _text)
        {
            out += digits[c >> 4];
            out += digits[c & 15];
        }
        return out;
    }
    bool DecodeToken(std::string_view _encoded, std::string &_text)
    {
        if (_encoded.size() % 2)
            return false;
        auto digit = [](char _c) {
            return _c >= '0' && _c <= '9' ? _c - '0' : _c >= 'a' && _c <= 'f' ? _c - 'a' + 10 : -1;
        };
        _text.clear();
        for (std::size_t i = 0; i < _encoded.size(); i += 2)
        {
            int a = digit(_encoded[i]), b = digit(_encoded[i + 1]);
            if (a < 0 || b < 0)
                return false;
            _text += char(a * 16 + b);
        }
        return true;
    }
    std::vector<std::string> Pack(std::uint64_t _revision, const std::string &_data)
    {
        if (!_revision || _data.empty() || _data.size() > maxBytes)
            return {};
        std::size_t count = (_data.size() + chunkBytes - 1) / chunkBytes;
        std::vector<std::string> out;
        auto checksum = Hash(_data);
        for (std::size_t i = 0; i < count; ++i)
            out.push_back("2 " + std::to_string(_revision) + " " + std::to_string(count) + " " +
                          std::to_string(i) + " " + std::to_string(_data.size()) + " " +
                          std::to_string(checksum) + " " +
                          EncodeToken(_data.substr(i * chunkBytes, chunkBytes)));
        return out;
    }
    std::size_t PacketCount(std::string_view _firstPacket, std::uint64_t _currentRevision) {
        TokenReader header(_firstPacket);
        std::uint64_t revision, count;
        if (header.Read() != "2" || !ReadSequence(header.Read(), revision) || revision <= _currentRevision ||
            !ReadSequence(header.Read(), count) || count > maxChunks || header.Read() != "0")
            return 0;
        return static_cast<std::size_t>(count);
    }

    bool Assembly::Accept(const std::string &_packet, std::uint64_t &_revision, std::string &_complete)
    {
        if (_packet.size() > 1100)
            return false;
        TokenReader packet(_packet);
        std::uint64_t revision;
        if (packet.Read() != "2" || !ReadSequence(packet.Read(), revision) || revision <= _revision ||
            revision < m_pendingRevision)
            return false;

        std::uint64_t count, index, size, checksum;
        if (!ReadSequence(packet.Read(), count) || !ReadSequence(packet.Read(), index) ||
            !ReadSequence(packet.Read(), size) || !ReadSequence(packet.Read(), checksum) || !size ||
            size > maxBytes || !count || count > maxChunks || count != (size + chunkBytes - 1) / chunkBytes ||
            index >= count)
            return false;

        const auto encoded = packet.Read();
        if (!packet.Read().empty())
            return false;
        std::string decoded;
        std::size_t expected = index + 1 == count ? size - index * chunkBytes : chunkBytes;
        if (encoded.size() != expected * 2 || !DecodeToken(encoded, decoded))
            return false;
        if (revision > m_pendingRevision)
        {
            m_pendingRevision = revision;
            m_checksum = checksum;
            m_bytes = size;
            m_chunks.assign(count, {});
        }
        if (checksum != m_checksum || size != m_bytes || count != m_chunks.size())
            return false;
        if (!m_chunks[index].empty() && m_chunks[index] != decoded)
            return false;
        m_chunks[index] = std::move(decoded);
        std::string result;
        for (auto &part : m_chunks)
        {
            if (part.empty())
                return false;
            result += part;
        }
        if (result.size() != m_bytes || Hash(result) != m_checksum)
            return false;
        _complete = std::move(result);
        _revision = revision;
        return true;
    }
}
