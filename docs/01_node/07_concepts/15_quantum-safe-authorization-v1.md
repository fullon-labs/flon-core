---
content_title: Quantum-Safe Authorization V1 Detailed Design
---

# Quantum-Safe Authorization V1 Detailed Design

| Item | Value |
| --- | --- |
| Status | Draft for review; no implementation is authorized by this document |
| Target branch | `quantum-safe-feature` |
| Algorithm | ML-DSA-65, FIPS 204 |
| Private proof witness | 1952-byte ML-DSA public key and 3309-byte signature |
| Block authorization data | Public claim and mandatory zero-knowledge proof |
| Commitment hash | SHA-256 with domain separation and canonical encoding |
| Key lifecycle | Per-transaction rotation or explicit reuse, selected per permission |
| Compatibility | Legacy and quantum-safe transactions coexist after protocol activation |

## 1. Executive summary

Quantum-Safe Authorization V1 (QSA-V1) adds a key-evolving authorization mode for a specific
`account@permission`. The consensus state does not store the full ML-DSA public key. Instead, it stores a
32-byte commitment to the public key that is authorized to sign one or more transactions until rotation.

QSA-V1 supports a permission-level key lifecycle policy. Users may select strict one-time keys, where every
successful authorization rotates to a new commitment, or explicitly reusable keys, where the same ML-DSA key
may authorize multiple transactions until an authorized rotation replaces it. The policy is consensus state and
cannot be weakened by an ordinary transaction.

For epoch `n`, the wallet signs the exact transaction digest locally and proves knowledge of a valid
ML-DSA-65 signature under a public key opening the permission's current commitment. Validators verify that
proof against the pre-transaction state. Reuse retains the commitment; rotation installs the signed successor
commitment. A block carries the proof and the transaction data required to reconstruct its statement.
Both the current and successor full public keys stay inside the wallet's trust boundary throughout normal use.
This privacy guarantee covers the authorization format; arbitrary application payloads and voluntary wallet
disclosures are outside its scope.

### 1.1 Key lifecycle policies

| Policy | Allowed signed action | State transition | Intended use |
| --- | --- | --- | --- |
| `rotate_per_transaction` | `rotate` only | `(n, C_n) -> (n+1, C_(n+1))` | One successful authorization per epoch with a fresh wallet-generated successor |
| `reuse_until_rotation` | `reuse` or `rotate` | `reuse` keeps `(n, C_n)`; `rotate` advances it | High-frequency or batched transactions |

The following invariants apply to both policies:

- Consensus state authorizes exactly one `(epoch, commitment)` for each quantum-safe `account@permission`.
- Each claim publishes a proof. Its public inputs contain only commitments and transaction metadata.

- A stale epoch, public key, or commitment is rejected before action execution.
- The signed digest binds the lifecycle action and, for rotation, the exact successor commitment.
- A private key is erased only after the rotation that retires it becomes irreversible.

With `reuse_until_rotation`, multiple distinct transactions may use the same committed key and succeed at the same
block height or across heights. If a block also contains a rotation for that permission, transactions are applied
in block order: reuse transactions before the rotation remain valid, while any old-key transaction after the
rotation is stale and invalid. Wallets and producers should therefore place the rotation last in a same-height
batch. Retransmitting a byte-identical transaction remains ordinary network retry behavior, not an additional
chain execution.

## 2. Required corrections to the initial proposal

The initial concept is preserved, with the following security-critical refinements.

### 2.1 Bind commitments to a permission, not only an account

FullOn permissions are identified by `account@permission`, and an account may have `owner`, `active`, custom
permissions, delegated accounts, weights, and delays. A single account-level hash cannot identify which
permission is being satisfied. QSA-V1 therefore keys all state by `permission_level`.

### 2.2 First binding must not skip authorization

Accepting an arbitrary ML-DSA public key when no commitment exists would allow anyone to claim an unmigrated
account. The first commitment must be installed by a transaction that satisfies the permission's existing legacy
authority. There is no unauthenticated bootstrap path.

