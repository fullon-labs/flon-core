#include <eosio/chain_api_plugin/chain_api_plugin.hpp>
#include <eosio/chain/exceptions.hpp>
#include <eosio/http_plugin/macros.hpp>
#include <fc/time.hpp>
#include <fc/io/json.hpp>
#include <eosio/chain/authorization_manager.hpp>
#include <eosio/chain/account_object.hpp>
#include <eosio/chain/contract_table_objects.hpp>

namespace eosio {

   static auto _chain_api_plugin = application::register_plugin<chain_api_plugin>();

using namespace eosio;

class chain_api_plugin_impl {
public:
   explicit chain_api_plugin_impl(controller& db)
      : db(db) {}

   controller& db;
};


chain_api_plugin::chain_api_plugin() = default;
chain_api_plugin::~chain_api_plugin() = default;

void chain_api_plugin::set_program_options(options_description&, options_description& cfg) {
   cfg.add_options()
      ("qsa-rwid-dao", bpo::value<std::string>(), "Authoritative RWID V1 recovery registry")
      ("qsa-rwid-code-hash", bpo::value<std::string>(), "Reviewed RWID DAO WASM SHA-256; a change blocks new QSA bindings");
}
void chain_api_plugin::plugin_initialize(const variables_map& opts) {
   if(opts.count("qsa-rwid-dao")) rwid_dao = opts.at("qsa-rwid-dao").as<std::string>();
   if(opts.count("qsa-rwid-code-hash")) rwid_code_hash = opts.at("qsa-rwid-code-hash").as<std::string>();
}

// Product policy only. All lookups run in one chain read context. The pinned
// V1 schema's only recovery target is active, authorized by its owner.
static const char* rwid_preflight(const chain::controller& ctl, chain::permission_level level,
                                  const std::string& registry, const std::string& hash) {
   using namespace chain;
   const auto& am = ctl.get_authorization_manager();
   am.get_permission(level);
   if(registry.empty() || hash.empty()) return "registry_unconfigured";
   name dao(registry);
   const auto& db = ctl.db();
   auto meta = db.find<account_metadata_object,by_name>(dao);
   if(!meta || meta->code_hash == digest_type{} || meta->code_hash.str()!=hash) return "registry_unverified";
   auto table = [&](name scope, name t) {
      return db.find<table_id_object,by_code_scope_table>(boost::make_tuple(dao,scope,t));
   };
   auto row = [&](name scope, name t, uint64_t key) -> const key_value_object* {
      auto tid = table(scope,t);
      return tid ? db.find<key_value_object,by_scope_primary>(boost::make_tuple(tid->id,key)) : nullptr;
   };
   // V1 global singleton: threshold, last_order_id, owner contract.
   auto global = row(dao,"global"_n,"global"_n.to_uint64_t());
   if(!global || global->value.size()!=24) return "registry_uninitialized";
   fc::datastream<const char*> stream(global->value.data(),global->value.size());
   uint64_t threshold, last_order; name owner;
   fc::raw::unpack(stream,threshold); fc::raw::unpack(stream,last_order); fc::raw::unpack(stream,owner);
   if(!threshold || threshold>100 || owner.empty() || !db.find<account_object,by_name>(owner)) return "registry_uninitialized";
   if(level.permission!=config::active_name && level.permission!=config::owner_name) return "clear";
   auto orders = table(dao,"recorders"_n);
   if(orders) {
      // acctstatus is the third secondary index (CDT low nibble = 2).
      auto idx = table(dao,name("recorders"_n.to_uint64_t() | 2));
      // The first secondary (accountidx) shares the primary table id.
      if(!idx || uint64_t(idx->count)*2!=orders->count) return "order_index_incomplete";
      uint128_t key = (uint128_t(level.actor.to_uint64_t())<<64) | "pending"_n.to_uint64_t();
      const auto& entries = db.get_index<index128_index,by_secondary>();
      auto it = entries.lower_bound(boost::make_tuple(idx->id,key));
      if(it!=entries.end() && it->t_id==idx->id && it->secondary_key==key) return "pending_recovery";
   }
   if(row(dao,"recauths"_n,level.actor.to_uint64_t()) || row(dao,"activeauths"_n,level.actor.to_uint64_t())
      || table(level.actor,"regauths"_n) || level.actor==owner || level.actor==dao) return "recovery_dependency";
   const auto& auth = am.get_permission({level.actor,config::owner_name}).auth;
   for(const auto& a:auth.accounts) if(a.permission.actor==owner) return "recovery_dependency";
   if(!auth.accounts.empty()) return "delegated_owner_unresolved";
   return "clear";
}

// Only want a simple 'Invalid transaction id' if unable to parse the body
template<>
chain_apis::read_only::get_transaction_status_params
parse_params<chain_apis::read_only::get_transaction_status_params, http_params_types::params_required>(const std::string& body) {
   if (body.empty()) {
      EOS_THROW(chain::invalid_http_request, "A Request body is required");
   }

   try {
      auto v = fc::json::from_string( body ).as<chain_apis::read_only::get_transaction_status_params>();
      if( v.id == transaction_id_type() ) throw false;
      return v;
   } catch( ... ) {
      EOS_THROW(chain::invalid_http_request, "Invalid transaction id");
   }
}

// if actions.data & actions.hex_data provided, use the hex_data since only currently support unexploded data
template<>
chain_apis::read_only::get_transaction_id_params
parse_params<chain_apis::read_only::get_transaction_id_params, http_params_types::params_required>(const std::string& body) {
   if (body.empty()) {
      EOS_THROW(chain::invalid_http_request, "A Request body is required");
   }

   try {
      fc::variant trx_var =  fc::json::from_string( body );
      if( trx_var.is_object() ) {
         fc::variant_object& vo = trx_var.get_object();
         if( vo.contains("actions") && vo["actions"].is_array() ) {
            fc::mutable_variant_object mvo{vo};
            fc::variants& action_variants = mvo["actions"].get_array();
            for( auto& action_v : action_variants ) {
               if( action_v.is_object() ) {
                 fc::variant_object& action_vo = action_v.get_object();
                  if( action_vo.contains( "data" ) && action_vo.contains( "hex_data" ) ) {
                     fc::mutable_variant_object maction_vo{action_vo};
                     maction_vo["data"] = maction_vo["hex_data"];
                     action_vo = maction_vo;
                     vo = mvo;
                  } else if( action_vo.contains( "data" ) ) {
                     if( !action_vo["data"].is_string() ) {
                        EOS_THROW(chain::invalid_http_request, "Request supports only un-exploded 'data' (hex form)");
                     }
                  }
               }
               else {
                  EOS_THROW(chain::invalid_http_request, "Transaction contains invalid or empty action");
               }
            }
         }
         else {
            EOS_THROW(chain::invalid_http_request, "Transaction actions are missing or invalid");
         }
      }
      else {
         EOS_THROW(chain::invalid_http_request, "Transaction object is missing or invalid");
      }
      auto trx = trx_var.as<chain_apis::read_only::get_transaction_id_params>();
      if( trx.id() == transaction().id() ) {
         EOS_THROW(chain::invalid_http_request, "Invalid transaction object");
      }
      return trx;
   } EOS_RETHROW_EXCEPTIONS(chain::invalid_http_request, "Invalid transaction");
}

#define CALL_WITH_400(api_name, category, api_handle, api_namespace, call_name, http_response_code, params_type) \
{std::string("/v1/" #api_name "/" #call_name), \
   api_category::category,\
   [api_handle](string&&, string&& body, url_response_callback&& cb) mutable { \
          auto deadline = api_handle.start(); \
          try { \
             auto params = parse_params<api_namespace::call_name ## _params, params_type>(body);\
             fc::variant result( api_handle.call_name( std::move(params), deadline ) ); \
             cb(http_response_code, std::move(result)); \
          } catch (...) { \
             http_plugin::handle_exception(#api_name, #call_name, body, cb); \
          } \
       }}

#define CHAIN_RO_CALL(call_name, http_response_code, params_type) CALL_WITH_400(chain, chain_ro, ro_api, chain_apis::read_only, call_name, http_response_code, params_type)
#define CHAIN_RW_CALL(call_name, http_response_code, params_type) CALL_WITH_400(chain, chain_rw, rw_api, chain_apis::read_write, call_name, http_response_code, params_type)
#define CHAIN_RO_CALL_POST(call_name, call_result, http_response_code, params_type) CALL_WITH_400_POST(chain, chain_ro, ro_api, chain_apis::read_only, call_name, call_result, http_response_code, params_type)
#define CHAIN_RO_CALL_ASYNC(call_name, call_result, http_response_code, params_type) CALL_ASYNC_WITH_400(chain, chain_ro, ro_api, chain_apis::read_only, call_name, call_result, http_response_code, params_type)
#define CHAIN_RW_CALL_ASYNC(call_name, call_result, http_response_code, params_type) CALL_ASYNC_WITH_400(chain, chain_rw, rw_api, chain_apis::read_write, call_name, call_result, http_response_code, params_type)

#define CHAIN_RO_CALL_WITH_400(call_name, http_response_code, params_type) CALL_WITH_400(chain, chain_ro, ro_api, chain_apis::read_only, call_name, http_response_code, params_type)

void chain_api_plugin::plugin_startup() {
   ilog( "starting chain_api_plugin" );
   my.reset(new chain_api_plugin_impl(app().get_plugin<chain_plugin>().chain()));
   auto& chain = app().get_plugin<chain_plugin>();
   auto& _http_plugin = app().get_plugin<http_plugin>();
   fc::microseconds max_response_time = _http_plugin.get_max_response_time();

   auto ro_api = chain.get_read_only_api(max_response_time);
   auto rw_api = chain.get_read_write_api(max_response_time);

   ro_api.set_shorten_abi_errors( !http_plugin::verbose_errors() );

   _http_plugin.add_api( {
      CALL_WITH_400(chain, node, ro_api, chain_apis::read_only, get_info, 200, http_params_types::no_params)
      }, appbase::exec_queue::read_only, appbase::priority::medium_high);
   _http_plugin.add_api({
      {"/v1/chain/qsa_rwid_preflight", api_category::chain_ro,
       [this](string&&, string&& body, url_response_callback&& cb) {
          try {
             auto level = parse_params<chain::permission_level,http_params_types::params_required>(body);
             const auto& ctl = my->db;
             auto reason = rwid_preflight(ctl,level,rwid_dao,rwid_code_hash);
             auto age = fc::time_point::now() - ctl.head().block_time();
             if(age > fc::seconds(30) || age < fc::seconds(-5)) reason="stale_head";
             cb(200,fc::mutable_variant_object("level",level)("chain_id",ctl.get_chain_id())
                ("head_block_id",ctl.head().id())("decision",reason));
          } catch(...) { http_plugin::handle_exception("chain","qsa_rwid_preflight",body,cb); }
       }},
      CHAIN_RO_CALL(get_activated_protocol_features, 200, http_params_types::possible_no_params),
      CHAIN_RO_CALL_POST(get_block, fc::variant, 200, http_params_types::params_required), // _POST because get_block() returns a lambda to be executed on the http thread pool
      CHAIN_RO_CALL(get_block_info, 200, http_params_types::params_required),
      CHAIN_RO_CALL(get_block_header_state, 200, http_params_types::params_required),
      CHAIN_RO_CALL_POST(get_account, chain_apis::read_only::get_account_results, 200, http_params_types::params_required),
      CHAIN_RO_CALL(get_code, 200, http_params_types::params_required),
      CHAIN_RO_CALL(get_code_hash, 200, http_params_types::params_required),
      CHAIN_RO_CALL(get_consensus_parameters, 200, http_params_types::no_params),
      CHAIN_RO_CALL(get_abi, 200, http_params_types::params_required),
      CHAIN_RO_CALL(get_raw_code_and_abi, 200, http_params_types::params_required),
      CHAIN_RO_CALL(get_raw_abi, 200, http_params_types::params_required),
      CHAIN_RO_CALL(get_finalizer_info, 200, http_params_types::no_params),
      CHAIN_RO_CALL_POST(get_table_rows, chain_apis::read_only::get_table_rows_result, 200, http_params_types::params_required),
      CHAIN_RO_CALL(get_table_by_scope, 200, http_params_types::params_required),
      CHAIN_RO_CALL(get_currency_balance, 200, http_params_types::params_required),
      CHAIN_RO_CALL(get_currency_stats, 200, http_params_types::params_required),
      CHAIN_RO_CALL(get_producers, 200, http_params_types::params_required),
      CHAIN_RO_CALL(get_producer_schedule, 200, http_params_types::no_params),
      CHAIN_RO_CALL(get_scheduled_transactions, 200, http_params_types::params_required),
      CHAIN_RO_CALL(abi_json_to_bin, 200, http_params_types::params_required),
      CHAIN_RO_CALL(abi_bin_to_json, 200, http_params_types::params_required),
      CHAIN_RO_CALL(get_required_keys, 200, http_params_types::params_required),
      CHAIN_RO_CALL(get_transaction_id, 200, http_params_types::params_required),
      // transaction related APIs will be posted to read_write queue after keys are recovered, they are safe to run in parallel until they post to the read_write queue
      CHAIN_RO_CALL_ASYNC(compute_transaction, chain_apis::read_only::compute_transaction_results, 200, http_params_types::params_required),
      CHAIN_RW_CALL_ASYNC(push_transaction, chain_apis::read_write::push_transaction_results, 202, http_params_types::params_required),
      CHAIN_RW_CALL_ASYNC(push_transactions, chain_apis::read_write::push_transactions_results, 202, http_params_types::params_required),
      CHAIN_RW_CALL_ASYNC(send_transaction, chain_apis::read_write::send_transaction_results, 202, http_params_types::params_required),
      CHAIN_RW_CALL_ASYNC(send_transaction2, chain_apis::read_write::send_transaction_results, 202, http_params_types::params_required)
   }, appbase::exec_queue::read_only);

   // Not safe to run in parallel with read-only transactions
   _http_plugin.add_api({
      CHAIN_RW_CALL_ASYNC(push_block, chain_apis::read_write::push_block_results, 202, http_params_types::params_required)
   }, appbase::exec_queue::read_write, appbase::priority::medium_low );

   if (chain.account_queries_enabled()) {
      _http_plugin.add_async_api({
         CHAIN_RO_CALL_WITH_400(get_accounts_by_authorizers, 200, http_params_types::params_required),
      });
   }

   _http_plugin.add_async_api({
      // chain_plugin send_read_only_transaction will post to read_exclusive queue
      CHAIN_RO_CALL_ASYNC(send_read_only_transaction, chain_apis::read_only::send_read_only_transaction_results, 200, http_params_types::params_required),
      CHAIN_RO_CALL_WITH_400(get_raw_block, 200, http_params_types::params_required),
      CHAIN_RO_CALL_WITH_400(get_block_header, 200, http_params_types::params_required)
   });

   if (chain.transaction_finality_status_enabled()) {
      _http_plugin.add_api({
         CHAIN_RO_CALL_WITH_400(get_transaction_status, 200, http_params_types::params_required),
      }, appbase::exec_queue::read_only);
   }
}

void chain_api_plugin::plugin_shutdown() {}

}
