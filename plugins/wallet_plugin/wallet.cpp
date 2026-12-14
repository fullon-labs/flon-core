#include <eosio/wallet_plugin/wallet.hpp>

#include <algorithm>
#include <cctype>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <list>

#include <fc/crypto/elliptic.hpp>
#include <fc/git_revision.hpp>
#include <fc/io/json.hpp>
#include <fc/crypto/aes.hpp>
#include <fc/crypto/base64.hpp>
#include <fc/scoped_exit.hpp>
#include <openssl/rand.h>
#include <openssl/mem.h>
#include <openssl/aead.h>
#include "wallet_storage.hpp"

extern "C" int flon_wallet_expand(uint8_t*, uint8_t*, const uint8_t*);
extern "C" int flon_wallet_sign(uint8_t*, const uint8_t*, const uint8_t*, const uint8_t*);
extern "C" int flon_wallet_sign_possession(uint8_t*,const uint8_t*,const uint8_t*,const uint8_t*);
extern "C" int flon_wallet_verify_possession(const uint8_t*,const uint8_t*,const uint8_t*);
#include <fc/crypto/hex.hpp>

#include <boost/range/adaptor/map.hpp>
#include <boost/range/algorithm/copy.hpp>

#ifndef WIN32
# include <sys/types.h>
# include <sys/stat.h>
#include <eosio/chain/exceptions.hpp>

#endif

namespace eosio { namespace wallet {

namespace detail {

using seed_type = std::array<uint8_t, 32>;
using seeds = std::map<string, seed_type>;
static const auto qs_wallet_marker = fc::sha512::hash(std::string("FLON encrypted wallet ML-DSA v1"));
static const auto store_marker = fc::sha512::hash(std::string("FLON encrypted wallet store v2"));

template<size_t N> struct secret {
   std::array<uint8_t,N> bytes{};
   ~secret() { OPENSSL_cleanse(bytes.data(), N); }
};

static void clear_seeds(seeds& values) {
   for (auto& entry : values) OPENSSL_cleanse(entry.second.data(), entry.second.size());
   values.clear();
}

private_key_type derive_private_key( const std::string& prefix_string,
                                         int sequence_number )
{
   std::string sequence_string = std::to_string(sequence_number);
   fc::sha512 h = fc::sha512::hash(prefix_string + " " + sequence_string);
   return private_key_type::regenerate<fc::ecc::private_key_shim>(fc::sha256::hash(h));
}

class soft_wallet_impl
{
   private:
      void enable_umask_protection() {
#ifdef __unix__
         _old_umask = umask( S_IRWXG | S_IRWXO );
#endif
      }

      void disable_umask_protection() {
#ifdef __unix__
         umask( _old_umask );
#endif
      }

public:
   bool incremental = false;
   secret<32> store_key;

   fc::sha256 fingerprint(const string& id) const {
      FC_ASSERT(id.size()==2604,"Expected ML-DSA-65 public key");
      auto pk=fc::base64_decode(id);
      FC_ASSERT(pk.size()==1952 && fc::base64_encode(pk)==id,"Invalid ML-DSA-65 public key");
      return fc::sha256::hash(pk.data(),pk.size());
   }
   void seed_record(storage::database& db,const string& id,const seed_type& seed) {
      auto fp=fingerprint(id);
      std::array<uint8_t,60> record; // nonce || encrypted seed || authentication tag
      FC_ASSERT(RAND_bytes(record.data(),12)==1);
      auto ctx=EVP_AEAD_CTX_new(EVP_aead_aes_256_gcm_siv(),store_key.bytes.data(),32,16);
      FC_ASSERT(ctx);
      auto cleanup=fc::make_scoped_exit([&]{EVP_AEAD_CTX_free(ctx);});
      size_t n=0;
      FC_ASSERT(EVP_AEAD_CTX_seal(ctx,record.data()+12,&n,48,record.data(),12,seed.data(),32,
                                 reinterpret_cast<const uint8_t*>(fp.data()),32) && n==48);
      db.put("INSERT INTO seeds VALUES(?,?)",fp.data(),32,record.data(),record.size());
   }
   bool read_seed(const string& id,seed_type& out) {
      if(!incremental) {
         auto it=_seeds.find(id);
         if(it==_seeds.end()) return false;
         out=it->second;
         return true;
      }
      auto fp=fingerprint(id);
      storage::database db(_wallet_filename);
      auto record=db.get("SELECT payload FROM seeds WHERE id=?",fp.data(),32);
      if(record.empty()) return false;
      FC_ASSERT(record.size()==60);
      auto ctx=EVP_AEAD_CTX_new(EVP_aead_aes_256_gcm_siv(),store_key.bytes.data(),32,16);
      FC_ASSERT(ctx);
      auto cleanup=fc::make_scoped_exit([&]{EVP_AEAD_CTX_free(ctx);});
      auto p=reinterpret_cast<const uint8_t*>(record.data());
      size_t n=0;
      FC_ASSERT(EVP_AEAD_CTX_open(ctx,out.data(),&n,32,p,12,p+12,48,
                                 reinterpret_cast<const uint8_t*>(fp.data()),32) && n==32,"Wallet seed authentication failed");
      return true;
   }
   soft_wallet& self;
   soft_wallet_impl( soft_wallet& s, const wallet_data& initial_data )
      : self( s )
   {
   }

