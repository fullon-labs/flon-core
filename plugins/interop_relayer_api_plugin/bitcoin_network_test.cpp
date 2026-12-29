#include "bitcoin_network.hpp"
#include <cstdlib>

static void check(bool ok) { if (!ok) std::abort(); }

int main() {
   using namespace eosio::interop;
   bitcoin_networks main{"mainnet"}, reg{"regtest"}, both;
   check(add_bitcoin_network(both, "mainnet"));
   check(add_bitcoin_network(both, "regtest"));
   check(!add_bitcoin_network(both, "mainnet"));
   check(!add_bitcoin_network(both, "testnet"));
   check(!add_bitcoin_network(both, ""));
   const std::string payload(38, 'q');
   const auto local = "bcrt1q" + payload;
   check(!allows_bitcoin_address(main, local));
   check(allows_bitcoin_address(reg, local));
   check(allows_bitcoin_address(both, local));
   for (const auto& a : {"bc1q" + payload, std::string("1BoatSLRHtKNngkdXEeobR76b53LETtpyT"),
                         std::string("3J98t1WpEZ73CNmQviecrnyiWrnqRhWNLy")}) {
      check(allows_bitcoin_address(main, a));
      check(allows_bitcoin_address(both, a));
      check(!allows_bitcoin_address(reg, a));
   }
   for (const auto& a : {std::string{}, "bcrt1p" + payload, "tb1q" + payload, "bc1p" + payload,
                         local.substr(1), local + "q", local.substr(0,43) + "i", std::string(30,'0')})
      check(!allows_bitcoin_address(both, a));
}
