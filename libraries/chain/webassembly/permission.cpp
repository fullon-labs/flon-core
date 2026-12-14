#include <eosio/chain/webassembly/interface.hpp>
#include <eosio/chain/quantum_authorization.hpp>
#include <eosio/chain/account_object.hpp>
#include <eosio/chain/authorization_manager.hpp>
#include <eosio/chain/transaction_context.hpp>
#include <eosio/chain/apply_context.hpp>

namespace eosio { namespace chain { namespace webassembly {
   uint64_t interface::get_approval_generation(account_name account, permission_name permission) const {
      auto q = context.db.find<quantum_permission_object, by_qs_level>(permission_level{account,permission});
      return q ? q->approval_generation : 0;
   }
   void unpack_provided_keys( flat_set<public_key_type>& keys, const char* pubkeys_data, uint32_t pubkeys_size ) {
      keys.clear();
      if( pubkeys_size == 0 ) return;

      keys = fc::raw::unpack<flat_set<public_key_type>>( pubkeys_data, pubkeys_size );
   }

   void unpack_provided_permissions( flat_set<permission_level>& permissions, const char* perms_data, uint32_t perms_size ) {
      permissions.clear();
      if( perms_size == 0 ) return;

      permissions = fc::raw::unpack<flat_set<permission_level>>( perms_data, perms_size );
   }

   bool interface::check_transaction_authorization( legacy_span<const char> trx_data,
                                                    legacy_span<const char> pubkeys_data,
                                                    legacy_span<const char> perms_data ) const {
      // Older msig code has no generation on votes: its permission assertions
      // are generation zero. Fail closed even before the contract is upgraded.
      if(context.get_receiver()==config::msig_account_name &&
         context.control.is_builtin_activated(builtin_protocol_feature_t::quantum_authorization)) {
         flat_set<permission_level> levels;
         unpack_provided_permissions(levels,perms_data.data(),perms_data.size());
         for(const auto& p:levels) if(get_approval_generation(p.actor,p.permission)) return false;
      }
      return check_msig_authorization(std::move(trx_data),std::move(pubkeys_data),std::move(perms_data));
   }

   bool interface::check_msig_authorization(legacy_span<const char> trx_data, legacy_span<const char> pubkeys_data,
                                             legacy_span<const char> perms_data) const {
      transaction trx = fc::raw::unpack<transaction>( trx_data.data(), trx_data.size() );

      flat_set<public_key_type> provided_keys;
      unpack_provided_keys( provided_keys, pubkeys_data.data(), pubkeys_data.size() );

      flat_set<permission_level> provided_permissions;
      unpack_provided_permissions( provided_permissions, perms_data.data(), perms_data.size() );

      const auto msig=context.get_receiver()==config::msig_account_name &&
                      context.get_action().account==config::msig_account_name &&
                      context.control.is_builtin_activated(builtin_protocol_feature_t::quantum_authorization);
      if(msig) {
         context.checked_msig_actions.clear();
         if(!trx.transaction_extensions.empty() || !trx.context_free_actions.empty()) return false;
         for(const auto& a:trx.actions) {
            if(a.account==config::system_account_name &&
               (a.name=="bindqs"_n || a.name=="finalizeqs"_n || a.name=="cancelqs"_n)) return false;
            for(const auto& p:a.authorization)
               if(context.control.get_authorization_manager().quantum_only(p) && !provided_permissions.count(p))
                  return false;
         }
      }
      try {
         context.control
                .get_authorization_manager()
                .check_authorization( trx.actions,
                                      provided_keys,
                                      provided_permissions,
                                      fc::seconds(trx.delay_sec),
                                      std::bind(&transaction_context::checktime, &context.trx_context),
                                      false
                                    );
         if(msig && context.get_action().name=="exec"_n && context.is_privileged()) {
            for(auto it=trx.actions.rbegin();it!=trx.actions.rend();++it)
               context.checked_msig_actions.push_back(digest_type::hash(*it));
         }
         return true;
      } catch( const authorization_exception& e ) {}

      return false;
   }

   bool interface::check_permission_authorization( account_name account, permission_name permission,
                                                   legacy_span<const char> pubkeys_data,
                                                   legacy_span<const char> perms_data,
                                                   uint64_t delay_us ) const {
      EOS_ASSERT( delay_us <= static_cast<uint64_t>(std::numeric_limits<int64_t>::max()),
                  action_validate_exception, "provided delay is too large" );

      flat_set<public_key_type> provided_keys;
      unpack_provided_keys( provided_keys, pubkeys_data.data(), pubkeys_data.size() );

      flat_set<permission_level> provided_permissions;
      unpack_provided_permissions( provided_permissions, perms_data.data(), perms_data.size() );

      try {
         context.control
                .get_authorization_manager()
                .check_authorization( account,
                                      permission,
                                      provided_keys,
                                      provided_permissions,
                                      fc::microseconds(delay_us),
                                      std::bind(&transaction_context::checktime, &context.trx_context),
                                      false
                                    );
         return true;
      } catch( const authorization_exception& e ) {}

      return false;
   }

   int64_t interface::get_permission_last_used( account_name account, permission_name permission ) const {
      const auto& am = context.control.get_authorization_manager();
      return am.get_permission_last_used( am.get_permission({account, permission}) ).time_since_epoch().count();
   };

   int64_t interface::get_account_creation_time( account_name account ) const {
      const auto* acct = context.db.find<account_object, by_name>(account);
      EOS_ASSERT( acct != nullptr, action_validate_exception,
                  "account '${account}' does not exist", ("account", account) );
      return time_point(acct->creation_date).time_since_epoch().count();
   }
}}} // ns eosio::chain::webassembly