   virtual ~soft_wallet_impl()
   { clear_seeds(_seeds); }

   void decrypt(const fc::sha512& pw, bool install) {
      auto bytes = fc::aes_decrypt(pw, _wallet.cipher_keys);
      auto wipe = fc::make_scoped_exit([&]{ OPENSSL_cleanse(bytes.data(), bytes.size()); });
      fc::datastream<const char*> stream(bytes.data(), bytes.size());
      fc::sha512 first;
      fc::raw::unpack(stream, first);
      bool extended = first == qs_wallet_marker;
      bool store = first == store_marker;
      FC_ASSERT(store == incremental,"Wallet format mismatch");
      if (extended || store) fc::raw::unpack(stream, first);
      FC_ASSERT(first == pw);
      if (!install) return;
      decltype(_keys) keys;
      seeds loaded;
      auto cleanup = fc::make_scoped_exit([&]{ clear_seeds(loaded); });
      fc::raw::unpack(stream, keys);
      if (extended) fc::raw::unpack(stream, loaded);
      if (store) fc::raw::unpack(stream,store_key.bytes);
      FC_ASSERT(!stream.remaining());
      _keys.swap(keys);
      _seeds.swap(loaded);
      _checksum = pw;
   }

   void encrypt_keys()
   {
      if( !is_locked() )
      {
         auto write = [&](auto& out) {
            if (incremental) fc::raw::pack(out,store_marker);
            else if (!_seeds.empty()) fc::raw::pack(out, qs_wallet_marker);
            fc::raw::pack(out, _checksum);
            fc::raw::pack(out, _keys);
            if (incremental) fc::raw::pack(out,store_key.bytes);
            else if (!_seeds.empty()) fc::raw::pack(out, _seeds);
         };
         fc::datastream<size_t> size;
         write(size);
         vector<char> plain(size.tellp());
         auto wipe = fc::make_scoped_exit([&]{ OPENSSL_cleanse(plain.data(), plain.size()); });
         fc::datastream<char*> stream(plain.data(), plain.size());
         write(stream);
         _wallet.cipher_keys = fc::aes_encrypt(_checksum, plain);
      }
   }

   bool copy_wallet_file( string destination_filename )
   {
      std::filesystem::path src_path = get_wallet_filename();
      if( !std::filesystem::exists( src_path ) )
         return false;
      std::filesystem::path dest_path = destination_filename + _wallet_filename_extension;
      int suffix = 0;
      while( std::filesystem::exists(dest_path) )
      {
         ++suffix;
         dest_path = destination_filename + "-" + std::to_string( suffix ) + _wallet_filename_extension;
      }
      wlog( "backing up wallet ${src} to ${dest}",
            ("src", src_path)
            ("dest", dest_path) );

      std::filesystem::path dest_parent = std::filesystem::absolute(dest_path).parent_path();
      try
      {
         enable_umask_protection();
         if( !std::filesystem::exists( dest_parent ) )
            std::filesystem::create_directories( dest_parent );
         std::filesystem::copy_file( src_path, dest_path, std::filesystem::copy_options::none );
         disable_umask_protection();
      }
      catch(...)
      {
         disable_umask_protection();
         throw;
      }
      return true;
   }

   bool is_locked()const
   {
      return _checksum == fc::sha512();
   }

   string get_wallet_filename() const { return _wallet_filename; }

   std::optional<private_key_type>  try_get_private_key(const public_key_type& id)const
   {
      auto it = _keys.find(id);
      if( it != _keys.end() )
         return  it->second;
      return std::optional<private_key_type>();
   }

