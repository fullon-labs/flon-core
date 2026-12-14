#include "fork_test_utilities.hpp"
#include <eosio/chain/quantum_authorization.hpp>
#include <boost/test/unit_test.hpp>

using namespace eosio::testing;
using namespace eosio::chain;
extern "C" int qsa_test_key(unsigned char, uint8_t *, uint8_t *);
extern "C" int qsa_test_sign(const uint8_t *, const uint8_t *, uint8_t *);

namespace {
const permission_level level{"alice"_n, "active"_n};
constexpr auto feature = builtin_protocol_feature_t::quantum_authorization;
struct keypair {
   qs_key pk;
   std::array<uint8_t, 4032> sk;
   explicit keypair(unsigned char n) { BOOST_REQUIRE_EQUAL(qsa_test_key(n, pk.data(), sk.data()), 0); }
};
void allow_feature(tester &t) {
   t.close();
   t.open(make_protocol_feature_set({{feature, {fc::time_point{}, true, true}}}));
}
signed_transaction make_tx(tester &t, name action_name, bytes data, unsigned expiry = 60) {
   signed_transaction tx;
   tx.actions.emplace_back(vector<permission_level>{level}, config::system_account_name, action_name,
                           std::move(data));
   t.set_transaction_headers(tx, expiry);
   return tx;
}
void prove(tester &t, signed_transaction &tx, const keypair &signer, uint64_t gen, uint64_t epoch,
           const std::optional<qs_key> &next = {}) {
   qs_claim c{level, 1, uint8_t(next.has_value()), gen, epoch, next};
   tx.transaction_extensions.emplace_back(qs_extension_id, fc::raw::pack(vector<qs_claim>{c}));
   auto digest = qs_digest(tx.sig_digest(t.get_chain_id()), c);
   fc::crypto::quantum_signature sig;
   sig.bytes.resize(3309);
   BOOST_REQUIRE_EQUAL(qsa_test_sign(signer.sk.data(), digest.to_uint8_span().data(), sig.bytes.data()), 0);
   tx.signatures.emplace_back(std::move(sig));
}
signed_transaction use(tester &t, const keypair &k, uint64_t epoch, unsigned expiry,
                       std::optional<qs_key> next = {}) {
   auto tx = make_tx(t, "reqauth"_n, fc::raw::pack(level.actor), expiry);
   prove(t, tx, k, 2, epoch, next);
   return tx;
}
void migrate(tester &t, const keypair &k, uint8_t policy, const std::optional<qs_key> &successor = {}) {
   qs_bind b{level, 0, 1, 0, k.pk, policy};
   auto bind = make_tx(t, "bindqs"_n, fc::raw::pack(b));
   auto old = t.get_private_key(level.actor, "active");
   bind.sign(old, t.get_chain_id());
   t.push_transaction(bind);
   auto cut = make_tx(t, "finalizeqs"_n, fc::raw::pack(qs_target{level, 1}));
   auto legacy_only = cut;
   legacy_only.sign(old, t.get_chain_id());
   BOOST_CHECK_THROW(t.push_transaction(legacy_only), fc::exception);
   prove(t, cut, k, 1, 0, successor);
   BOOST_CHECK_THROW(t.push_transaction(cut), fc::exception);
   cut.sign(old, t.get_chain_id());
   t.push_transaction(cut);
}
void setup(tester &t) {
   allow_feature(t);
   t.preactivate_protocol_features({*t.control->get_protocol_feature_manager().get_builtin_digest(feature)});
   t.produce_blocks(2);
   BOOST_REQUIRE(t.control->is_builtin_activated(feature));
   t.create_account(level.actor, config::system_account_name, false, false);
}
const quantum_permission_object &state(tester &t) {
   auto p = t.control->db().find<quantum_permission_object, by_qs_level>(level);
   BOOST_REQUIRE(p);
   return *p;
}
} // namespace

BOOST_AUTO_TEST_SUITE(quantum_authorization_tests)

