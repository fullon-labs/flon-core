#pragma once
#include <optional>
#include <string>

namespace eosio { namespace interop {
// Premium and suffix names cannot be created by an arbitrary proxy owner.
// Availability must be rechecked on submit; a signed request is never renamed.
template<class Exists>
std::optional<std::string> available_preferred_account(const std::string& preferred, Exists exists) {
    if (preferred.size() != 12 ||
        preferred.find_first_not_of("12345abcdefghijklmnopqrstuvwxyz") != std::string::npos || exists(preferred))
        return std::nullopt;
    return preferred;
}
}}
