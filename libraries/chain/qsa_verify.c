/* The gitlink pins the portable mldsa-native dependency. All exported symbols
 * use a private namespace; no SSL, entropy, signing or key generation API. */
#define MLD_CONFIG_PARAMETER_SET 65
#define MLD_CONFIG_NAMESPACE_PREFIX flon_qsa65
#define MLD_CONFIG_NO_KEYPAIR_API
#define MLD_CONFIG_NO_SIGN_API
#define MLD_CONFIG_NO_RANDOMIZED_API
#include "../mldsa-native/mldsa/mldsa_native.c"

int flon_qsa_verify_digest(const uint8_t pk[1952], const uint8_t digest[32],
                           const uint8_t signature[3309])
{
  static const uint8_t ctx[] = "FLON-QS-TX-v1";
  return flon_qsa65_verify(signature, digest, 32, ctx, sizeof(ctx)-1, pk) == 0;
}

int flon_wallet_verify_possession(const uint8_t *pk,const uint8_t *challenge,const uint8_t *signature) {
  static const uint8_t ctx[] = "FLON-QS-POP-v1";
  return flon_qsa65_verify(signature,challenge,32,ctx,sizeof(ctx)-1,pk)==0;
}
