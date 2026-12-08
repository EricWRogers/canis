#pragma once

#include <Canis/Network.hpp>

#include <charconv>
#include <functional>
#include <map>
#include <optional>
#include <string_view>
#include <type_traits>

namespace Canis
{
    struct EmptyNetworkRequest {};

    template<class T>
    struct NetworkRequest
    {
        static_assert(std::is_same_v<T, int> || std::is_same_v<T, EmptyNetworkRequest>);
        std::string_view name;

        std::string Encode(const T &_value = {}) const
        {
            if constexpr (std::is_same_v<T, EmptyNetworkRequest>)
                return {};
            else
                return std::to_string(_value);
        }

        static bool Decode(std::string_view _payload, T &_value)
        {
            if constexpr (std::is_same_v<T, EmptyNetworkRequest>)
                return _payload.empty();
            else
            {
                constexpr std::string_view spaces = " \t\r\n\f\v";
                const auto first = _payload.find_first_not_of(spaces);
                if (first == std::string_view::npos)
                    return false;
                _payload = _payload.substr(first, _payload.find_last_not_of(spaces) - first + 1);
                if (_payload.front() == '+')
                {
                    _payload.remove_prefix(1);
                    if (_payload.empty() || _payload.front() == '-')
                        return false;
                }
                const auto end = _payload.data() + _payload.size();
                const auto result = std::from_chars(_payload.data(), end, _value);
                return result.ec == std::errc{} && result.ptr == end;
            }
        }
    };

    template<class Context>
    class NetworkRequestRouter
    {
    public:
        template<class T, class Handler>
        bool Bind(NetworkRequest<T> _request, Handler _handler)
        {
            return m_handlers.try_emplace(std::string(_request.name),
                [_handler](Context &_context, NetworkClientId _sender, std::string_view _payload) {
                    T value{};
                    return NetworkRequest<T>::Decode(_payload, value) && std::invoke(_handler, _context, _sender, value);
                }).second;
        }

        // The sender comes from the session, after transport and sequence validation.
        std::optional<bool> Dispatch(Context &_context, NetworkClientId _sender, std::string_view _name,
                                     std::string_view _payload) const
        {
            const auto handler = m_handlers.find(_name);
            if (handler == m_handlers.end())
                return std::nullopt;
            return handler->second(_context, _sender, _payload);
        }

    private:
        using Handler = std::function<bool(Context &, NetworkClientId, std::string_view)>;
        std::map<std::string, Handler, std::less<>> m_handlers;
    };
}