   std::optional<signature_type> try_sign_digest( const digest_type digest, const public_key_type public_key ) {
      auto it = _keys.find(public_key);
      if( it == _keys.end() )
         return std::optional<signature_type>();
      return it->second.sign(digest);
   }

   private_key_type get_private_key(const public_key_type& id)const
   {
      auto has_key = try_get_private_key( id );
      EOS_ASSERT( has_key, chain::key_nonexistent_exception, "Key doesn't exist!" );
      return *has_key;
   }


   // imports the private key into the wallet, and associate it in some way (?) with the
   // given account name.
   // @returns true if the key matches a current active/owner/memo key for the named
   //          account, false otherwise (but it is stored either way)
   bool import_key(string wif_key)
   {
      private_key_type priv(wif_key);
      eosio::chain::public_key_type wif_pub_key = priv.get_public_key();

      auto itr = _keys.find(wif_pub_key);
      if( itr == _keys.end() ) {
         _keys[wif_pub_key] = priv;
         return true;
      }
      EOS_THROW( chain::key_exist_exception, "Key already in wallet" );
   }

   // Removes a key from the wallet
   // @returns true if the key matches a current active/owner/memo key for the named
   //          account, false otherwise (but it is removed either way)
   bool remove_key(string key)
   {
      if(key.size()==2604) {
         if(incremental) {
            auto fp=fingerprint(key);
            storage::database db(_wallet_filename);
            db.put("DELETE FROM seeds WHERE id=?",fp.data(),32);
         } else {
            auto it=_seeds.find(key);
            EOS_ASSERT(it!=_seeds.end(),chain::key_nonexistent_exception,"Key not in wallet");
            OPENSSL_cleanse(it->second.data(),it->second.size());
            _seeds.erase(it);
         }
         return true;
      }
      public_key_type pub(key);
      auto itr = _keys.find(pub);
      if( itr != _keys.end() ) {
         _keys.erase(pub);
         return true;
      }
      EOS_THROW( chain::key_nonexistent_exception, "Key not in wallet" );
   }

   string create_key(string key_type)
   {
      if(key_type.empty())
         key_type = _default_key_type;

      private_key_type priv_key;
      if (key_type == "ML-DSA-65") {
         secret<32> seed;
         secret<4032> sk;
         std::array<uint8_t,1952> pk;
         FC_ASSERT(RAND_bytes(seed.bytes.data(),32) == 1);
         FC_ASSERT(flon_wallet_expand(pk.data(), sk.bytes.data(), seed.bytes.data()) == 0);
         auto id = fc::base64_encode(pk);
         if(incremental) {
            storage::database db(_wallet_filename);
            seed_record(db,id,seed.bytes);
         } else {
            FC_ASSERT(RAND_bytes(store_key.bytes.data(),32)==1);
            auto prior=_wallet;
            incremental=true;
            try {
               encrypt_keys();
               storage::replace(_wallet_filename,[&](int,const auto& tmp){
                  storage::database db(tmp);
                  db.exec("BEGIN IMMEDIATE");
                  db.exec("CREATE TABLE meta(id INTEGER PRIMARY KEY CHECK(id=1),payload BLOB NOT NULL)");
                  db.exec("CREATE TABLE seeds(id BLOB PRIMARY KEY,payload BLOB NOT NULL) WITHOUT ROWID");
                  db.put("INSERT INTO meta VALUES(1,?)",_wallet.cipher_keys.data(),_wallet.cipher_keys.size());
                  for(const auto& [pub,old]:_seeds) seed_record(db,pub,old);
                  seed_record(db,id,seed.bytes);
                  db.exec("COMMIT");
               });
            } catch(...) {
               // rename may already have succeeded if directory fsync failed.
               incremental=storage::database_file(_wallet_filename);
               if(!incremental) _wallet=std::move(prior);
               throw;
            }
            clear_seeds(_seeds);
         }
         return id;
      }
      if(key_type == "K1")
         priv_key = fc::crypto::private_key::generate<fc::ecc::private_key_shim>();
      else if(key_type == "R1")
         priv_key = fc::crypto::private_key::generate<fc::crypto::r1::private_key_shim>();
      else
         EOS_THROW(chain::unsupported_key_type_exception, "Key type \"${kt}\" not supported by software wallet", ("kt", key_type));

      import_key(priv_key.to_string({}));
      return priv_key.get_public_key().to_string({});
   }