### 2.3 Use a canonical, domain-separated commitment

Text concatenation such as `sha256(account + public_key)` is ambiguous and permits cross-protocol or cross-chain
reuse. The normative commitment includes fixed-width fields, the chain ID, permission, algorithm, and epoch.

### 2.4 Quantum-only permissions cannot silently fall back to legacy keys

Supporting legacy transactions at the chain level does not mean a migrated permission may accept both schemes
forever. Once a permission enters `quantum_only`, legacy authorization for that exact permission is rejected.
An optional transition mode may exist, but it must be labelled non-quantum-safe.

## 3. Goals and non-goals

### 3.1 Goals

- Add ML-DSA-65 transaction authorization without changing legacy transaction semantics.
- Store only a 32-byte public-key commitment in consensus permission state.
- Support both mandatory per-transaction rotation and explicit key reuse, selected per permission.
- Hide current and successor keys during admission, inclusion and historical replay.

- Bind signatures to the chain, complete transaction, permission, epoch, lifecycle action, and optional next
  commitment.
- Make fork rollback, replay, snapshots, state history, and transaction tracing deterministic.
- Bound CPU, memory, transaction count, and byte amplification caused by large ML-DSA material.
- Provide an explicit, legacy-authorized migration and recovery policy.

### 3.2 Non-goals for V1

- Quantum-safe producer block signatures or finalizer votes.
- Quantum-safe key exchange, encryption, or network transport.
- Threshold or aggregate ML-DSA.
- Concealing transaction actions, account identities, or linkage between uses of the same commitment.
- Automatically converting complex legacy authorities with multiple keys, accounts, or waits.
- Quantum authorization for delayed, deferred, generated, or implicit transactions in V1.
- Implementing code as part of this design phase.

## 4. Cryptographic profile

QSA-V1 uses ML-DSA-65 as specified by FIPS 204.

| Material | Normative size |
| --- | ---: |
| Public key | 1952 bytes |
| Private key expanded form | 4032 bytes |
| Signature | 3309 bytes |
| Commitment | 32 bytes |

Only the exact FIPS 204 encodings are accepted. Non-canonical encodings, wrong lengths, unknown algorithm IDs,
and trailing bytes are consensus errors.

The signing API signs the 32-byte FullOn quantum transaction digest as its message and uses the fixed context
string `FLON-QS-TX-v1`. Signature generation may use the FIPS 204 hedged mode when a trustworthy random source
is available; verification behavior is identical. The implementation must publish the exact library version,
known-answer tests, and FIPS 204 errata assessment before protocol activation.

### 4.1 Key-pair generation

Every quantum-safe key pair, including the initially bound `(SK_0, PK_0)` and every successor
`(SK_(n+1), PK_(n+1))`, must be generated directly by the ML-DSA-65 key-generation algorithm defined by
FIPS 204. A legacy K1/R1 key must not be converted, reinterpreted, or used as an ML-DSA seed.

Key generation is performed locally by the wallet, hardware signer, or trusted signing service using a
cryptographically secure random source. It produces:

- an ML-DSA-65 public key `PK_n` encoded as exactly 1952 bytes; and
- the corresponding ML-DSA-65 private key `SK_n`, whose expanded encoding is exactly 4032 bytes when that
  representation is used.

The newly generated `PK_(n+1)` remains local while only its commitment `C_(n+1)` is submitted in transaction
`n`. Private keys are never transmitted to a node or written to chain state. Implementations must protect key
material at rest and avoid logging or swapping it where practical. `SK_n` is securely erased only after the
rotation that retires epoch `n` becomes irreversible; reusable keys remain available until that point.

### 4.2 Algorithm identifier

```text
0x0001 = ML-DSA-65 / FIPS 204
```

All other values are reserved and rejected until activated by a later protocol feature.

## 5. Commitment construction

