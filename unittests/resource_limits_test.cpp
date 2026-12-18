
// TODO: fix me
#include <algorithm>

#include <eosio/chain/config.hpp>
#include <eosio/chain/global_property_object.hpp>
#include <eosio/chain/genesis_state.hpp>
#include <eosio/chain/resource_limits.hpp>
#include <eosio/chain/resource_limits_private.hpp>
#include <eosio/chain/config.hpp>
#include <eosio/testing/chainbase_fixture.hpp>
#include <eosio/testing/tester.hpp>

#include <boost/test/unit_test.hpp>

using namespace eosio::chain::resource_limits;
using namespace eosio::testing;
using namespace eosio::chain;

class resource_limits_fixture: private chainbase_fixture<1024*1024>, public resource_limits_manager
{
   public:
      resource_limits_fixture()
      :chainbase_fixture()
      ,resource_limits_manager(*chainbase_fixture::_db, [](bool) { return nullptr; })
      {
         static_cast<chain_config_v0&>(chain_config) = genesis_state{}.initial_configuration;
         add_indices();
         chainbase_fixture::_db->add_index<global_property_multi_index>();
         chainbase_fixture::_db->create<global_property_object>([&](auto& gpo) {
            gpo.configuration = chain_config;
         });
         initialize_database(chain_config);
      }

      ~resource_limits_fixture() {}

      chainbase::database::session start_session() {
         return chainbase_fixture::_db->start_undo_session(true);
      }

      auto& db() {
         return *chainbase_fixture::_db;
      }

      eosio::chain::chain_config chain_config;

};

constexpr uint64_t expected_elastic_iterations(uint64_t from, uint64_t to, uint64_t rate_num, uint64_t rate_den ) {
   uint64_t result = 0;
   uint64_t cur = from;

   while((from < to && cur < to) || (from > to && cur > to)) {
      cur = cur * rate_num / rate_den;
      result += 1;
   }

   return result;
}


constexpr uint64_t expected_exponential_average_iterations( uint64_t from, uint64_t to, uint64_t value, uint64_t window_size ) {
   uint64_t result = 0;
   uint64_t cur = from;

   while((from < to && cur < to) || (from > to && cur > to)) {
      cur = cur * (uint64_t)(window_size - 1) / (uint64_t)(window_size);
      cur += value / (uint64_t)(window_size);
      result += 1;
   }

   return result;
}

