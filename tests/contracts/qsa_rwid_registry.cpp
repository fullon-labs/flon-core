// Minimal initialized, empty registry for the ordinary wallet smoke test.
// The recovery-order E2E instead deploys the actual rwid.dao and rwid.owner.
#include <eosio/eosio.hpp>
#include <eosio/singleton.hpp>
using namespace eosio;
class [[eosio::contract("rwid.dao")]] registry : public contract {
public:
   using contract::contract;
   struct [[eosio::table("global")]] settings {
      uint64_t threshold, last_order;
      name owner;
   };
   [[eosio::action]] void init(uint64_t threshold, name owner) {
      require_auth(get_self());
      singleton<"global"_n, settings>(get_self(),get_self().value).set({threshold,0,owner},get_self());
   }
};
EOSIO_DISPATCH(registry,(init))