The conceptual formula remains `SHA-256(account, public_key)`, but the consensus formula is canonical:

```text
C_n = SHA256(
    utf8("FLON-QS-COMMIT-v1")             // 17 bytes, no terminator
 || chain_id                              // 32 bytes
 || account_name.value                    // uint64, big-endian
 || permission_name.value                 // uint64, big-endian
 || algorithm_id                          // uint16, big-endian
 || epoch                                 // uint64, big-endian
 || public_key_length                     // uint16, big-endian; must be 1952
 || public_key                            // exactly 1952 bytes
)
```

The stored `epoch` and committed `epoch` must agree. Including the epoch prevents a previously used public key
commitment from being reintroduced at a different position without an explicit recovery operation. Including
`chain_id` prevents the same commitment from being copied to another FullOn chain.

SHA-256 provides approximately 128 bits of generic preimage security against an ideal quantum adversary under
Grover's algorithm. This is the intended V1 security level. Algorithm agility is retained so a later protocol
feature can introduce a different commitment hash without reinterpreting V1 bytes.

## 6. Consensus state model

QSA-V1 should use a dedicated consensus object rather than adding an account-wide field to `account_object`.
This avoids ambiguity between permissions and reduces migration risk to existing account storage.

Logical schema:

```text
quantum_permission_object {
    id
    account_name       owner
    permission_name    permission
    uint16             algorithm_id       // 0x0001
    uint8              mode               // transition or quantum_only
    uint8              key_policy         // rotate_per_transaction or reuse_until_rotation
    uint64             epoch
    checksum256        current_commitment
    block_timestamp    last_rotated_at
}
```

Required unique index:

```text
(owner, permission)
```

The referenced legacy `permission_object` must exist. Deleting a permission deletes its quantum object in the
same undo session. Renaming is not supported by the current permission model.

### 6.1 Permission modes

| State | Legacy transaction | Quantum transaction | Security meaning |
| --- | --- | --- | --- |
| No quantum object | Accepted normally | Rejected | Legacy |
| `transition` | Accepted | Accepted | Migration only; not quantum-safe |
| `quantum_only` | Rejected for this exact permission | Required | Quantum-safe authorization |

V1 migration to `quantum_only` is limited to a direct 1-of-1 permission: threshold 1, exactly one legacy key,
and no delegated accounts or waits. Complex authorities remain legacy until a later threshold design is
standardized. This prevents migration from silently changing existing authority semantics.

Parent permissions retain their hierarchy only through their own authorization mode. A legacy parent must not
silently satisfy a `quantum_only` child, because that would reintroduce a legacy bypass. Recovery policy is
described separately below.

## 7. Transaction formats and compatibility

The chain supports two logical transaction forms after activation.

### 7.1 Legacy signed transaction

The current `transaction`, `signed_transaction`, signature digest, K1/R1/WA recovery, authority checking, block
packing, and APIs remain byte-for-byte unchanged. Transactions without the QSA-V1 extension follow only the
legacy path.

### 7.2 Quantum-safe signed transaction V1

To minimize consensus-format disruption, QSA-V1 is represented by:

1. A unique, protocol-gated transaction extension containing quantum authorization claims.
2. A versioned, mandatory proof envelope outside the unsigned transaction. Every full block retains its bytes.

Logical structures:

```text
quantum_authorization_claim_v1 {
    permission_level permission
    uint16           algorithm_id          // ML-DSA-65
    uint16           proof_profile_id     // maps to a fixed consensus verifier and relation
    uint8            key_action            // reuse or rotate
    uint64           epoch
    checksum256      previous_commitment
    optional<checksum256> next_commitment   // required only for rotate
}

quantum_authorization_extension_v1 {
    vector<quantum_authorization_claim_v1> claims
}

quantum_proof_v1 {
    uint16           claim_index
    bounded_bytes    proof
}
```

