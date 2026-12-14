#include <eosio/chain/quantum_authorization.hpp>
#include <eosio/chain/apply_context.hpp>
#include <eosio/chain/authorization_manager.hpp>
#include <eosio/chain/controller.hpp>
#include <eosio/chain/transaction_context.hpp>

extern "C" int flon_qsa_verify_digest(const uint8_t *, const uint8_t *, const uint8_t *);

namespace eosio::chain {
namespace {
void require(bool ok, const char *why) {
   EOS_ASSERT(ok, transaction_exception, "${reason}", ("reason", why));
}
void advance(uint64_t &value) {
   require(value != UINT64_MAX, "quantum generation or epoch exhausted");
   ++value;
}
template <class T> void big_endian(digest_type::encoder &enc, T value) {
   for (unsigned i = sizeof(T); i; --i) {
      char octet = static_cast<char>(value >> (8 * (i - 1)));
      enc.write(&octet, 1);
   }
}
template <class T> T migration_args(apply_context &ctx) {
   const auto &tx = ctx.trx_context.packed_trx.get_signed_transaction();
   require(ctx.trx_context.is_input && !ctx.trx_context.is_transient() && ctx.get_sender().empty() &&
               tx.actions.size() == 1 && tx.context_free_actions.empty() && !tx.delay_sec.value,
           "migration requires one top-level input action");
   const auto &act = ctx.get_action();
   auto args = fc::raw::unpack<T>(act.data);
   require(fc::raw::pack(args) == act.data && act.authorization.size() == 1 &&
               act.authorization.front() == args.level,
           "migration requires exact canonical target and authorization");
   ctx.require_authorization(args.level.actor, args.level.permission);
   const auto &auth = ctx.control.get_authorization_manager().get_permission(args.level).auth;
   require(auth.threshold == 1 && auth.accounts.empty() && auth.waits.empty() && auth.keys.size() == 1 &&
               auth.keys.begin()->key.pubkey.index() < 2,
           "expected direct legacy K1/R1 authority");
   return args;
}
} // namespace

digest_type qs_digest(const digest_type &content, const qs_claim &c) {
   digest_type::encoder enc;
   constexpr char tag[] = "FLON-QS-SIG-v1";
   enc.write(tag, sizeof(tag) - 1);
   fc::raw::pack(enc, content);
   fc::raw::pack(enc, c.level);
   big_endian(enc, c.algorithm);
   big_endian(enc, c.action);
   big_endian(enc, c.generation);
   big_endian(enc, c.epoch);
   fc::raw::pack(enc, c.next);
   return enc.result();
}

flat_set<permission_level> verify_qs_claims(controller &ctl, chainbase::database &db,
                                            transaction_context &ctx, const signed_transaction &tx) {
   flat_set<permission_level> satisfied;
   if (tx.transaction_extensions.empty()) {
      for (const auto &s : tx.signatures)
         require(!s.quantum(), "ML-DSA signature without claims");
      return satisfied;
   }
   require(ctl.is_builtin_activated(builtin_protocol_feature_t::quantum_authorization) &&
               !ctx.is_read_only() && !tx.delay_sec.value && tx.transaction_extensions.size() == 1 &&
               tx.transaction_extensions.front().first == qs_extension_id,
           "unsupported quantum transaction");
   const auto &bytes = tx.transaction_extensions.front().second;
   fc::datastream<const char *> stream(bytes.data(), bytes.size());
   fc::unsigned_int count;
   fc::raw::unpack(stream, count);
   require(count.value && count.value <= 16, "invalid quantum claim count");
   std::vector<qs_claim> claims(count.value);
   for (auto &c : claims)
      fc::raw::unpack(stream, c);
   require(!stream.remaining() && fc::raw::pack(claims) == bytes, "noncanonical quantum extension");
   flat_set<permission_level> declared;
   for (const auto &a : tx.actions)
      declared.insert(a.authorization.begin(), a.authorization.end());
   auto content = tx.sig_digest(ctl.get_chain_id(), tx.context_free_data);
   unsigned i = 0;
   for (const auto &sig : tx.signatures) {
      const auto *s = sig.quantum();
      if (!s)
         continue;
      require(i < claims.size() && s->index == i && s->bytes.size() == 3309,
              "incorrect quantum signature index or size");
      const auto &c = claims[i];
      require((!i || claims[i - 1].level < c.level) && declared.count(c.level) && c.algorithm == 1 &&
                  c.action <= 1 && bool(c.next) == bool(c.action),
              "invalid quantum claim");
      const auto *row = db.find<quantum_permission_object, by_qs_level>(c.level);
      require(row && row->mode && row->generation == c.generation && row->epoch == c.epoch,
              "stale quantum permission");
      require(c.next ? *c.next != row->key : row->policy == 1, "quantum key policy violation");
      ctx.checktime();
      auto digest = qs_digest(content, c);
      require(flon_qsa_verify_digest(row->key.data(), reinterpret_cast<const uint8_t *>(digest.data()),
                                     s->bytes.data()),
              "invalid permission-bound ML-DSA signature");
      if (c.next)
         db.modify(*row, [&](auto &r) {
            advance(r.epoch);
            r.key = *c.next;
            r.last_rotated_at = ctl.pending_block_time();
         });
      ctx.verified_qs.insert(c.level);
      ++i;
   }
   require(i == claims.size(), "missing quantum signature");
   // Finalization still needs the old legacy authorization; ordinary claims do not.
   if (!(tx.actions.size() == 1 && tx.actions[0].account == config::system_account_name &&
         tx.actions[0].name == "finalizeqs"_n))
      satisfied = ctx.verified_qs;
   return satisfied;
}

void apply_eosio_bindqs(apply_context &ctx) {
   if (!ctx.control.is_builtin_activated(builtin_protocol_feature_t::quantum_authorization))
      return;
   auto a = migration_args<qs_bind>(ctx);
   require(ctx.trx_context.verified_qs.empty() && a.algorithm == 1 && !a.initial_epoch && a.policy <= 1,
           "invalid binding");
   const auto *row = ctx.db.find<quantum_permission_object, by_qs_level>(a.level);
   require(row ? (!row->mode && row->generation == a.expected_generation) : !a.expected_generation,
           "existing or stale binding");
   auto install = [&](auto &r) {
      advance(r.generation);
      r.mode = 1;
      r.policy = a.policy;
      r.key = a.key;
      r.epoch = 0;
      r.last_rotated_at = ctx.control.pending_block_time();
   };
   if (row)
      ctx.db.modify(*row, install);
   else {
      ctx.add_ram_usage(a.level.actor, 2024 + 2 * config::overhead_per_row_per_index_ram_bytes);
      ctx.db.create<quantum_permission_object>([&](auto &r) {
         r.level = a.level;
         install(r);
      });
   }
}
void apply_eosio_cancelqs(apply_context &ctx) {
   if (!ctx.control.is_builtin_activated(builtin_protocol_feature_t::quantum_authorization))
      return;
   auto a = migration_args<qs_target>(ctx);
   const auto *row = ctx.db.find<quantum_permission_object, by_qs_level>(a.level);
   require(ctx.trx_context.verified_qs.empty() && row && row->mode == 1 &&
               row->generation == a.expected_generation,
           "invalid cancellation");
   ctx.db.modify(*row, [](auto &r) {
      advance(r.generation);
      r.mode = 0;
      r.key = {};
      r.epoch = 0;
   });
}
void apply_eosio_finalizeqs(apply_context &ctx) {
   if (!ctx.control.is_builtin_activated(builtin_protocol_feature_t::quantum_authorization))
      return;
   auto a = migration_args<qs_target>(ctx);
   const auto *row = ctx.db.find<quantum_permission_object, by_qs_level>(a.level);
   require(row && row->mode == 1 && row->generation == a.expected_generation &&
               ctx.trx_context.verified_qs.count(a.level),
           "finalization requires both current legacy and quantum authority");
   ctx.db.modify(*row, [](auto &r) {
      advance(r.generation);
      r.mode = 2;
      advance(r.approval_generation);
   });
}
} // namespace eosio::chain