BOOST_AUTO_TEST_SUITE(resource_limits_test)

   BOOST_FIXTURE_TEST_CASE(gas_fee_totals_track_actual_transaction_usage, resource_limits_fixture) try {
      const account_name account(42);
      initialize_account(account, false);
      set_account_limits(account, std::numeric_limits<uint64_t>::max(), false, false);

      transaction_res_usage res_usage(account);
      std::optional<account_gas_trace> gas_trace;
      res_usage.set_res_usage(100, 300);
      add_transaction_usage(res_usage, gas_trace, false);

      const uint64_t expected = res_usage.net_gas + res_usage.cpu_gas;
      BOOST_REQUIRE(expected > 0);
      BOOST_REQUIRE_EQUAL(get_total_gas_consumed(), expected);
      BOOST_REQUIRE_EQUAL(get_total_gas_value_flon(), expected);
   } FC_LOG_AND_RETHROW()

   BOOST_FIXTURE_TEST_CASE(gas_fee_totals_track_ram_usage, resource_limits_fixture) try {
      const account_name account(43);
      initialize_account(account, false);
      set_account_limits(account, std::numeric_limits<uint64_t>::max(), false, false);

      std::optional<account_gas_trace> gas_trace;
      add_ram_usage(account, 1024, gas_trace, false);

      BOOST_REQUIRE(gas_trace.has_value());
      BOOST_REQUIRE(gas_trace->used_gas > 0);
      BOOST_REQUIRE_EQUAL(get_total_gas_consumed(), gas_trace->used_gas);
      BOOST_REQUIRE_EQUAL(get_total_gas_value_flon(), gas_trace->used_gas);
   } FC_LOG_AND_RETHROW()

   BOOST_FIXTURE_TEST_CASE(refundable_ram_preserves_fee_watermark, resource_limits_fixture) try {
      const account_name owner(44);
      initialize_account(owner, false);
      constexpr uint64_t initial = 1000000000;
      set_account_limits(owner, initial, false, false);
      auto balance = [&]() {
         uint64_t gas = 0;
         bool unlimited = false;
         get_account_limits(owner, gas, unlimited);
         BOOST_REQUIRE(!unlimited);
         return gas;
      };
      std::optional<account_gas_trace> trace;
      auto change = [&](int64_t bytes, ram_fee_policy policy) {
         add_ram_usage(owner, bytes, trace, false, policy);
         BOOST_REQUIRE(trace.has_value());
      };
      const auto baseline = get_total_ram_usage();
      change(1024, ram_fee_policy::legacy);
      const auto watermark = get_total_gas_value_flon();
      BOOST_REQUIRE_GT(watermark, 0u);
      BOOST_CHECK_EQUAL(balance(), initial - watermark);
      // A pre-activation allocation may be released after activation.
      change(-1024, ram_fee_policy::refundable);
      BOOST_CHECK_EQUAL(balance(), initial);
      BOOST_CHECK_EQUAL(get_total_gas_value_flon(), watermark);
      for (int i = 0; i < 3; ++i) {
         change(1024, ram_fee_policy::refundable);
         BOOST_CHECK_EQUAL(balance(), initial - watermark);
         BOOST_CHECK_EQUAL(get_total_gas_consumed(), watermark);
         BOOST_CHECK_EQUAL(get_total_gas_value_flon(), watermark);
         change(-1024, ram_fee_policy::refundable);
         BOOST_CHECK_EQUAL(balance(), initial);
         BOOST_CHECK_EQUAL(get_total_ram_usage(), baseline);
         BOOST_CHECK_EQUAL(get_account_ram_usage(owner), 0);
      }
      {
         auto session = start_session();
         change(1024, ram_fee_policy::refundable);
         session.undo();
      }
      BOOST_CHECK_EQUAL(balance(), initial);
      BOOST_CHECK_EQUAL(get_total_ram_usage(), baseline);
      transaction_res_usage usage(owner);
      usage.set_res_usage(100, 300);
      add_transaction_usage(usage, trace, false);
      const auto fees = usage.net_gas + usage.cpu_gas;
      BOOST_REQUIRE_GT(fees, 0u);
      BOOST_CHECK_EQUAL(get_total_gas_consumed(), watermark + fees);
      BOOST_CHECK_EQUAL(get_total_gas_value_flon(), watermark + fees);
   } FC_LOG_AND_RETHROW()

   BOOST_AUTO_TEST_CASE(refundable_ram_feature_boundary) try {
      tester chain(setup_policy::preactivate_feature_and_boot);
      const auto feature = builtin_protocol_feature_t::refundable_ram_gas;
      const auto digest = chain.control->get_protocol_feature_manager().get_builtin_digest(feature);
      BOOST_REQUIRE(digest.has_value());
      BOOST_CHECK_EQUAL(digest->str(), "2fbec526f12e0877ffd9c5ed852f409ce7895d99191b4ffade4060f5f0603b14");
      BOOST_REQUIRE(!chain.control->is_builtin_activated(feature));
      chain.preactivate_builtin_protocol_features({builtin_protocol_feature_t::gas_fee_totals});
      chain.produce_blocks(2);
      BOOST_REQUIRE(chain.control->is_builtin_activated(builtin_protocol_feature_t::gas_fee_totals));
      BOOST_REQUIRE(!chain.control->is_builtin_activated(feature));
      chain.preactivate_builtin_protocol_features({feature});
      BOOST_CHECK(!chain.control->is_builtin_activated(feature));
      chain.produce_blocks(2);
      BOOST_CHECK(chain.control->is_builtin_activated(feature));
   } FC_LOG_AND_RETHROW()

   BOOST_AUTO_TEST_CASE(refundable_ram_transaction_conservation) try {
      tester chain;
      const auto owner = "feeaccount"_n;
      chain.create_account(owner);
      chain.produce_block();
      BOOST_REQUIRE(chain.control->is_builtin_activated(builtin_protocol_feature_t::refundable_ram_gas));
      auto& limits = chain.control->get_mutable_resource_limits_manager();
      constexpr uint64_t initial = 1000000000;
      limits.set_account_limits(owner, initial, false, false);
      const auto before = limits.get_total_gas_value_flon();
      const auto consumed = limits.get_total_gas_consumed();
      const auto ram = limits.get_account_ram_usage(owner);
      uint64_t fees = 0;
      auto apply = [&](const auto& operation) {
         signed_transaction tx;
         tx.actions.emplace_back(std::vector<permission_level>{{owner, config::active_name}}, operation);
         chain.set_transaction_headers(tx);
         tx.sign(chain.get_private_key(owner, "active"), chain.control->get_chain_id());
         auto trace = chain.push_transaction(tx);
         BOOST_REQUIRE_EQUAL(trace->receipt->status, transaction_receipt::executed);
         fees += trace->res_usage.cpu_gas + trace->res_usage.net_gas;
         BOOST_CHECK_EQUAL(limits.get_total_gas_value_flon() - before, fees);
         BOOST_CHECK_EQUAL(limits.get_total_gas_consumed() - consumed, fees);
         chain.produce_block();
      };
      apply(updateauth{owner, "audit"_n, config::active_name, authority(chain.get_public_key(owner,"active"))});
      BOOST_CHECK_GT(limits.get_account_ram_usage(owner), ram);
      apply(deleteauth{owner, "audit"_n});
      BOOST_CHECK_EQUAL(limits.get_account_ram_usage(owner), ram);
      uint64_t remaining = 0;
      bool unlimited = false;
      limits.get_account_limits(owner, remaining, unlimited);
      BOOST_REQUIRE_GT(fees, 0u);
      BOOST_CHECK_EQUAL(initial - remaining, fees);
   } FC_LOG_AND_RETHROW()

   BOOST_FIXTURE_TEST_CASE(trx_usage_test, resource_limits_fixture) try {

      auto& db = this->db();
      const account_name account(1);
      initialize_account(account, false);
      uint64_t gas = 0;
      bool is_unlimited = false;
      get_account_limits(account, gas, is_unlimited);
      BOOST_REQUIRE_EQUAL(gas, 0ULL);
      BOOST_REQUIRE_EQUAL(is_unlimited, true);

      BOOST_REQUIRE_EQUAL(gas, 0ULL);

      transaction_res_usage res_usage(account);
      std::optional<account_gas_trace> gas_trace;

      res_usage.set_res_usage(100, 300);
      res_usage.set_gas_usage(100 * config::default_gas_per_net_kb, 300 * config::default_gas_per_cpu_ms);
      add_transaction_usage(res_usage, gas_trace, false);

      BOOST_REQUIRE_EQUAL(res_usage.payer, account);
      BOOST_REQUIRE_EQUAL(res_usage.net_usage, 100ULL);
      BOOST_REQUIRE_EQUAL(res_usage.cpu_usage, 300ULL);
      BOOST_REQUIRE_EQUAL(res_usage.net_gas, 0ULL);
      BOOST_REQUIRE_EQUAL(res_usage.cpu_gas, 0ULL);

      const auto& usage_obj = db.get<resource_usage_object, by_owner>( account );
      BOOST_REQUIRE_EQUAL(usage_obj.cpu_usage, res_usage.cpu_usage);
      BOOST_REQUIRE_EQUAL(usage_obj.net_usage, res_usage.net_usage);

      const auto& rls_obj = db.get<resource_limits_state_object>();
      idump((rls_obj));
      BOOST_REQUIRE_EQUAL(rls_obj.pending_cpu_usage, res_usage.cpu_usage);
      BOOST_REQUIRE_EQUAL(rls_obj.pending_net_usage, res_usage.net_usage);
      BOOST_REQUIRE_EQUAL(rls_obj.total_cpu_usage, res_usage.cpu_usage);
      BOOST_REQUIRE_EQUAL(rls_obj.total_net_usage, res_usage.net_usage);

      uint32_t block_num = 0;
      process_block_usage(block_num++);
      idump((rls_obj));

      res_usage.set_res_usage(std::numeric_limits<uint64_t>::max() - 100 + 1, 300);
      BOOST_CHECK_EXCEPTION( add_transaction_usage(res_usage, gas_trace, true),
         calc_overflow_exception, fc_exception_message_contains(
            "Overflow when adding(uint64) new net usage to existed of transaction payer") );

      res_usage.set_res_usage(100, std::numeric_limits<uint64_t>::max() - 300 + 1);
      BOOST_CHECK_EXCEPTION( add_transaction_usage(res_usage, gas_trace, true),
         calc_overflow_exception, fc_exception_message_contains(
            "Overflow when adding(uint64) new cpu usage to existed of transaction payer") );

      // set_account_limits(account, 10'000'000'000'000'000'000ull, false);
      // // process_account_limit_updates();

      // // relax from the starting state (congested) to the idle state as fast as possible
      // uint32_t iterations = 0;
      // while( get_virtual_block_cpu_limit() < desired_virtual_limit && iterations <= expected_relax_iterations ) {
      //    add_transaction_usage(account,0,0,iterations);
      //    process_block_usage(iterations++);
      // }

      // BOOST_REQUIRE_EQUAL(iterations, expected_relax_iterations);
      // BOOST_REQUIRE_EQUAL(get_virtual_block_cpu_limit(), desired_virtual_limit);

      // // push maximum resources to go from idle back to congested as fast as possible
      // while( get_virtual_block_cpu_limit() > config::default_max_block_cpu_usage
      //         && iterations <= expected_relax_iterations + expected_contract_iterations ) {
      //    add_transaction_usage(account, config::default_max_block_cpu_usage, 0, iterations);
      //    process_block_usage(iterations++);
      // }

      // BOOST_REQUIRE_EQUAL(iterations, expected_relax_iterations + expected_contract_iterations);
      // BOOST_REQUIRE_EQUAL(get_virtual_block_cpu_limit(), config::default_max_block_cpu_usage);
   } FC_LOG_AND_RETHROW();

   #if 0
   /**
    * Test to make sure that the elastic limits for blocks relax and contract as expected
    */
   BOOST_FIXTURE_TEST_CASE(elastic_net_relax_contract, resource_limits_fixture) try {
      const uint64_t desired_virtual_limit = config::default_max_block_net_usage * config::maximum_elastic_resource_multiplier;
      const uint64_t expected_relax_iterations = expected_elastic_iterations( config::default_max_block_net_usage, desired_virtual_limit, 1000, 999 );

      // this is enough iterations for the average to reach/exceed the target (triggering congestion handling) and then the iterations to contract down to the min
      // subtracting 1 for the iteration that pulls double duty as reaching/exceeding the target and starting congestion handling
      const uint64_t expected_contract_iterations =
              expected_exponential_average_iterations(0, EOS_PERCENT(config::default_max_block_net_usage, config::default_target_block_net_usage_pct), config::default_max_block_net_usage, config::block_size_average_window_ms / config::block_interval_ms ) +
              expected_elastic_iterations( desired_virtual_limit, config::default_max_block_net_usage, 99, 100 ) - 1;

      const account_name account(1);
      initialize_account(account, false);
      set_account_limits(account, -1, -1, -1, false);
      process_account_limit_updates();

      // relax from the starting state (congested) to the idle state as fast as possible
      uint32_t iterations = 0;
      while( get_virtual_block_net_limit() < desired_virtual_limit && iterations <= expected_relax_iterations ) {
         add_transaction_usage(account,0,0,iterations);
         process_block_usage(iterations++);
      }

      BOOST_REQUIRE_EQUAL(iterations, expected_relax_iterations);
      BOOST_REQUIRE_EQUAL(get_virtual_block_net_limit(), desired_virtual_limit);

      // push maximum resources to go from idle back to congested as fast as possible
      while( get_virtual_block_net_limit() > config::default_max_block_net_usage
              && iterations <= expected_relax_iterations + expected_contract_iterations ) {
         add_transaction_usage(account,0, config::default_max_block_net_usage, iterations);
         process_block_usage(iterations++);
      }

      BOOST_REQUIRE_EQUAL(iterations, expected_relax_iterations + expected_contract_iterations);
      BOOST_REQUIRE_EQUAL(get_virtual_block_net_limit(), config::default_max_block_net_usage);
   } FC_LOG_AND_RETHROW();

   /**
    * create 12 accounts with different weights, verify that the capacities are as expected and that usage properly enforces them
    */
   BOOST_FIXTURE_TEST_CASE(weighted_capacity_cpu, resource_limits_fixture) try {
      const vector<int64_t> weights = { 1, 3, 9, 234, 511, 672, 800, 1213, 4242, 77777, 888888, 999999 };
      const uint128_t total = std::accumulate(std::begin(weights), std::end(weights), 0LL);
      vector<int64_t> expected_limits;
      std::transform(std::begin(weights), std::end(weights), std::back_inserter(expected_limits), [total](const auto& v){
         uint128_t value = v;
         uint128_t account_cpu_usage_window = config::account_cpu_usage_average_window_ms / config::block_interval_ms;
         return (account_cpu_usage_window * config::default_max_block_cpu_usage * value) / total;
      });

      for (size_t idx = 0; idx < weights.size(); ++idx) {
         const account_name account(idx + 100);
         initialize_account(account, false);
         set_account_limits(account, -1, -1, weights[idx], false);
      }

      process_account_limit_updates();

      for (size_t idx = 0; idx < weights.size(); ++idx) {
         const account_name account(idx + 100);
         BOOST_CHECK_EQUAL(get_account_cpu_limit(account).first, expected_limits.at(idx));

         {  // use the expected limit, should succeed ... roll it back
            auto s = start_session();
            if (expected_limits.at(idx) <= config::default_max_block_cpu_usage) {
               add_transaction_usage(account, expected_limits.at(idx), 0, 0);
            } else {
               BOOST_REQUIRE_THROW(add_transaction_usage(account, expected_limits.at(idx), 0, 0), block_resource_exhausted);
            }
            s.undo();
         }

         // use too much, and expect failure;
         BOOST_REQUIRE_THROW(add_transaction_usage(account, expected_limits.at(idx) + 1, 0, 0), tx_cpu_usage_exceeded);
      }
   } FC_LOG_AND_RETHROW();

   /**
    * create 12 accounts with different weights, verify that the capacities are as expected and that usage properly enforces them
    */
   BOOST_FIXTURE_TEST_CASE(weighted_capacity_net, resource_limits_fixture) try {
      const vector<int64_t> weights = { 1, 3, 9, 234, 511, 672, 800, 1213, 4242, 77777, 888888, 999999 };
      const uint128_t total = std::accumulate(std::begin(weights), std::end(weights), 0LL);
      vector<int64_t> expected_limits;
      std::transform(std::begin(weights), std::end(weights), std::back_inserter(expected_limits), [total](const auto& v){
         uint128_t value = v;
         uint128_t account_net_usage_average_window = config::account_net_usage_average_window_ms / config::block_interval_ms;
         return (account_net_usage_average_window * config::default_max_block_net_usage * value) / total;
      });

      for (size_t idx = 0; idx < weights.size(); idx++) {
         const account_name account(idx + 100);
         initialize_account(account, false);
         set_account_limits(account, -1, weights.at(idx), -1, false);
      }

      process_account_limit_updates();

      for (size_t idx = 0; idx < weights.size(); idx++) {
         const account_name account(idx + 100);
         BOOST_CHECK_EQUAL(get_account_net_limit(account).first, expected_limits.at(idx));

         {  // use the expected limit, should succeed ... roll it back
            auto s = start_session();
            if (expected_limits.at(idx) <= config::default_max_block_net_usage) {
               add_transaction_usage(account, 0, expected_limits.at(idx), 0);
            } else {
               BOOST_REQUIRE_THROW(add_transaction_usage(account, 0, expected_limits.at(idx), 0), block_resource_exhausted);
            }
            s.undo();
         }

         // use too much, and expect failure;
         BOOST_REQUIRE_THROW(add_transaction_usage(account, 0, expected_limits.at(idx) + 1, 0), tx_net_usage_exceeded);
      }
   } FC_LOG_AND_RETHROW();

   BOOST_FIXTURE_TEST_CASE(enforce_block_limits_cpu, resource_limits_fixture) try {
      const account_name account(1);
      initialize_account(account, false);
      set_account_limits(account, -1, -1, -1, false);
      process_account_limit_updates();

      const uint64_t increment = 1000;
      const uint64_t expected_iterations = config::default_max_block_cpu_usage / increment;

      for (uint64_t idx = 0; idx < expected_iterations; idx++) {
         add_transaction_usage(account, increment, 0, 0);
      }

      BOOST_REQUIRE_THROW(add_transaction_usage(account, increment, 0, 0), block_resource_exhausted);

   } FC_LOG_AND_RETHROW();

   BOOST_FIXTURE_TEST_CASE(enforce_block_limits_net, resource_limits_fixture) try {
      const account_name account(1);
      initialize_account(account, false);
      set_account_limits(account, -1, -1, -1, false);
      process_account_limit_updates();

      const uint64_t increment = 1000;
      const uint64_t expected_iterations = config::default_max_block_net_usage / increment;

      for (uint64_t idx = 0; idx < expected_iterations; idx++) {
         add_transaction_usage(account, 0, increment, 0);
      }

      BOOST_REQUIRE_THROW(add_transaction_usage(account, 0, increment, 0), block_resource_exhausted);

   } FC_LOG_AND_RETHROW();

   BOOST_FIXTURE_TEST_CASE(enforce_account_ram_limit, resource_limits_fixture) try {
      const uint64_t limit = 1000;
      const uint64_t increment = 77;
      const uint64_t expected_iterations = (limit + increment - 1 ) / increment;


      const account_name account(1);
      initialize_account(account, false);
      set_account_limits(account, limit, -1, -1, false);
      process_account_limit_updates();

      for (uint64_t idx = 0; idx < expected_iterations - 1; idx++) {
         add_pending_ram_usage(account, increment);
         verify_account_ram_usage(account);
      }

      add_pending_ram_usage(account, increment);
      BOOST_REQUIRE_THROW(verify_account_ram_usage(account), ram_usage_exceeded);
   } FC_LOG_AND_RETHROW();

   BOOST_FIXTURE_TEST_CASE(enforce_account_ram_limit_underflow, resource_limits_fixture) try {
      const account_name account(1);
      initialize_account(account, false);
      set_account_limits(account, 100, -1, -1, false);
      verify_account_ram_usage(account);
      process_account_limit_updates();
      BOOST_REQUIRE_THROW(add_pending_ram_usage(account, -101), transaction_exception);

   } FC_LOG_AND_RETHROW();

   BOOST_FIXTURE_TEST_CASE(enforce_account_ram_limit_overflow, resource_limits_fixture) try {
      const account_name account(1);
      initialize_account(account, false);
      set_account_limits(account, UINT64_MAX, -1, -1, false);
      verify_account_ram_usage(account);
      process_account_limit_updates();
      add_pending_ram_usage(account, UINT64_MAX/2);
      verify_account_ram_usage(account);
      add_pending_ram_usage(account, UINT64_MAX/2);
      verify_account_ram_usage(account);
      BOOST_REQUIRE_THROW(add_pending_ram_usage(account, 2), transaction_exception);

   } FC_LOG_AND_RETHROW();

   BOOST_FIXTURE_TEST_CASE(enforce_account_ram_commitment, resource_limits_fixture) try {
      const int64_t limit = 1000;
      const int64_t commit = 600;
      const int64_t increment = 77;
      const int64_t expected_iterations = (limit - commit + increment - 1 ) / increment;


      const account_name account(1);
      initialize_account(account, false);
      set_account_limits(account, limit, -1, -1, false);
      process_account_limit_updates();
      add_pending_ram_usage(account, commit);
      verify_account_ram_usage(account);

      for (int idx = 0; idx < expected_iterations - 1; idx++) {
         set_account_limits(account, limit - increment * idx, -1, -1, false);
         verify_account_ram_usage(account);
         process_account_limit_updates();
      }

      set_account_limits(account, limit - increment * expected_iterations, -1, -1, false);
      BOOST_REQUIRE_THROW(verify_account_ram_usage(account), ram_usage_exceeded);
   } FC_LOG_AND_RETHROW();


   BOOST_FIXTURE_TEST_CASE(sanity_check, resource_limits_fixture) try {
      int64_t  total_staked_tokens = 1'000'000'000'0000ll;
      int64_t  user_stake = 1'0000ll;
      uint64_t max_block_cpu = 200'000.; // us;
      uint64_t blocks_per_day = 2*60*60*24;
      uint64_t total_cpu_per_period = max_block_cpu * blocks_per_day;

      double congested_cpu_time_per_period = (double(total_cpu_per_period) * user_stake) / total_staked_tokens;
      wdump((congested_cpu_time_per_period));
      double uncongested_cpu_time_per_period = congested_cpu_time_per_period * config::maximum_elastic_resource_multiplier;
      wdump((uncongested_cpu_time_per_period));

      initialize_account( "dan"_n, false );
      initialize_account( "everyone"_n, false );
      set_account_limits( "dan"_n, 0, 0, user_stake, false );
      set_account_limits( "everyone"_n, 0, 0, (total_staked_tokens - user_stake), false );
      process_account_limit_updates();

      // dan cannot consume more than 34 us per day
      BOOST_REQUIRE_THROW( add_transaction_usage( {"dan"_n}, 35, 0, 1 ), tx_cpu_usage_exceeded );

      // Ensure CPU usage is 0 by "waiting" for one day's worth of blocks to pass.
      add_transaction_usage( {"dan"_n}, 0, 0, 1 + blocks_per_day );

      // But dan should be able to consume up to 34 us per day.
      add_transaction_usage( {"dan"_n}, 34, 0, 2 + blocks_per_day );
   } FC_LOG_AND_RETHROW()

   /**
     * Test to make sure that get_account_net_limit_ex and get_account_cpu_limit_ex returns proper results, including
     * 1. the last updated timestamp is always same as the time slot on accumulator.
     * 2. when no timestamp is given, the current_used should be same as used.
     * 3. when timestamp is given, if it is earlier than last_usage_update_time, current_used is same as used,
     *    otherwise, current_used should be the decay value (will be 0 after 1 day)
    */
   BOOST_FIXTURE_TEST_CASE(get_account_net_limit_ex_and_get_account_cpu_limit_ex, resource_limits_fixture) try {

      const account_name cpu_test_account("cpuacc");
      const account_name net_test_account("netacc");
      constexpr uint32_t net_window = eosio::chain::config::account_net_usage_average_window_ms / eosio::chain::config::block_interval_ms;
      constexpr uint32_t cpu_window = eosio::chain::config::account_cpu_usage_average_window_ms / eosio::chain::config::block_interval_ms;

      constexpr int64_t unlimited = -1;

      using get_account_limit_ex_func = std::function<std::pair<account_resource_limit, bool>(const resource_limits_manager*, const account_name&, uint32_t, const std::optional<block_timestamp_type>&)>;
      auto test_get_account_limit_ex = [this](const account_name& test_account, const uint32_t window, get_account_limit_ex_func get_account_limit_ex)
      {
         constexpr uint32_t delta_slot = 100;
         constexpr uint32_t greylist_limit = config::maximum_elastic_resource_multiplier;
         const block_timestamp_type time_stamp_now(delta_slot + 1);
         BOOST_CHECK_LT(delta_slot, window);
         initialize_account(test_account, false);
         set_account_limits(test_account, unlimited, unlimited, unlimited, false);
         process_account_limit_updates();
         // unlimited
         {
            const auto ret_unlimited_wo_time_stamp = get_account_limit_ex(this, test_account, greylist_limit, {});
            const auto ret_unlimited_with_time_stamp = get_account_limit_ex(this, test_account, greylist_limit, time_stamp_now);
            BOOST_CHECK_EQUAL(ret_unlimited_wo_time_stamp.first.current_used, (int64_t) -1);
            BOOST_CHECK_EQUAL(ret_unlimited_with_time_stamp.first.current_used, (int64_t) -1);
            BOOST_CHECK_EQUAL(ret_unlimited_wo_time_stamp.first.last_usage_update_time.slot,
                              ret_unlimited_with_time_stamp.first.last_usage_update_time.slot);

         }
         const int64_t cpu_limit = 2048;
         const int64_t net_limit = 1024;
         set_account_limits(test_account, -1, net_limit, cpu_limit, false);
         process_account_limit_updates();
         // limited, with no usage, current time stamp
         {
            const auto ret_limited_init_wo_time_stamp =  get_account_limit_ex(this, test_account, greylist_limit, {});
            const auto ret_limited_init_with_time_stamp =  get_account_limit_ex(this, test_account, greylist_limit, time_stamp_now);
            BOOST_CHECK_EQUAL(ret_limited_init_wo_time_stamp.first.current_used, ret_limited_init_wo_time_stamp.first.used);
            BOOST_CHECK_EQUAL(ret_limited_init_wo_time_stamp.first.current_used, 0);
            BOOST_CHECK_EQUAL(ret_limited_init_with_time_stamp.first.current_used, ret_limited_init_with_time_stamp.first.used);
            BOOST_CHECK_EQUAL(ret_limited_init_with_time_stamp.first.current_used, 0);
            BOOST_CHECK_EQUAL(ret_limited_init_wo_time_stamp.first.last_usage_update_time.slot, 0u );
            BOOST_CHECK_EQUAL( ret_limited_init_with_time_stamp.first.last_usage_update_time.slot, 0u );
         }
         const uint32_t update_slot = time_stamp_now.slot - delta_slot;
         const int64_t cpu_usage = 100;
         const int64_t net_usage = 200;
         add_transaction_usage({test_account}, cpu_usage, net_usage, update_slot );
         // limited, with some usages, current time stamp
         {
            const auto ret_limited_1st_usg_wo_time_stamp =  get_account_limit_ex(this, test_account, greylist_limit, {});
            const auto ret_limited_1st_usg_with_time_stamp =  get_account_limit_ex(this, test_account, greylist_limit, time_stamp_now);
            BOOST_CHECK_EQUAL(ret_limited_1st_usg_wo_time_stamp.first.current_used, ret_limited_1st_usg_wo_time_stamp.first.used);
            BOOST_CHECK_LT(ret_limited_1st_usg_with_time_stamp.first.current_used, ret_limited_1st_usg_with_time_stamp.first.used);
            BOOST_CHECK_EQUAL(ret_limited_1st_usg_with_time_stamp.first.current_used,
                              ret_limited_1st_usg_with_time_stamp.first.used * (window - delta_slot) / window);
            BOOST_CHECK_EQUAL(ret_limited_1st_usg_wo_time_stamp.first.last_usage_update_time.slot, update_slot);
            BOOST_CHECK_EQUAL(ret_limited_1st_usg_with_time_stamp.first.last_usage_update_time.slot, update_slot);
         }
         // limited, with some usages, earlier time stamp
         const block_timestamp_type earlier_time_stamp(time_stamp_now.slot - delta_slot - 1);
         {
            const auto ret_limited_wo_time_stamp =  get_account_limit_ex(this, test_account, greylist_limit, {});
            const auto ret_limited_with_earlier_time_stamp =  get_account_limit_ex(this, test_account, greylist_limit, earlier_time_stamp);
            BOOST_CHECK_EQUAL(ret_limited_with_earlier_time_stamp.first.current_used, ret_limited_with_earlier_time_stamp.first.used);
            BOOST_CHECK_EQUAL(ret_limited_wo_time_stamp.first.current_used, ret_limited_wo_time_stamp.first.used );
            BOOST_CHECK_EQUAL(ret_limited_wo_time_stamp.first.last_usage_update_time.slot, update_slot);
            BOOST_CHECK_EQUAL(ret_limited_with_earlier_time_stamp.first.last_usage_update_time.slot, update_slot);
         }
      };
      test_get_account_limit_ex(net_test_account, net_window, &resource_limits_manager::get_account_net_limit_ex);
      test_get_account_limit_ex(cpu_test_account, cpu_window, &resource_limits_manager::get_account_cpu_limit_ex);

   } FC_LOG_AND_RETHROW()

   #endif
   BOOST_AUTO_TEST_SUITE_END()
