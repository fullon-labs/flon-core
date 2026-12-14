/* Separate namespace from the node's verify-only compilation unit. */
#define MLD_CONFIG_PARAMETER_SET 65
#define MLD_CONFIG_NAMESPACE_PREFIX flon_wallet65
#define MLD_CONFIG_NO_VERIFY_API
#define MLD_CONFIG_NO_RANDOMIZED_API
#include "../../libraries/mldsa-native/mldsa/mldsa_native.c"

int flon_wallet_expand(uint8_t *pk, uint8_t *sk, const uint8_t *seed) {
   return flon_wallet65_keypair_internal(pk, sk, seed);
}

int flon_wallet_sign(uint8_t *sig, const uint8_t *digest, const uint8_t *sk, const uint8_t *rnd) {
   static const uint8_t prefix[] = {0, 13, 'F','L','O','N','-','Q','S','-','T','X','-','v','1'};
   return flon_wallet65_signature_internal(sig, digest, 32, prefix, sizeof(prefix), rnd, sk, 0);
}

int flon_wallet_sign_possession(uint8_t *sig,const uint8_t *challenge,const uint8_t *sk,const uint8_t *rnd) {
   static const uint8_t prefix[] = {0, 14,'F','L','O','N','-','Q','S','-','P','O','P','-','v','1'};
   return flon_wallet65_signature_internal(sig,challenge,32,prefix,sizeof(prefix),rnd,sk,0);
}