Claims are strictly sorted by permission and proofs by claim index. Require exactly one proof per claim and
reject unknown profiles, duplicate indices, noncanonical lengths and trailing data. A reuse claim omits the
successor commitment; rotation requires it. Raw ML-DSA key and signature fields have no wire encoding.
The transaction ID covers the unsigned transaction including claims. The proof envelope is excluded from the
signing digest to avoid circularity. A versioned packed digest must commit to its canonical length and exact
bytes in addition to the existing packed fields; the transaction receipt and block transaction root authenticate
that digest. Implement a distinct versioned encoding for QSA receipts while preserving legacy receipt hashes.
Two randomized proofs of the same transaction yield the same transaction ID and remain subject to duplicate
transaction checks. They need not yield the same packed digest.

### 7.3 Mixed authorization

A transaction may contain legacy signatures for unmigrated permissions and quantum proofs for migrated
permissions. Every declared action authorization must be satisfied exactly once by the appropriate mode. Unused
legacy signatures, unused quantum claims, duplicate claims, and claims for permissions not declared by an action
are rejected.

## 8. Signature digest

For claim `i`, construct:

```text
legacy_content_digest = SHA256(
    raw_pack(chain_id)
 || raw_pack(transaction)                  // includes all QSA-V1 claims
 || context_free_data_hash
)

quantum_signature_digest_i = SHA256(
    utf8("FLON-QS-SIG-v1")
 || legacy_content_digest                  // 32 bytes
 || raw_pack(claim_i.permission)
 || uint16_be(claim_i.algorithm_id)
 || uint8(claim_i.key_action)
 || uint64_be(claim_i.epoch)
 || claim_i.previous_commitment
 || raw_pack(claim_i.next_commitment)
)
```

ML-DSA-65 signs `quantum_signature_digest_i` with context `FLON-QS-TX-v1`.

This binds the proof to:

- the FullOn chain ID;
- TAPOS reference and expiration;
- all actions and authorizations;
- all transaction extensions;
- context-free-data hash;
- the exact permission and epoch;
- the lifecycle action, expected current state, and optional next state.

### 8.1 Proof statement and verifier profile

For claim `i`, the public statement is the canonical tuple
`(profile_id, chain_id, permission, algorithm_id, epoch, previous_commitment, quantum_signature_digest_i)`.
The digest above includes the full unsigned transaction, including the profile, all claims, reuse/rotate action
and optional successor. Nodes derive these inputs themselves. They compare the claim against actual permission
state immediately before applying the transaction in block order.

The private witness is exactly the canonical 1952-byte public key and 3309-byte signature. The proving program
accepts iff **both** predicates hold for the same witness key:

1. Section 5's SHA-256 commitment of this key, with the public chain, permission, algorithm and epoch, equals
   the public previous commitment.
2. FIPS 204 pure ML-DSA-65 Verify accepts this key, signature, the exact 32-byte public message digest and
   context `FLON-QS-TX-v1`. Constrain the entire verifier, including decoding, rejection conditions, context
   framing and SHAKE operations. The private signing key is never a prover input.

Select a noninteractive zero-knowledge **argument of knowledge** with reviewed post-quantum knowledge
soundness and witness hiding for repeated proofs. Knowledge soundness matters because valid signatures
exist even for messages the permission holder has never signed. A transparent, zero-knowledge STARK is a
candidate. Before activation freeze the exact proving program digest, verifier, field and byte encodings,
transcript domains, randomness/masking rules, hash and security parameters, proof grammar and size limits
under the profile ID. Include the profile and public inputs in the transcript. Historical verifier parameters
must be reproducible from the genesis/protocol specification or authenticated chain history. Future upgrades
use new identifiers and retain all historical verification rules.

## 9. Wallet and prover

