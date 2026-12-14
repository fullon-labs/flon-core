#pragma once
#include <eosio/chain/transaction.hpp>
#include <eosio/chain/database_utils.hpp>
#include <eosio/chain/block_timestamp.hpp>
#include <eosio/chain/multi_index_includes.hpp>

namespace eosio::chain {
using qs_key = std::array<uint8_t, 1952>;
struct qs_claim {
   permission_level level;
   uint16_t algorithm = 1;
   uint8_t action = 0; // 0 reuse, 1 rotate
   uint64_t generation = 0, epoch = 0;
   std::optional<qs_key> next;
};
struct qs_bind {
   permission_level level;
   uint64_t expected_generation = 0;
   uint16_t algorithm = 1;
   uint64_t initial_epoch = 0;
   qs_key key{};
   uint8_t policy = 0; // 0 mandatory rotation, 1 allow reuse
};
struct qs_target {
   permission_level level;
   uint64_t expected_generation = 0;
};

class quantum_permission_object
    : public chainbase::object<quantum_permission_object_type, quantum_permission_object> {
   OBJECT_CTOR(quantum_permission_object)
   id_type id;
   permission_level level;
   uint64_t generation = 0, epoch = 0;
   uint8_t mode = 0, policy = 0; // mode: cancelled tombstone, transition, quantum only
   qs_key key{};
   block_timestamp_type last_rotated_at;
   uint64_t approval_generation = 0;
};
struct by_qs_level;
using quantum_permission_index = chainbase::shared_multi_index_container<
    quantum_permission_object,
    indexed_by<
        ordered_unique<tag<by_id>, member<quantum_permission_object, quantum_permission_object::id_type,
                                          &quantum_permission_object::id>>,
        ordered_unique<tag<by_qs_level>, member<quantum_permission_object, permission_level,
                                                &quantum_permission_object::level>>>>;

digest_type qs_digest(const digest_type &content, const qs_claim &);
class controller;
class transaction_context;
flat_set<permission_level> verify_qs_claims(controller &, chainbase::database &, transaction_context &,
                                            const signed_transaction &);
} // namespace eosio::chain
CHAINBASE_SET_INDEX_TYPE(eosio::chain::quantum_permission_object, eosio::chain::quantum_permission_index)
FC_REFLECT_TYPENAME(eosio::chain::qs_key)
FC_REFLECT(eosio::chain::qs_claim, (level)(algorithm)(action)(generation)(epoch)(next))
FC_REFLECT(eosio::chain::qs_bind, (level)(expected_generation)(algorithm)(initial_epoch)(key)(policy))
FC_REFLECT(eosio::chain::qs_target, (level)(expected_generation))
FC_REFLECT(eosio::chain::quantum_permission_object,
           (level)(generation)(epoch)(mode)(policy)(key)(last_rotated_at)(approval_generation))
