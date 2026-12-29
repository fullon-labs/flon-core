#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace eosio { namespace interop {
inline constexpr std::string_view account_name_alphabet = "12345abcdefghijklmnopqrstuvwxyz";
inline constexpr size_t account_name_length = 12;

inline constexpr bool valid_account_prefix(std::string_view prefix) {
    return !prefix.empty() && prefix.size() < account_name_length &&
           prefix.find_first_not_of(account_name_alphabet) == std::string_view::npos;
}

inline std::string address_name_material(std::string_view source, std::string_view address) {
    if (source == "taproot") {
        // The 32-byte signed identity uniquely determines the Bech32m payload.
        // Network HRP, witness version and checksum are excluded from naming.
        constexpr std::string_view prefix = "taproot:";
        constexpr std::string_view hex = "0123456789abcdef";
        constexpr std::string_view bech32 = "qpzry9x8gf2tvdw0s3jn54khce6mua7l";
        if (address.substr(0, prefix.size()) != prefix || address.size() != prefix.size() + 64)
            return {};
        uint32_t buffer = 0;
        unsigned bits = 0;
        std::string payload;
        for (const auto c : address.substr(prefix.size())) {
            const auto value = hex.find(c);
            if (value == std::string_view::npos) return {};
            buffer = (buffer << 4) | static_cast<uint32_t>(value);
            bits += 4;
            if (bits >= 5) {
                bits -= 5;
                payload += bech32[(buffer >> bits) & 31];
            }
        }
        if (bits) payload += bech32[(buffer << (5 - bits)) & 31];
        return payload;
    }
    if (source == "btc") {
        if (address.substr(0, 6) == "bcrt1q")
            return address.size() == 44 ? std::string(address.substr(6, 32)) : std::string{};
        if (address.substr(0, 4) == "bc1q" || address.substr(0, 4) == "tb1q")
            return address.size() > 10 ? std::string(address.substr(4, address.size() - 10)) : std::string{};
        return address.empty() ? std::string{} : std::string(address.substr(1));
    }
    if (source == "tron" && !address.empty() && address.front() == 'T')
        address.remove_prefix(1);
    else if (address.substr(0, 2) == "0x" || address.substr(0, 2) == "0X")
        address.remove_prefix(2);
    else if (const auto separator = address.rfind(':'); separator != std::string_view::npos)
        address.remove_prefix(separator + 1);
    return std::string(address);
}

inline std::string account_name_material(std::string_view raw) {
    std::string result;
    for (const char c : raw) {
        const char lower = c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
        if (account_name_alphabet.find(lower) != std::string_view::npos)
            result += lower;
    }
    return result;
}

template<class Exists>
std::optional<std::string> available_account_window(std::string_view prefix, std::string_view material, Exists exists) {
    const size_t width = account_name_length - prefix.size();
    for (size_t i = 0; i + width <= material.size(); ++i) {
        auto candidate = std::string(prefix) + std::string(material.substr(i, width));
        if (!exists(candidate)) return candidate;
    }
    return std::nullopt;
}

// Premium and suffix names cannot be created by an arbitrary proxy owner.
// Availability must be rechecked on submit; a signed request is never renamed.
template<class Exists>
std::optional<std::string> available_preferred_account(const std::string& preferred, Exists exists) {
    if (preferred.size() != account_name_length ||
        preferred.find_first_not_of(account_name_alphabet) != std::string::npos || exists(preferred))
        return std::nullopt;
    return preferred;
}
}}