Read the permission state, check the local key opens the current commitment, and choose an allowed action.
For rotation, generate and durably back up the successor before broadcast. Build the complete unsigned transaction,
compute each digest, sign inside the wallet, then prove the relation with fresh prover randomness. Self-verify
the proof against the serialized transaction and submit only the public transaction and proof envelope.
A hardware signer may return a signature to a user-controlled local prover. Sending witnesses to a third-party
prover gives that service the public key and signature. RPC relay, telemetry and crash reporting must never
receive the witness through the normal wallet path.

## 10. Admission, execution and independent replay

1. Decode under compressed and decompressed limits. Check activation, profile, lengths, claim ordering,
   cardinality, action and optional successor encoding before expensive work.
2. Reconstruct public inputs, including context-free-data hash, from authenticated transaction bytes.
   Verify each proof with the verifier selected for that block and verify any required legacy signatures.
3. At execution check the current epoch, commitment, algorithm, mode, key policy and exact declared
   permissions. A proof valid on another fork or earlier state confers authority only if these checks pass.
   Apply normal TAPOS, expiration, duplicate, resource and action authorization rules.
4. In the transaction undo session, retain state for reuse, or advance the epoch and install the successor for
   rotate. Reject epoch overflow. Commit only on whole-transaction success. Fork rollback restores the prior
   state. Multiple reuse transactions at one height may succeed before a successful rotation.
5. A fresh full verifier starts from genesis, replays feature activations, reconstructs each permission from
   preceding transactions, checks the block commitments and performs steps 1–4 for every historical QSA
   authorization. Full replay requires complete blocks with proofs, signed message inputs and mixed legacy
   authorization data. A snapshot validates only the suffix relative to its trusted starting state. An ID-only
   receipt, pruned proof, cached success flag or producer attestation is insufficient for full replay.
   Reject an invalid proof; report incomplete history if required bytes are unavailable. No wallet,
   witness archive, external prover, or online parameter registry participates in verification.

## 11. State machine

```mermaid
stateDiagram-v2
    [*] --> Legacy
    Legacy --> Transition: legacy-authorized bindqs
    Transition --> QuantumOnly: legacy-authorized finalizeqs
    Transition --> Legacy: legacy-authorized cancelqs
    QuantumOnly --> QuantumOnly: valid ML-DSA reuse retains commitment
    QuantumOnly --> QuantumOnly: valid ML-DSA rotation advances commitment
    QuantumOnly --> RecoveryPending: explicit recovery policy
    RecoveryPending --> QuantumOnly: delayed recovery finalizes new commitment
```

The normal quantum transaction path never creates the initial object and never changes its mode. Mode changes are
explicit system operations with separate audit events.

## 12. Migration and recovery

### 12.1 Initial binding

Introduce a system operation conceptually named `bindqs`:

```text
bindqs {
    permission_level permission
    uint16           algorithm_id
    uint64           initial_epoch       // must be 0
    checksum256      initial_commitment  // commitment to PK_0
    uint8            initial_mode        // transition or quantum_only
    uint8            key_policy         // rotate_per_transaction or reuse_until_rotation
}
```

The transaction containing `bindqs` must satisfy the current legacy authority of the exact permission. The full
`PK_0` is generated and retained locally; it is not required in the binding transaction. The lifecycle policy is
part of the authorization security model. Changing it later requires an explicit management operation authorized
by the permission's configured recovery or parent-management authority; an ordinary quantum transaction cannot
switch itself from mandatory rotation to reusable keys.

### 12.2 Finalizing migration

If transition mode is used, a separate `finalizeqs` operation changes it to `quantum_only`. It requires both:

- a valid quantum proof for the currently committed key; and
- the existing legacy authority.

This demonstrates possession of both sides before removing the legacy path.

### 12.3 Recovery

A permanent legacy fallback defeats the quantum-only security claim. Recovery must therefore be an explicit
governance choice. The recommended V1 policy is a delayed recovery commitment configured before migration:

- recovery is initiated by a separately designated permission;
- the new commitment is announced with a protocol-defined delay;
- the current quantum key may cancel during the delay;
- finalization emits an explicit trace and increments the epoch;
- no immediate legacy signature bypass exists.

