#pragma once
#include <set>
#include <string>
#include <string_view>

namespace eosio::interop {
using bitcoin_networks = std::set<std::string>;

inline bool add_bitcoin_network(bitcoin_networks& networks, const std::string& network) {
   return (network == "mainnet" || network == "regtest") && networks.insert(network).second;
}

// Format and network only. The contract verifies the checksum and key binding.
inline bool allows_bitcoin_address(const bitcoin_networks& networks, std::string_view address) {
   constexpr auto charset = "qpzry9x8gf2tvdw0s3jn54khce6mua7l";
   if (address.substr(0, 6) == "bcrt1q")
      return networks.count("regtest") && address.size() == 44 &&
             address.find_first_not_of(charset, 6) == std::string_view::npos;
   if (!networks.count("mainnet")) return false;
   if (address.substr(0, 4) == "bc1q")
      return address.size() == 42 && address.find_first_not_of(charset, 4) == std::string_view::npos;
   return address.size() >= 26 && address.size() <= 35 &&
          (address.front() == '1' || address.front() == '3') &&
          address.find_first_not_of("123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz")
             == std::string_view::npos;
}
}