BOOST_AUTO_TEST_CASE(qsa_fork_switch_and_fresh_block_replay) {
   keypair initial(1), left(2), right(3);
   tester a(setup_policy::full_except_do_not_transition_to_savanna);
   a.produce_block(); // commit the bios before reopening with custom restrictions
   BOOST_CHECK(!a.control->is_builtin_activated(feature));
   BOOST_CHECK(!builtin_protocol_feature_codenames.at(feature).subjective_restrictions.enabled);
   setup(a);
   // Before any binding, no key can authorize a quantum transaction.
   auto unbound = use(a, initial, 0, 60);
   BOOST_CHECK_THROW(a.push_transaction(unbound), fc::exception);
   a.create_accounts({"dan"_n, "sam"_n, "pam"_n});
   a.set_producers({"dan"_n, "sam"_n, "pam"_n});
   BOOST_REQUIRE(produce_until_transition(a, "dan"_n, "sam"_n, 200));
   migrate(a, initial, 1);
   auto reuse1 = use(a, initial, 0, 61), reuse2 = use(a, initial, 0, 62);
   a.push_transaction(reuse1);
   a.push_transaction(reuse2);
   auto wrong_level = reuse1;
   wrong_level.actions.front().authorization.front().permission = config::owner_name;
   BOOST_CHECK_THROW(a.push_transaction(wrong_level), fc::exception);
   auto malformed = reuse2;
   malformed.transaction_extensions.front().second.push_back(0);
   BOOST_CHECK_THROW(a.push_transaction(malformed), fc::exception);
   auto text_sig = reuse1.signatures.front().to_string();
   BOOST_CHECK(signature_type(text_sig) == reuse1.signatures.front());
   BOOST_CHECK_EQUAL(fc::raw::pack_size(reuse1.signatures.front()), 3312u); // variant + index + sig
   a.produce_block();
   tester b(setup_policy::none);
   allow_feature(b);
   push_blocks(a, b);
   auto rot_a = use(a, initial, 0, 63, left.pk);
   a.push_transaction(rot_a);
   auto stale = use(a, initial, 0, 64);
   BOOST_CHECK_THROW(a.push_transaction(stale), fc::exception);
   a.produce_block();
   auto rot_b = use(b, initial, 0, 63, right.pk);
   b.push_transaction(rot_b);
   a.push_block(b.produce_block());
   a.push_block(b.produce_block());
   BOOST_REQUIRE(a.head().id() == b.head().id());
   a.get_unapplied_transaction_queue().clear(); // explicitly retry detached signatures below
   BOOST_CHECK(state(a).key == right.pk);
   auto detached = use(a, left, 1, 65);
   BOOST_CHECK_THROW(a.push_transaction(detached), fc::exception);
   auto ok = use(a, right, 1, 66);
   a.push_transaction(ok);
   a.produce_block();
   tester fresh(setup_policy::none);
   allow_feature(fresh);
   push_blocks(a, fresh);
   BOOST_CHECK(fresh.head().id() == a.head().id());
   BOOST_CHECK(state(fresh).key == right.pk);
   BOOST_CHECK_EQUAL(state(fresh).generation, 2u);
   BOOST_CHECK_EQUAL(state(fresh).epoch, 1u);
   BOOST_CHECK_EQUAL(state(fresh).approval_generation, 1u);
   auto old = make_tx(fresh, "reqauth"_n, fc::raw::pack(level.actor));
   old.sign(fresh.get_private_key(level.actor, "active"), fresh.get_chain_id());
   BOOST_CHECK_THROW(fresh.push_transaction(old), fc::exception);
   auto ancestor = old;
   ancestor.signatures.clear();
   ancestor.actions.front().authorization.front().permission = config::owner_name;
   ancestor.sign(fresh.get_private_key(level.actor, "owner"), fresh.get_chain_id());
   BOOST_CHECK_THROW(fresh.push_transaction(ancestor), fc::exception);
}

BOOST_AUTO_TEST_CASE(qsa_mandatory_rotation) {
   tester a(setup_policy::full_except_do_not_transition_to_savanna);
   a.produce_block();
   setup(a);
   keypair first(1), second(2), third(3);
   migrate(a, first, 0, second.pk);
   // A good signature does not commit a rotation if a later action fails.
   auto failing = make_tx(a, "reqauth"_n, fc::raw::pack("bob"_n));
   prove(a, failing, second, 2, 1, third.pk);
   BOOST_CHECK_THROW(a.push_transaction(failing), fc::exception);
   BOOST_CHECK_EQUAL(state(a).epoch, 1u);
   BOOST_CHECK(state(a).key == second.pk);
   auto reuse = use(a, second, 1, 61);
   BOOST_CHECK_THROW(a.push_transaction(reuse), fc::exception);
   auto rotate = use(a, second, 1, 62, third.pk);
   a.push_transaction(rotate);
   BOOST_CHECK_EQUAL(state(a).epoch, 2u);
   BOOST_CHECK(state(a).key == third.pk);
   a.produce_blocks(5);
   const auto lib = a.last_irreversible_block_num();
   auto cfg = a.get_config();
   a.close();
   auto genesis = block_log::extract_genesis_state(cfg.blocks_dir);
   BOOST_REQUIRE(genesis);
   // Use only the irreversible log and index. No fork DB, snapshot, signer,
   // permission sidecar or previously initialized state accompanies them.
   fc::temp_directory clean;
   auto replay_cfg = tester::default_config(clean).first;
   std::filesystem::create_directories(replay_cfg.blocks_dir);
   for (auto file : {"blocks.log", "blocks.index"})
      std::filesystem::copy_file(cfg.blocks_dir / file, replay_cfg.blocks_dir / file);
   tester replay(replay_cfg, make_protocol_feature_set({{feature, {fc::time_point{}, true, true}}}),
                 *genesis);
   BOOST_CHECK_EQUAL(replay.head().block_num(), lib);
   BOOST_CHECK(state(replay).key == third.pk);
   BOOST_CHECK_EQUAL(state(replay).mode, 2);
   BOOST_CHECK_EQUAL(state(replay).epoch, 2u);
   BOOST_CHECK_EQUAL(state(replay).approval_generation, 1u);
}
BOOST_AUTO_TEST_SUITE_END()