Whether the recovery permission must itself be quantum-safe and the minimum delay are open governance decisions.

## 13. Forks, retries, concurrency, and key retention

- Commitment updates are normal chainbase writes and participate in block undo sessions.
- A rotation on a discarded fork leaves the canonical commitment active. The wallet must retain `SK_n` until
  the rotation is irreversible and may retransmit the same packed transaction while it remains admissible.
- An expired `reuse` transaction does not change key state and may be rebuilt normally. An expired `rotate`
  transaction also leaves state at `C_n`; its replacement must use the same `C_(n+1)` until the prior transaction
  cannot be accepted on any viable fork, preventing competing successor branches.
- Exactly one current epoch exists per permission, but `reuse_until_rotation` permits multiple in-flight reuse
  transactions within it. Wallets must not create competing rotation branches.
- The node rejects stale epochs and commitment mismatches before contract execution.
- State changes for multiple quantum permissions in one transaction are atomic; partial rotation is impossible.
- QSA-V1 rejects `delay_sec > 0` and rejects quantum claims on deferred, generated, or implicit transactions.
  Supporting those paths later requires a separate specification for whether rotation occurs at scheduling or
  execution time and how cancellation affects wallet key state.

## 14. Protocol activation and upgrade compatibility

QSA-V1 is a consensus feature and requires a protocol feature such as:

```text
QUANTUM_SAFE_AUTHORIZATION_V1
```

Before activation:

- QSA-V1 transaction extensions are rejected as unsupported;
- QSA proof envelopes are rejected;
- legacy transactions and blocks are unchanged.

After activation:

- upgraded nodes accept both legacy and QSA-V1 transactions;
- permissions without a quantum object remain legacy;
- migrated permissions enforce their configured mode;
- legacy transaction IDs and signature digests remain unchanged.

Activation is a hard-fork boundary for block validation. All producers, finalizers, API nodes, state-history
consumers, wallets, and signing services must be upgraded before the first QSA-V1 transaction is accepted.

Recommended rollout:

1. Ship binaries with QSA-V1 disabled.
2. Validate snapshots, replay, APIs, wallet backup/restore, and cross-language test vectors.
3. Upgrade all consensus and API infrastructure.
4. Activate the protocol feature through the established governance process.
5. Allow opt-in `transition` migrations.
6. Allow `quantum_only` after an observation period.

## 15. Persistence, history, and API behavior

The new state object must be included in:

- chainbase indices and undo sessions;
- binary and JSON snapshots;
- integrity validation and replay tests;
- state-history deltas;
- Deep Mind or equivalent deterministic state logging;
- account/permission query APIs.

Account APIs return public commitment metadata:

```json
{
  "permission": "alice@active",
  "mode": "quantum_only",
  "algorithm": "ML-DSA-65",
  "key_policy": "reuse_until_rotation",
  "epoch": 42,
  "current_commitment": "...",
  "last_rotated_at": "..."
}
```

Block history preserves canonical proof envelopes and all signed inputs for the lifetime of the replayable
archive. P2P, RPC, traces, snapshots and indexes use the public schema. Error reporting must not dump
rejected raw request bodies. Snapshot state includes key policy, epoch, commitment and feature state.

## 16. Resource accounting and TPS impact

Budget proof bytes plus public claim framing per authorization. Measure wallet proving latency and memory,
validator verification cost, proof sizes, sustainable block propagation and genesis replay throughput for the
selected profile. Public-key and signature lengths describe private witness data and cannot predict block
bandwidth. Measure reuse and rotate separately; both require a proof per distinct authorized claim.

## 17. Admission limits and caching

Set consensus limits on proofs per transaction, encoded bytes per proof/block and worst-case verification work
per block. Bound decompression, allocations, queues, and per-peer in-flight work before verifier invocation.
Cache only cryptographic success keyed by profile, canonical public inputs and the hash of the exact proof.
Recheck state-dependent authorization at inclusion and after fork changes. Historical validation uses
deterministic consensus limits independently of local admission timeouts.