   bool load_wallet_file(string wallet_filename = "")
   {
      // TODO:  Merge imported wallet with existing wallet,
      //        instead of replacing it
      if( wallet_filename == "" )
         wallet_filename = _wallet_filename;

      if( ! std::filesystem::exists( wallet_filename ) )
         return false;

      incremental=storage::database_file(wallet_filename);
      if(incremental) {
         storage::database db(wallet_filename);
         _wallet.cipher_keys=db.get("SELECT payload FROM meta WHERE id=1");
         FC_ASSERT(!_wallet.cipher_keys.empty(),"Missing wallet metadata");
         _wallet_filename=wallet_filename;
      } else _wallet = fc::json::from_file( wallet_filename ).as< wallet_data >();

      return true;
   }

   void save_wallet_file(string wallet_filename = "")
   {
      //
      // Serialize in memory, then save to disk
      //
      // This approach lessens the risk of a partially written wallet
      // if exceptions are thrown in serialization
      //

      encrypt_keys();

      if( wallet_filename == "" )
         wallet_filename = _wallet_filename;

      wlog( "saving wallet to file ${fn}", ("fn", wallet_filename) );

      if(incremental) {
         FC_ASSERT(wallet_filename==_wallet_filename,"Use wallet backup for a different destination");
         storage::database db(wallet_filename);
         db.put("REPLACE INTO meta VALUES(1,?)",_wallet.cipher_keys.data(),_wallet.cipher_keys.size());
      } else storage::save_json(wallet_filename,fc::json::to_pretty_string(_wallet));
   }

   string                                  _wallet_filename;
   wallet_data                             _wallet;

   map<public_key_type,private_key_type>   _keys;
   fc::sha512                              _checksum;
   seeds                                   _seeds;

#ifdef __unix__
   mode_t                  _old_umask;
#endif
   const string _wallet_filename_extension = ".wallet";
   const string _default_key_type = "K1";
};

} } } // eosio::wallet::detail



