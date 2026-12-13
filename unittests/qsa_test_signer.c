/* Deterministic fixtures only. Not part of eosio_chain or any node binary. */
#define MLD_CONFIG_PARAMETER_SET 65
#define MLD_CONFIG_NAMESPACE_PREFIX flon_test_mldsa65
#define MLD_CONFIG_NO_VERIFY_API
#define MLD_CONFIG_NO_RANDOMIZED_API
#include "../libraries/mldsa-native/mldsa/mldsa_native.c"

int qsa_test_key(unsigned char id, uint8_t* pk, uint8_t* sk) {
   uint8_t seed[32]={0};
   seed[0]=id;
   return flon_test_mldsa65_keypair_internal(pk,sk,seed);
}
int qsa_test_sign(const uint8_t* sk,const uint8_t* digest,uint8_t* sig) {
   static const uint8_t pre[]={0,13,'F','L','O','N','-','Q','S','-','T','X','-','v','1'};
   const uint8_t rnd[32]={0};
   return flon_test_mldsa65_signature_internal(sig,digest,32,pre,sizeof(pre),rnd,sk,0);
}