## 18. Security analysis

### 18.1 Threats addressed

- A future quantum attacker cannot use Shor's algorithm against ML-DSA-65 as it can against K1/R1.
- The authorization transcript hides the key across signing, inclusion and replay under the selected proof assumptions.
- Mandatory rotation consumes each epoch once. Fresh successor key generation is a wallet obligation. Under either policy, a stolen old key
  cannot authorize after the epoch has rotated.
- Cross-chain, cross-permission, and cross-epoch commitment reuse is prevented by domain separation.
- Transaction replay is bounded by TAPOS, expiration, transaction ID, epoch, and previous commitment.

### 18.2 Residual risks

- A compromised current wallet can steal `SK_n` and `SK_(n+1)` before rotation.
- Reusable keys have a larger exposure window: theft of `SK_n` remains useful until an
  irreversible rotation. This is an explicit security/performance tradeoff selected by the account.
- Permission, epoch, commitment and actions are observable. Circuit underconstraints, a broken proof system or witness leakage at the prover can defeat the intended protections.
- ML-DSA implementation bugs, side channels, RNG failures, or supply-chain compromise remain possible.
- SHA-256 has a quantum preimage security target of approximately 128 bits, not 256 bits.
- Legacy accounts and transition-mode permissions remain vulnerable to sufficiently capable quantum attackers.
- A legacy recovery path lowers the effective security of a quantum-only permission to that recovery path.
- Large proofs reduce block capacity and increase network, history, and API amplification risks.

## 19. Wallet and operational requirements

- Wallet storage must distinguish current, next, pending, superseded, and recoverable epochs.
- Wallet storage must persist the permission's lifecycle policy and whether each pending transaction reuses or
  rotates its key.
- Backups must be atomic across key material and commitment metadata.
- The wallet must never discard `SK_n` based only on API acceptance or inclusion in a reversible block.
- Under `rotate_per_transaction`, the wallet must never sign two distinct, simultaneously admissible rotations
  with the same `SK_n`.
- Under `reuse_until_rotation`, concurrent reuse transactions are allowed. A rotation is a barrier: stop creating
  new old-key transactions, place the rotation after the intended batch, and retain `SK_n` until irreversibility.
- Hardware-wallet and remote-signer protocols must stream or safely buffer 1952-byte keys and 3309-byte
  signatures.
- Signing services must display account, permission, epoch, actions, and next commitment for operator approval.
- `get_required_keys` requires a quantum-aware equivalent because ML-DSA public keys cannot be recovered from a
  signature.
- APIs should expose a preflight call that validates commitment/epoch without changing state.

## 20. Test and acceptance plan

### 20.1 Cryptographic tests

- Differential-test the proving program against FIPS 204 valid and invalid ML-DSA-65 vectors, including malformed hints, boundary norms and context mismatches.
- Publish deterministic verifier vectors with public input mutations, swapped proofs, wrong profile, altered transaction, missing proof and trailing bytes.
- Exact public/private/signature length tests.
- Cross-language commitment and signature digest vectors.
- Malformed and non-canonical encoding corpus.
- Context and domain-separation mismatch tests.

### 20.2 Consensus tests

- Legacy transaction byte-for-byte regression before and after activation.
- Protocol feature rejection before activation.
- Initial binding requires legacy authority.
- `rotate_per_transaction` accepts rotation, advances state exactly once, and rejects reuse.
- A key consumed by rotation cannot authorize another transaction after that rotation in block order.
- `reuse_until_rotation` accepts multiple distinct same-key transactions in one block and across blocks without
  changing epoch or commitment.
- A same-height batch accepts reuse transactions before its rotation and rejects an old-key transaction ordered
  after the rotation.