namespace eosio { namespace wallet {

soft_wallet::soft_wallet(const wallet_data& initial_data)
   : my(new detail::soft_wallet_impl(*this, initial_data))
{}

soft_wallet::~soft_wallet() {}

bool soft_wallet::copy_wallet_file(string destination_filename)
{
   return my->copy_wallet_file(destination_filename);
}

string soft_wallet::get_wallet_filename() const
{
   return my->get_wallet_filename();
}

bool soft_wallet::import_key(string wif_key)
{
   EOS_ASSERT(!is_locked(), wallet_locked_exception, "Unable to import key on a locked wallet");

   if( my->import_key(wif_key) )
   {
      save_wallet_file();
      return true;
   }
   return false;
}

bool soft_wallet::remove_key(string key)
{
   EOS_ASSERT(!is_locked(), wallet_locked_exception, "Unable to remove key from a locked wallet");

   if( my->remove_key(key) )
   {
      if(!(my->incremental && key.size()==2604)) save_wallet_file();
      return true;
   }
   return false;
}

string soft_wallet::create_key(string key_type)
{
   EOS_ASSERT(!is_locked(), wallet_locked_exception, "Unable to create key on a locked wallet");

   string ret = my->create_key(key_type);
   if(key_type!="ML-DSA-65") save_wallet_file(); // PQ creation commits its own record
   return ret;
}

bool soft_wallet::load_wallet_file( string wallet_filename )
{
   return my->load_wallet_file( wallet_filename );
}

void soft_wallet::save_wallet_file( string wallet_filename )
{
   my->save_wallet_file( wallet_filename );
}

bool soft_wallet::is_locked() const
{
   return my->is_locked();
}

bool soft_wallet::is_new() const
{
   return my->_wallet.cipher_keys.size() == 0;
}

void soft_wallet::encrypt_keys()
{
   my->encrypt_keys();
}

void soft_wallet::lock()
{ try {
   EOS_ASSERT( !is_locked(), wallet_locked_exception, "Unable to lock a locked wallet" );
   encrypt_keys();
   for( auto key : my->_keys )
      key.second = private_key_type();

   my->_keys.clear();
   detail::clear_seeds(my->_seeds);
   OPENSSL_cleanse(my->store_key.bytes.data(),32);
   my->_checksum = fc::sha512();
} FC_CAPTURE_AND_RETHROW() }

void soft_wallet::unlock(string password)
{ try {
   FC_ASSERT(password.size() > 0);
   auto pw = fc::sha512::hash(password.c_str(), password.size());
   my->decrypt(pw, true);
} EOS_RETHROW_EXCEPTIONS(chain::wallet_invalid_password_exception,
                          "Invalid password for wallet: \"${wallet_name}\"", ("wallet_name", get_wallet_filename())) }

void soft_wallet::check_password(string password)
{ try {
   FC_ASSERT(password.size() > 0);
   auto pw = fc::sha512::hash(password.c_str(), password.size());
   my->decrypt(pw, false);
} EOS_RETHROW_EXCEPTIONS(chain::wallet_invalid_password_exception,
                          "Invalid password for wallet: \"${wallet_name}\"", ("wallet_name", get_wallet_filename())) }

std::optional<signature_type> soft_wallet::try_sign_quantum(const digest_type& digest, const string& id) {
   if (is_locked()) return {};
   detail::secret<32> seed;
   if (!my->read_seed(id,seed.bytes)) return {};
   detail::secret<4032> sk;
   detail::secret<32> rnd;
   std::array<uint8_t,1952> pk;
   FC_ASSERT(flon_wallet_expand(pk.data(), sk.bytes.data(), seed.bytes.data()) == 0);
   FC_ASSERT(fc::base64_encode(pk) == id);
   FC_ASSERT(RAND_bytes(rnd.bytes.data(),32) == 1);
   fc::crypto::quantum_signature sig;
   sig.bytes.resize(3309);
   FC_ASSERT(flon_wallet_sign(sig.bytes.data(), reinterpret_cast<const uint8_t*>(digest.data()),
                              sk.bytes.data(), rnd.bytes.data()) == 0);
   return signature_type(std::move(sig));
}

bool soft_wallet::prove_quantum_key(const string& id) {
   if(is_locked()) return false;
   detail::secret<32> seed,rnd;
   if(!my->read_seed(id,seed.bytes)) return false;
   detail::secret<4032> sk;
   std::array<uint8_t,1952> pk;
   std::array<uint8_t,32> challenge;
   std::array<uint8_t,3309> signature;
   FC_ASSERT(flon_wallet_expand(pk.data(),sk.bytes.data(),seed.bytes.data())==0 && fc::base64_encode(pk)==id);
   FC_ASSERT(RAND_bytes(challenge.data(),32)==1 && RAND_bytes(rnd.bytes.data(),32)==1);
   FC_ASSERT(flon_wallet_sign_possession(signature.data(),challenge.data(),sk.bytes.data(),rnd.bytes.data())==0);
   FC_ASSERT(flon_wallet_verify_possession(pk.data(),challenge.data(),signature.data()),"Key possession verification failed");
   return true;
}

void soft_wallet::set_password( string password )
{
   if( !is_new() )
      EOS_ASSERT( !is_locked(), wallet_locked_exception, "The wallet must be unlocked before the password can be set" );
   my->_checksum = fc::sha512::hash( password.c_str(), password.size() );
   lock();
}

map<public_key_type, private_key_type> soft_wallet::list_keys()
{
   EOS_ASSERT(!is_locked(), wallet_locked_exception, "Unable to list public keys of a locked wallet");
   return my->_keys;
}

flat_set<public_key_type> soft_wallet::list_public_keys() {
   EOS_ASSERT(!is_locked(), wallet_locked_exception, "Unable to list private keys of a locked wallet");
   flat_set<public_key_type> keys;
   boost::copy(my->_keys | boost::adaptors::map_keys, std::inserter(keys, keys.end()));
   return keys;
}

private_key_type soft_wallet::get_private_key( public_key_type pubkey )const
{
   return my->get_private_key( pubkey );
}

std::optional<signature_type> soft_wallet::try_sign_digest( const digest_type digest, const public_key_type public_key ) {
   return my->try_sign_digest(digest, public_key);
}

pair<public_key_type,private_key_type> soft_wallet::get_private_key_from_password( string account, string role, string password )const {
   auto seed = account + role + password;
   EOS_ASSERT( seed.size(), wallet_exception, "seed should not be empty" );
   auto secret = fc::sha256::hash( seed.c_str(), seed.size() );
   auto priv = private_key_type::regenerate<fc::ecc::private_key_shim>( secret );
   return std::make_pair(  priv.get_public_key(), priv );
}

void soft_wallet::set_wallet_filename(string wallet_filename)
{
   my->_wallet_filename = wallet_filename;
}

} } // eosio::wallet
