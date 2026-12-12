#pragma once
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