- Competing rotations with different successor commitments cannot both succeed.
- Wrong account, permission, chain ID, epoch, algorithm, commitment, key, signature, or next commitment fails.
- Mixed legacy/quantum multi-action transaction.
- Atomic rotation across multiple permissions.
- Duplicate and unused proof rejection.
- Fork switch, aborted block, replay, snapshot restore, and irreversible transition.
- Permission deletion and recovery-delay behavior.

### 20.3 Performance and abuse tests

- Verification throughput at 1, 2, 4, 8, and 16 worker threads.
- End-to-end TPS and block-size comparison against K1 transfers.
- Invalid commitment flood versus malformed and well-formed invalid proof floods.
- Maximum-size compressed and uncompressed transactions.
- P2P multi-peer and HTTP concurrency budget enforcement.
- History, trace, and RPC response amplification.

### 20.4 Acceptance gates

- No change to legacy transaction IDs, digests, replay results, or authorization behavior.
- Cold-replay a fixture from genesis offline with only public protocol parameters and full blocks, empty caches and no wallet files. Compare authorization outcomes, receipt roots and permission state across implementations and fork rollback. Removing or mutating a proof must prevent successful full verification.
- Inspect serialized RPC/P2P/block/history/trace fixtures for witness fields, including failed requests. Audit prover zero knowledge separately from schema checks.
- All consensus implementations reproduce the published vectors.
- Fork rollback restores the exact prior commitment and epoch.
- Queue and byte budgets remain bounded during hostile load.
- Wallet recovery is demonstrated from backup at every key lifecycle state.
- Mainnet activation procedure and rollback boundary are approved before feature activation.

## 21. Open decisions requiring approval

1. Is V1 intentionally limited to direct 1-of-1 permissions?
2. Is `transition` mode required, and what is its maximum lifetime?
3. What recovery permission and delay are acceptable without weakening the quantum-only claim?
4. Should the commitment remain SHA-256 or use SHA3-256/SHAKE256 for a more uniform post-quantum profile?
5. What are the consensus maximum claim count and quantum bytes per transaction/block?
6. Which reviewed ML-DSA implementation and version will be normative for the first release?
7. Should signature generation require hedged mode, or merely recommend it?
8. Are producer and finalizer signatures explicitly out of scope for the first activation?
9. Which post-quantum proof profile, canonical codecs, historical parameter distribution and verification budget pass the audit and benchmarks?
10. Must a quantum-only parent be required before a child permission can enter quantum-only mode?
11. Should `rotate_per_transaction` be the mandatory default for every new quantum binding?
12. Which parent or recovery authority may change `key_policy`, and must weakening the policy have a delay?

No implementation should start until these decisions are resolved and converted into consensus test vectors.

## 22. Future implementation work breakdown

This section records sequencing only; it does not authorize code changes.

1. Cryptographic provider abstraction and ML-DSA-65 test vectors.
2. Canonical commitment and quantum signature digest library.
3. Audited proving program, verifier profile, protocol feature, transaction extension and mandatory block proof envelope.
4. Consensus state object, snapshots, undo, and state-history support.
5. Authorization integration and explicit migration/recovery system operations.
6. P2P/API admission budgets, verification pool, cache, and metrics.
7. Wallet key lifecycle, backup, signer APIs, and CLI support.
8. Replay, fork, mixed-mode, abuse, and performance test suites.
9. Staged testnet activation and security review.

## 23. References

- [NIST FIPS 204: Module-Lattice-Based Digital Signature Standard](https://doi.org/10.6028/NIST.FIPS.204)
- [Transparent post-quantum proof systems (STARK research)](https://eprint.iacr.org/2018/046)
- Existing transaction model: `libraries/chain/include/eosio/chain/transaction.hpp`
- Existing permission model: `libraries/chain/include/eosio/chain/permission_object.hpp`
- Existing authorization flow: `libraries/chain/authorization_manager.cpp`
- Existing protocol feature framework: `libraries/chain/include/eosio/chain/protocol_feature_manager.hpp`
