---
content_title: Quantum-Safe Authorization V1 Detailed Design
---

# Quantum-Safe Authorization V1 Detailed Design

| Item | Value |
| --- | --- |
| Status | Development implementation; feature disabled by default, not approved for mainnet |
| Target branch | `quantum-safe-feature` |
| Algorithm | ML-DSA-65, FIPS 204 |
| Public key | Exactly 1952 bytes |
| Signature | Exactly 3309 bytes |
| Permission key | Full canonical ML-DSA-65 public key |
| Historical authorization data | Initial key in binding, successor in rotation, signature in each authorization |

| Key lifecycle | Per-transaction rotation or explicit reuse, selected per permission |
| Compatibility | Legacy and quantum-safe transactions coexist after protocol activation |

## 1. Executive summary

Quantum-Safe Authorization V1 (QSA-V1) registers one current ML-DSA-65 public key per
`account@permission`. At epoch n, a reuse transaction identifies the permission and signs with SK_n.
A rotation signs with the same current key and carries the complete successor PK_(n+1).
The node gets PK_n from the permission state immediately before the transaction. Only successful
rotation installs the new key and advances the epoch. Binding and rotation publish their keys on inclusion;
a wallet transmitting either operation also discloses the proposed key to its peers.

### 1.1 Key lifecycle policies

| Policy | Allowed signed action | State transition | Intended use |
| --- | --- | --- | --- |
| `rotate_per_transaction` | `rotate` only | `(n, PK_n) -> (n+1, PK_(n+1))` | One successful authorization per epoch; wallet generates a fresh successor |
| `reuse_until_rotation` | `reuse` or `rotate` | `reuse` keeps `(n, PK_n)`; `rotate` advances it | High-frequency or batched transactions |

The following invariants apply to both policies:

- Consensus state authorizes exactly one `(epoch, public key)` for each quantum-safe `account@permission`.
- A reuse claim contains no public-key bytes. A rotate claim carries exactly one successor key.
- The verifier checks the signed permission, generation, epoch and lifecycle action against pre-state.
- The signed transaction digest covers the exact successor bytes.

- A private key is erased only after the rotation that retires it becomes irreversible.

With `reuse_until_rotation`, multiple distinct transactions may use the same registered key and succeed at the same
block height or across heights. If a block also contains a rotation for that permission, transactions are applied
in block order: reuse transactions before the rotation remain valid, while any old-key transaction after the
rotation is stale and invalid. Wallets and producers should therefore place the rotation last in a same-height
batch. Retransmitting a byte-identical transaction remains ordinary network retry behavior, not an additional
chain execution.

## 2. Required corrections to the initial proposal

The initial concept is preserved, with the following security-critical refinements.

### 2.1 Bind registered keys to a permission, not only an account

FullOn permissions are identified by `account@permission`, and an account may have `owner`, `active`, custom
permissions, delegated accounts, weights, and delays. A single account-level hash cannot identify which
permission is being satisfied. QSA-V1 therefore keys all state by `permission_level`.

### 2.2 First binding must not skip authorization

Accepting an arbitrary ML-DSA public key when no public key exists would allow anyone to claim an unmigrated
account. The first public key must be installed by a transaction that satisfies the permission's existing legacy
authority. There is no unauthenticated bootstrap path.

### 2.3 Bind the signed instruction to the chain and permission

Use the canonical digest in Section 8, including the full unsigned transaction and its claims.

### 2.4 Quantum-only permissions cannot silently fall back to legacy keys

Supporting legacy transactions at the chain level does not mean a migrated permission may accept both schemes
forever. Once a permission enters `quantum_only`, legacy authorization for that exact permission is rejected.
Existing K1/R1 permissions pass through transition mode during migration. This mode still accepts legacy authorization.

## 3. Goals and non-goals

### 3.1 Goals

- Add ML-DSA-65 transaction authorization without changing legacy transaction semantics.
- Store the full current public key and lifecycle metadata in the permission's quantum state.
- Support mandatory per-transaction rotation and explicit reuse, selected per permission.
- Bind signatures to the chain, transaction, permission, generation, epoch, action and optional successor key.

- Make fork rollback, replay, snapshots, state history, and transaction tracing deterministic.
- Bound CPU, memory, transaction count, and byte amplification caused by large ML-DSA material.
- Provide an explicit, legacy-authorized migration and recovery policy.

### 3.2 Non-goals for V1

- Quantum-safe producer block signatures or finalizer votes.
- Quantum-safe key exchange, encryption, or network transport.
- Threshold or aggregate ML-DSA.
- Hiding a public key after the transaction that reveals it is published.
- Automatically converting complex legacy authorities with multiple keys, accounts, or waits.
- Quantum authorization for delayed, deferred, generated, or implicit transactions in V1.
- Mainnet activation as part of development or testing.

## 4. Cryptographic profile

QSA-V1 uses ML-DSA-65 as specified by FIPS 204.

The development branch pins the portable C implementation
[mldsa-native v2.1.0](https://github.com/pq-code-package/mldsa-native/tree/c9999d77599a9f0f0281ad745ad59a83f177b22c)
by gitlink. Initialize it with `git submodule update --init libraries/mldsa-native`.
The node builds only the ML-DSA-65 verifier, with FLON-prefixed symbols and no
OpenSSL linkage. OpenSSL 3.5+ is an independent test signer, not a consensus
dependency. No mainnet activation or production readiness is implied.

Development checks: `tests/qsa_provider_test.py` uses OpenSSL in a separate
process. With `BUILD_TESTS=ON`, build and run the `qsa_chain_tests` target
for direct dual-signature cutover, both key policies, sibling-branch switching
and cold replay of the irreversible block log. The test overrides the feature
restriction only in temporary test chains.

| Material | Normative size |
| --- | ---: |
| Public key | 1952 bytes |
| Private key expanded form | 4032 bytes |
| Signature | 3309 bytes |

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

Persist a newly generated successor before broadcasting the transaction that registers it. Keep the retiring
private key through reversible inclusion. Erase it only after confirming the retiring block is irreversible.

### 4.2 Algorithm identifier

```text
0x0001 = ML-DSA-65 / FIPS 204
```

All other values are reserved and rejected until activated by a later protocol feature.

## 5. Registered public-key encoding

Use the exact 1952-byte FIPS 204 ML-DSA-65 public-key encoding on bind, rotate, recover and in state.
A wallet may display a locally derived fingerprint. It has no authorization or wire-format role.
Registration authorizes a key only for its named permission. Possession is demonstrated by signing
at finalization or use; structural validation of the successor does not establish possession.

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
    bytes[1952]        current_public_key
    block_timestamp    last_rotated_at
}
```

Required unique index:

```text
(owner, permission)
```

The referenced legacy `permission_object` must exist. Deleting a permission deletes its quantum object in the
same undo session. Renaming is not supported by the current permission model.

Maintain a separate consensus authorization generation per permission level, initially zero. Increment it on
bind, cancellation, finalization, completed recovery, changes to authority or key policy, and deletion of a
previously bound permission. Retain the counter across deletion and recreation. Include it in snapshots,
undo, permission queries and every QSA claim. Reject counter or epoch overflow. Ordinary reuse and rotation
preserve the generation. The generation distinguishes separate bindings even if a wallet restores the same
key and epoch after cancellation. A transition-era reuse signature must also become stale at
finalization even when finalization retains the key.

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

The legacy path still checks the current mode of every permission it relies on, including ancestor and
delegated authority traversal. Omitting the extension cannot satisfy a quantum-only level with a legacy key.

### 7.2 Quantum-safe signed transaction V1

To minimize consensus-format disruption, QSA-V1 is represented by:

1. A unique, protocol-gated transaction extension containing quantum authorization claims.
2. ML-DSA signature entries in the packed transaction's signature area.

Logical structures:

```text
quantum_authorization_claim_v1 {
    permission_level permission
    uint16           algorithm_id          // ML-DSA-65
    uint8            key_action            // reuse or rotate
    uint64           generation            // permission generation before this transaction
    uint64           epoch
    optional<bytes[1952]> next_public_key   // required only for rotate
}

quantum_authorization_extension_v1 {
    vector<quantum_authorization_claim_v1> claims
}

quantum_signature_v1 {
    uint16           claim_index
    bytes[3309]      signature
}
```

Claims are sorted strictly by `(account, permission)` and duplicates are rejected. Signature entries are sorted
by `claim_index`, contain exactly one entry per claim, and cannot refer outside the claim vector.

Signature entries carry only the claim index and signature. The unsigned claim carries the successor
for rotate, and omits it for reuse. Reject a redundant current key, a missing or unexpected successor,
unknown tags and extra bytes. The entire claim is covered by the signed transaction digest.

### 7.3 Mixed authorization

A transaction may contain legacy signatures for unmigrated permissions and quantum signatures for migrated
permissions. Resolve each distinct declared permission once per transaction, even if several actions require
it. In transition select one authorization path for an ordinary claim. The single-purpose `finalizeqs`
transaction is the exception: consume both signatures for the same target, count one authorization and apply
the lifecycle action once. Require one top-level finalize action and no context-free actions; reject migration
management through inline, deferred or generated actions. Unused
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
 || uint64_be(claim_i.generation)
 || uint64_be(claim_i.epoch)
 || raw_pack(claim_i.next_public_key)
)
```

ML-DSA-65 signs the 32 digest bytes as the message using pure FIPS 204 ML-DSA with ASCII context
`FLON-QS-TX-v1` (no terminating NUL). Use the existing transaction::sig_digest rule for
legacy_content_digest: an empty context-free-data vector contributes 32 zero bytes; otherwise hash the
canonical packed vector, including element boundaries. Replay verifies the recorded signature; it never
re-signs or compares against newly generated signature bytes.

This binds the proof to:

- the FullOn chain ID;
- TAPOS reference and expiration;
- all actions and authorizations;
- all transaction extensions;
- context-free-data hash;
- the exact permission and epoch;
- the lifecycle action, expected current state, and optional next state.

## 9. Client-side transaction construction

For every quantum authorization `account@permission` at epoch `n`:

1. Read a finalized or otherwise trusted state response containing `(algorithm_id, key_policy, generation, epoch, PK_n)`.
2. Load `(SK_n, PK_n)` and verify locally that the local public key matches the registered bytes.
3. Choose `reuse` only when the stored policy is `reuse_until_rotation`; otherwise choose `rotate`.
4. For `reuse`, omit `next_public_key` and keep the current key and epoch after success.
5. For `rotate`, run the FIPS 204 ML-DSA-65 key-generation algorithm with a cryptographically secure random
   source to produce `(SK_(n+1), PK_(n+1))`; do not derive it by converting a legacy K1/R1 key.
6. For `rotate`, include the complete PK_(n+1) in the claim.
7. Build the transaction and claim containing the signed key action, generation and epoch `n`.
8. Compute the quantum signature digest and sign it with `SK_n` using ML-DSA-65.
9. Submit the packed transaction and retain all key material required by pending transactions.
10. After a rotation becomes irreversible, securely erase `SK_n` and promote
    `(SK_(n+1), PK_(n+1))` to current.

Wallets may submit multiple distinct `reuse` transactions concurrently for the same permission and epoch. They
must serialize a `rotate` transaction after all reuse transactions that are intended to succeed with the old key.
Once rotation is pending, the wallet must stop creating new old-key transactions even though already signed
transactions may still be retried until their validity boundary.

## 10. Node validation and execution

Nodes use the following deterministic order:

1. Decode the packed transaction with strict byte and count limits.
2. Reject QSA-V1 material unless the protocol feature is active.
3. Validate extension ordering, claim ordering, exact sizes, algorithm IDs, and claim/signature cardinality.
4. Apply TAPOS, expiration and duplicate transaction checks. Subjective admission policy applies to local
   acceptance only; historical block validity uses the consensus rules active at that height.
5. Recover and verify legacy signatures on the bounded chain thread pool.
6. For each quantum claim, load the matching `quantum_permission_object`.
7. Require `mode` to allow quantum authorization.
8. Compare account, permission, algorithm, generation and epoch with state. Validate `key_action`
   against the stored `key_policy`: `rotate_per_transaction` rejects `reuse`.
9. Load the full registered public key from this permission's pre-transaction state.
10. With that key verify the 3309-byte ML-DSA-65 signature over the claim digest.
11. Run ordinary action authorization, treating successfully verified claims only as satisfaction for their exact
    declared permissions.
12. For `reuse`, require `next_public_key` to be absent and leave authorization state unchanged. For `rotate`,
    require `next_public_key`, reject equality with the current public key, and provisionally update to
    `(epoch+1, next_public_key)` inside the transaction's database undo session before executing actions.
13. Execute all actions. An action that legitimately deletes the permission also deletes its quantum object; it
    must not be recreated after action execution.
14. Commit all provisional authorization-state changes if and only if the entire transaction succeeds.
15. On failure, fork switch, abort, or replay exception, roll back all public key changes with the rest of the
    transaction state.

```mermaid
sequenceDiagram
    participant W as Wallet
    participant A as Admission threads
    participant C as Chain execution thread
    participant S as Consensus state

    W->>W: Sign claim and optional successor with current private key
    W->>A: Submit transaction and signature
    A->>C: Forward bounded transaction
    C->>S: Read current public key, policy, generation and epoch
    C->>C: Check claim and verify signature with pre-state key
    opt Rotate
        C->>S: Provisionally install successor and advance epoch
    end

    C->>C: Execute actions
    alt Entire transaction succeeds
        C->>S: Commit undo session
    else Failure or fork rollback
        C-->>S: Roll back to PK(n), epoch
    end
```

### 10.1 Independent historical verification

Full blocks retain binding/recovery actions, signed claims, signature entries, all legacy signatures and
context-free data used in the signing digest. Reuse receipts need no copy of the current key.

Include the QSA signature entries in the authenticated packed transaction digest covered by the receipt and
block transaction root. Keep the entries outside the unsigned transaction ID and signing digest to avoid
circular signatures. A different signature for the same unsigned transaction does not create a new spend.

Starting at genesis, a verifier checks the block and receipt commitments, reconstructs protocol activation
and permission state from preceding transactions, then applies Section 10 in canonical transaction order.
For each claim, reconstruct the current key from prior successful binding, rotation and recovery on that
branch. Verify the archived signature using that key before applying any successor in the current transaction.

Only successful transactions advance state. This works offline using public protocol rules and complete
blocks. An ID-only receipt or pruned signature data is insufficient: report incomplete history, never a
successful full verification. Replay from a trusted snapshot independently validates only the suffix.

**Validation mode.** Full verification must perform QSA authorization even for irreversible blocks,
previously validated flags, or trusted producers. The controller's light-validation and replay shortcuts
can skip ordinary authorization. An implementation claiming independent verification must explicitly
cover those paths, including mixed legacy signatures and migration dual authorization. Even a trusted
state-reconstruction mode must apply all consensus state transitions. Local deadlines, memory exhaustion
and unavailable history interrupt verification; only deterministic rule violations establish invalidity.
For V1 user-submitted QSA claims the receipt must contain the packed transaction and match the executed
result. An ID-only receipt encoded in that position in an authentic block is invalid. If only a pruned
local copy is available, fetch the complete block and authenticate it before deciding validity.

**Historical rules.** Resolve feature activation and verifier rules from the parent branch plus the
candidate block's protocol-feature processing at the normal controller activation point, before user
transactions. Never select by latest software defaults, wall time or height alone. Future revisions that
change accepted bytes or validity require their own activation and must preserve old decoding and
verification. Before activation freeze extension and signature variant tags, enum values, optional-field
encoding, canonical length rules, size/work limits and receipt encoding with published positive and
negative byte vectors. Replay uses block time for expiration, recovery delays and last_rotated_at
(initialize on bind, update on successful rotation or recovery, retain on reuse).

**Snapshot boundary.** Bind the snapshot to its chain ID and exact head block ID. Check that the first
successor links to that ID. A post-activation snapshot restores every registered key byte-for-byte, both generations including
retained deletion counters, pending recovery operations, activated features and ordinary chain/contract
state (including approvals, nonces and duplicate-transaction history). Reject incompatible or missing
mandatory sections; initialize empty QSA state only for a verified pre-activation boundary. If a desired
fork diverges before the available snapshot/undo boundary, restart from a suitable earlier anchor.

## 11. State machine

```mermaid
stateDiagram-v2
    [*] --> Legacy
    Legacy --> Transition: legacy-authorized bindqs
    Transition --> QuantumOnly: legacy and ML-DSA authorized finalizeqs
    Transition --> Legacy: legacy-authorized cancelqs
    QuantumOnly --> QuantumOnly: valid ML-DSA reuse retains public key
    QuantumOnly --> QuantumOnly: valid ML-DSA rotation advances public key
    QuantumOnly --> RecoveryPending: explicit recovery policy
    RecoveryPending --> QuantumOnly: delayed recovery finalizes new public key
```

The normal quantum transaction path never creates the initial object and never changes its mode. Mode changes are
explicit system operations with separate audit events.

## 12. Migration and recovery

Migration is opt-in per permission. Protocol activation leaves existing authorities in place. Migrating
`alice@active` affects only that permission; `alice@owner` and custom permissions keep their own modes.
The current legacy authority remains in its permission object. Section 6's separate quantum object stores
the public key and lifecycle metadata. V1 requires the direct 1-of-1 authority described in Section 6.1.

### 12.1 Stage 1: bind the new key

Introduce a system operation conceptually named `bindqs`:

```text
bindqs {
    permission_level permission
    uint64           expected_generation // compare before creating the binding
    uint16           algorithm_id
    uint64           initial_epoch       // must be 0
    bytes[1952]      initial_public_key  // PK_0
    uint8            key_policy         // rotate_per_transaction or reuse_until_rotation
}
```

1. Generate and back up a fresh ML-DSA-65 key pair locally.
2. Sign the bind action with the existing K1/R1 authority, covering the exact permission, expected generation,
   algorithm, epoch zero, full PK_0 and policy.
3. Check eligibility, generation, key encoding and absence of a quantum object. Install PK_0 in transition
   on success. Reject overwrite. The existing legacy key remains authorized in transition.
4. Read back the registered bytes and compare with the backed-up key before finalization. A legacy-authorized
   cancel in transition permits correction and rebinding. Cancellation is disabled after quantum-only cutover.

### 12.2 Stage 2: demonstrate possession and retire legacy authorization

Submit a distinct `finalizeqs` transaction naming the target permission. It requires **both** the current
legacy authorization and a normal Section 7 quantum claim for that exact permission in the same signed
transaction. This is a migration-specific dual check: neither signature alone satisfies finalization.
Recheck eligibility and transition mode at execution. Verify the quantum signature against the currently
registered key before any rotation. This may be a later key if rotation occurred in transition.

Apply the signed lifecycle action and the mode switch in the same undo session. With mandatory rotation,
finalization consumes the current epoch and installs the signed successor public key. With reuse enabled,
a signed reuse retains the epoch and public key; a signed rotation advances both. Any failure rolls back
the entire transaction.

**Cutover is defined by successful execution in block order.** A subsequent legacy-only transaction for
this permission fails even in the same block, including one signed or admitted before finalization.
A fork undoing finalization restores the prior state. Once finalization is irreversible, the legacy key
has permanently lost its ordinary signing authority for this permission. Other permissions using that
same key remain independent. Historical blocks keep their original keys and signatures for replay.

Check both credentials against the pre-transaction authority. The action handler consumes that validation
result even when Section 10 has already provisionally rotated the public key. Advance the generation and
change the mode in the same undo session. Scope the legacy signature to finalization of this exact level.
All control paths, including native updateauth/deleteauth and linkauth/unlinkauth, must preserve the boundary:
if an operation could replace, remove or route around a quantum-only authority, require the affected level's
quantum consent or its explicitly activated recovery procedure. Apply the same rule to proxy and inline
actions. During transition cancel and rebind before replacing the underlying legacy authority.

### 12.3 Recovery

A permanent legacy fallback defeats the quantum-only security claim. Recovery must therefore be an explicit
governance choice. The recommended V1 policy is a delayed recovery public key configured before migration:

- recovery is initiated by a separately designated permission;
- the new public key is announced with a protocol-defined delay;
- the current quantum key may cancel during the delay;
- finalization emits an explicit trace and increments the epoch;
- no immediate legacy signature bypass exists.

Whether the recovery permission must itself be quantum-safe and the minimum delay are open governance decisions.

### 12.4 Native multisignature permissions

Leave native weighted authorities on the legacy path if they contain multiple keys, delegated permission
levels, or waits, even when the threshold happens to be one. Reject their QSA-V1 binding before writing
state. In particular a 2-of-3 authority retains its three signers, weights and threshold. Multiple QSA
claims authorize multiple declared permissions; they do not represent multiple signers of one permission.
An eligible 1-of-1 permission used by a multisig participant can migrate independently. Where a legacy
authority delegates to that participant, integration tests must show that satisfying the delegated level
respects its current mode and preserves the parent's weight and threshold before enabling that path.

### 12.5 Pending flon.msig proposals at cutover

The reference contract records approvals by permission level. Its newer table also records approval time;
older entries contain only the permission level. At execution it filters invalidations and calls
`check_transaction_authorization` on the packed proposal with the remaining levels. A prior approval
is therefore a durable authorization decision. Disabling a legacy signing key alone does not revoke it.

**V1 cutover rule:** keep pending proposals and unaffected approvals. From successful execution of
`finalizeqs`, discard the migrated permission's pre-cutover approvals when counting votes, including
approvals made during transition with ML-DSA. If the remaining approvals satisfy the proposal, execution
may proceed under the normal expiry and delay checks. Otherwise the proposal stays pending and that
participant may approve the original proposal again using its current quantum permission. An already
executed proposal stays executed. Ordinary key rotation within quantum-only mode preserves approvals.

Implementation requirement for activation: expose a fork-reversible, permission-specific approval generation
to the upgraded contract. This counter advances at finalization, completed recovery and deletion of the
permission. Binding, cancellation and ordinary rotation leave it unchanged, so transition can preserve
existing votes even as the transaction-signing generation advances. Preserve the approval counter across
deletion/recreation and in snapshots; reject overflow. Record the current approval generation on each approval.
Treat existing untagged approvals as legacy generation zero. At both approval and execution, ignore stale
entries and allow the participant to replace its stale entry for the same proposal without a duplicate
vote. Preserve explicit invalidations, expiry and cancellation. If stale approvals caused the execution
delay to start, require the full delay again from a qualifying fresh quorum unless continuous quorum
can be established from unaffected approvals. When continuity cannot be proven from stored records, restart
the delay at fresh quorum recognition. Compare generation at execution as well as approval. A generation
change for recovery invalidates pending votes too. The stored approval attests only to the exact proposal;
the executor's signature does not replace a missing vote. A QSA approval is a normal immediate transaction;
the proposal delay belongs to the contract. Reject migration-management proposals and any proposal relying
on embedded QSA claims until the executor can preserve and validate their full signed transaction semantics.
Block order determines which generation applies, including
within one block. The current account-wide timestamp-based `invalidate` action is unsuitable as an
automatic per-permission cutover. Deploy and verify this contract/runtime integration before permitting
finalization for participating permissions.

### 12.6 Cross-chain bindings and relayer rollout

Each relay submission has two authorization decisions: the proxy verifies the external wallet's signed
intent under its route protocol; the FLON runtime verifies the relayer's outer transaction under its
configured permission. Migrating either FLON permission changes only the authority it controls.
Document per route what a bound external credential can execute, rebind or recover. Any path retaining
classical-only external authorization retains that trust assumption.

1. **Inventory existing bindings.** Identify the source signature scheme, destination chain, proxy action,
   target permission and recovery rights. Preserve existing route encodings and bindings. Fields such as
   `l2_pubkey` have route-specific ABI types and cannot be reinterpreted in place as a public key.
2. **Deploy binding support before enabling new requests.** Where binding semantics change, version the
   contract action/ABI and signed message. Bind source network and credential, destination chain ID,
   proxy, operation, target account and permission, public key, freshness and replay protection to the
   signed intent. Installing or replacing a QSA binding for an existing permission also requires that
   permission's applicable migration or management authorization. An external wallet signature alone
   cannot bypass finalization, substitute a successor, or reset a quantum-only permission.
3. **Synchronize the route consumers.** Deploy the matching proxy verifier and publish the route map
   with `syncroutes`; update the relayer configuration, SDK and wallet adapters. Before opening the
   new route, verify chain ID, deployed signing protocol, ABI and route map agree. Give outstanding
   requests their original version only where still supported; otherwise expire and prepare them again.
4. **Upgrade the outer signer before switching its permission.** Exercise prepare, submit, inclusion and
   offline replay using an eligible test permission. The signer must construct the QSA claim, obtain the
   current generation, epoch and public key, and attach the signature plus the successor key only for rotation. For a concurrent
   relayer, reuse permits distinct same-epoch submissions; strict rotation requires serialized signing
   and durable successor-key handling. Drain or reconcile pending submissions before the production
   relayer runs `bindqs` and dual-authorized `finalizeqs`. After cutover, rebuild stale outer transactions
   only after checking inclusion and whether the original external intent is still valid and unused.
   If QSA submission fails, pause the affected route; legacy signing cannot authorize a quantum-only relayer.

For versioned binding and recovery routes include the expected target generation and the exact operation
payload in the external signed intent. The proxy checks these against execution-time state and consumes the
scoped nonce atomically with successful execution. A different relayer, outer transaction ID or signer epoch
must not permit a second execution. Disable old route versions for a migrated binding wherever they could
alter the same authority without equivalent checks. Reconcile against canonical contract state after a fork;
a local submission receipt or relayer nonce cache is insufficient.

## 13. Forks, retries, concurrency, and key retention

- Public-key updates are normal chainbase writes and participate in block undo sessions.
- A rotation on a fork may reveal its successor without rotating canonical state. The wallet must retain `SK_n` until
  the rotation is irreversible and may retransmit the same packed transaction while it remains admissible.
- An expired `reuse` transaction does not change key state and may be rebuilt normally. An expired `rotate`
  transaction also leaves state at `PK_n`; its replacement must use the same `PK_(n+1)` until the prior transaction
  cannot be accepted on any viable fork, preventing competing successor branches.
- Exactly one current epoch exists per permission, but `reuse_until_rotation` permits multiple in-flight reuse
  transactions within it. Wallets must not create competing rotation branches.
- The node rejects stale epochs and public key mismatches before contract execution.
- Same height confers no ordering guarantee. Recheck state at the transaction's actual block position,
  even after successful mempool verification. On a given fork, reuse A, failed rotation B, then reuse C
  leaves C eligible; replacing B with a successful rotation makes C stale. A producer omits stale C;
  including it as an executed transaction fails block validation. Duplicate transaction IDs remain subject
  to normal replay checks even if the ML-DSA signature bytes differ.
- State changes for multiple quantum permissions in one transaction are atomic; partial rotation is impossible.
- QSA-V1 rejects `delay_sec > 0` and rejects quantum claims on deferred, generated, or implicit transactions.
  Supporting those paths later requires a separate specification for whether rotation occurs at scheduling or
  execution time and how cancellation affects wallet key state.

## 14. Protocol activation and upgrade compatibility

### Fork-switch invariant (applies across activation)

Use the common ancestor's block ID as the rollback boundary. Abort speculative pending work, pop the old
branch newest first and apply the candidate oldest first, in receipt order. Enforce the chain's existing
irreversible boundary. If a candidate block fails deterministic validation after part of its branch was
applied, undo the entire candidate suffix and restore the former valid head. Publish a head as verified only
after its block has fully committed. Crash recovery must resume from a consistent block revision or rebuild.

The same undo boundary covers registered keys, timestamps, modes, generations, recovery records, protocol
activations, duplicate IDs, msig approvals/delays, interop nonces and application effects. Requeue a
detached transaction only after normal admission against the selected branch. A successful signature check
can be cached for identical signed bytes under the same verification rules; a cached permission decision,
pending key promotion or relay submission cannot establish canonical execution. A wallet retires the old
private key only after confirming the successful retiring transaction's block ID is an ancestor of the
irreversible head. A different block reaching the same height is insufficient.

### Activation and rollout

QSA-V1 is a consensus feature and requires a protocol feature such as:

```text
QUANTUM_SAFE_AUTHORIZATION_V1
```

Before activation:

- QSA-V1 transaction extensions are rejected as unsupported;
- ML-DSA signature variants are rejected;
- legacy transactions and blocks are unchanged.

After activation:

- upgraded nodes accept both legacy and QSA-V1 transactions;
- permissions without a quantum object remain legacy;
- migrated permissions enforce their configured mode;
- legacy transaction IDs and signature digests remain unchanged.

Activation is a hard-fork boundary for block validation. All producers, finalizers, API nodes, state-history
consumers, wallets, and signing services must be upgraded before the first QSA-V1 transaction is accepted.

NEAR's [NEP-645](https://github.com/near/NEPs/blob/master/neps/nep-0645.md) introduced account
signatures under a protocol feature, represented large access keys by handles in the state trie, and
accounted for signature bytes on the wire. FLON adopts those deployment and accounting practices.
FLON stores the full key per permission to save repeated transmission during reuse.
The first rollout covers account authorization. Producer and finalizer keys follow their existing rules.

| Phase | Activity | Exit evidence |
| --- | --- | --- |
| Disabled binaries | Deploy codecs, permission queries and historical readers. Exercise a pre-activation block. | Legacy vectors replay identically; QSA transactions and binding attempts are rejected. |
| Activated testnet | Exercise legacy, transition, dual-signed finalization and both key policies through actual clients. | Section 20.5 fixtures pass, benchmark budgets are recorded, and a fresh node reproduces the test history. |
| Mainnet activation | Upgrade validation and dependent services, then activate through protocol governance. | Nodes agree on the activation block and legacy permission state. Existing accounts keep their balances and authorities without a state rewrite. |
| Opt-in migration | Wallets offer bind, backup verification and dual-signed finalization for eligible permissions. Roll out to relayers only after the Section 12.6 route and signer checks. | Operators demonstrate legacy retirement for the selected permission and reconcile same-height reuse, rotation and irreversible key promotion. |

Pilot cohorts and observation periods govern wallet and operator rollout. Once activated, all validators
accept the same consensus-valid transitions regardless of cohort. After irreversible activation any change
to validity requires protocol governance; a client rollout pause cannot revoke previously accepted blocks.

## 15. Persistence, history, and API behavior

The new state object must be included in:

- chainbase indices and undo sessions;
- binary and JSON snapshots;
- integrity validation and replay tests;
- state-history deltas;
- Deep Mind or equivalent deterministic state logging;
- account/permission query APIs.

The permission query returns a typed result scoped to chain ID, exact block ID and permission.
Support reads at the irreversible head and identify reversible reads explicitly. Return the ordinary
authority plus its QSA status. Use an explicit legacy mode with absent QSA fields for an existing
unbound permission; report an unknown permission or unsupported RPC capability distinctly. Example
QSA fields (hashes abbreviated):

```json
{
  "permission": "alice@active",
  "chain_id": "...",
  "block_id": "...",
  "irreversible": true,
  "mode": "quantum_only",
  "algorithm": "ML-DSA-65",
  "key_policy": "reuse_until_rotation",
  "generation": "2",
  "epoch": 42,
  "current_public_key": "...",
  "last_rotated_at": "..."
}
```

Return the algorithm and full canonical key (base64 of exactly 1952 bytes in this JSON representation).
Compare decoded bytes against the wallet key. Show legacy authorization during transition, distinguish
owner/recovery/proxy paths, and preserve uint64 values losslessly. Block and trace APIs expose signatures
and any newly registered keys. Historical queries must identify the branch and block used to resolve a signer.

## 16. Resource accounting and TPS impact

Per quantum claim, reuse adds 3309 signature bytes; rotation adds 3309 + 1952 = 5261 bytes.
Both also incur claim and envelope framing. Binding carries 1952 key bytes plus the legacy authorization.

### 16.1 Live state at one million accounts (estimate per full node)

Keep the full key **per migrated permission**, allocated on demand. Do not preallocate keys for
legacy permissions. A 32-byte commitment (H) is compared below for sizing only; it is not a second
V1 authorization mode. At N live migrated permissions, the raw fields occupy 1952 × N versus
32 × N bytes. Rotation replaces the current key rather than appending another live key.

| Migration among 1,000,000 accounts | Live keys | Full keys | H only | Extra live state |
|---|---:|---:|---:|---:|
| 10% migrate active only | 100,000 | 195.2 MB | 3.2 MB | 192 MB |
| All migrate active only | 1,000,000 | 1.952 GB | 32 MB | 1.920 GB |
| All migrate both owner and active | 2,000,000 | 3.904 GB | 64 MB | 3.840 GB |

MB and GB here are decimal. These are field sizes, not measured database size or resident memory;
they exclude metadata, indexes, allocation overhead, reversible undo data and snapshot copies.

### 16.2 Retained block history and bandwidth-limited TPS (model, not a benchmark)

Assume one quantum claim per successful transaction, an already bound permission, and identical
application payloads. In the hypothetical H design each transaction reveals the **current** key;
a rotation also signs and records the **next H**. In V1 the current key comes from pre-state and
only rotation transmits the **next full key**. Every row includes one 3309-byte signature.

| Design and action | Key material in transaction | Cryptographic bytes/tx | Raw contribution per million tx to full blocks.log | Model ceiling (tx/s) |
|---|---|---:|---:|---:|
| V1: ordinary reuse | None | 3309 | 3.309 GB | 632 |
| H only: ordinary reuse | Current key | 5261 | 5.261 GB | 398 |
| V1: rotate every transaction | Next key | 5261 | 5.261 GB | 398 |
| H only: rotate every transaction | Current key + next H | 5293 | 5.293 GB | 396 |

For U reuse and R rotation transactions, the extra raw history in the H design is
**1952 × U + 32 × R bytes**. At a sustained 100 single-claim tx/s this is **16.87 GB/day**
for all reuse, but only **0.276 GB/day** for all rotation. These are differences between
designs, not total log growth. Exclude initial binds, migration, transaction framing, receipts,
compression and pruning from this comparison. Historical bytes accumulate on archive nodes;
live permission state instead scales with the number of bound permissions. Neither total is a
substitute for the other when budgeting node resources.

**Observed parameter, not observed TPS:** on 2026-12-13 the FullOn mainnet RPC
(`https://m.flonscan.io/v1/chain/get_table_rows`, code/scope `flon`, table `global`)
returned `max_block_net_usage = 1,048,576` bytes. The source block interval is 500 ms
(`libraries/chain/include/eosio/chain/config.hpp`). The table uses
`2 × floor(1,048,576 / cryptographic_bytes_per_tx)`: every slot filled, with the entire
block NET budget available for these raw fields. This is not a measurement of packed block
size, actual NET billing or sustainable TPS. Action bytes, resource accounting, CPU limits,
signature verification, state writes and propagation can change the result.

**Measurement gate:** on identical hardware and action workloads, compare legacy, all-reuse,
all-rotate and a documented mixed workload. Record the change in unpruned blocks.log bytes per
included transaction over the same block range (report empty-block overhead), included TPS,
and database and snapshot size before and after the same number of migrated permissions at LIB.
Report node version, limits and compression settings. Until measured, do not report the estimates
above as production storage or throughput results.

### 16.3 Resource controls and verification benchmarks

Required resource controls:

- exact per-transaction maximum quantum claim count;
- maximum quantum bytes per transaction and per block;
- per-peer and global in-progress quantum verification byte budgets;
- bounded verification task count and memory queue;
- deadline-aware ML-DSA verification on the chain worker pool;
- cache only cryptographic success by algorithm, context, message digest and hash of the exact key/signature bytes across P2P relay and block application;
- for repeated keys, use a bounded per-block cache of parsed/expanded public-key verification state keyed by
  `(algorithm_id, SHA256(registered_public_key))`; every distinct transaction signature must still be verified;
- separate metrics for decode, public key hashing, ML-DSA verification, authorization, execution, and state write;
- net usage billing for every public-key and signature byte;
- CPU billing based on measured ML-DSA verification cost with a conservative multiplier.

The main execution thread should receive already verified immutable metadata, but it must repeat or trust only
consensus-safe cached verification tied to the exact signed input, signature and pre-state public key.
Sibling branches may have the same permission, generation and epoch but different public keys. A cache hit
on transaction bytes alone is insufficient. Benchmark gates must include
simple transfers, multi-action transactions, mixed legacy/quantum authorization, block replay, and adversarial
invalid signatures.

Measure three costs independently: persistent permission RAM (public key, metadata and indexes),
serialized transaction/receipt bytes (including every key and signature), and verification CPU per
algorithm. Record actual P2P bytes and cap decompressed work as well. Deduplicate only measurements
of the same encoded field within one accounting total; a repeated key transmitted in another transaction
still consumes bytes. Fix consensus verification charges and limits at activation using FLON measurements.
Cache hits and local elapsed time must not alter those QSA charges. During dual-signed finalization
account for both credential types. Publish sustained included TPS, block occupancy, propagation latency
and cold replay rate on named hardware for equal action workloads under legacy, reuse and rotation.

## 17. Denial-of-service defenses

Validation must reject cheaply before performing ML-DSA verification:

1. packed transaction and decompression limits;
2. extension count, order, and unique ID;
3. exact key/signature sizes;
4. maximum claim count;
5. known algorithm ID;
6. permission existence and mode;
7. generation and epoch equality;
8. look up the registered current key and validate the optional successor;
9. only then ML-DSA verification.

Invalid requests consume subjective peer/API budgets. Nodes should rate-limit repeated invalid public key or
signature submissions without making rejection behavior consensus-dependent.

## 18. Security analysis

### 18.1 Threats addressed

- A future quantum attacker cannot use Shor's algorithm against ML-DSA-65 as it can against K1/R1.
- The current and proposed successor public keys are public by design.
- Mandatory rotation limits each epoch to one successful authorization. Fresh successor keys are a wallet requirement. Under either policy, a stolen old key
  cannot authorize after the epoch has rotated.
- Signature domain separation binds authorization to the chain, permission, generation and epoch.
- Transaction replay is bounded by TAPOS, expiration, transaction ID, generation and epoch.

### 18.2 Residual risks

- A compromised current wallet can steal `SK_n` and `SK_(n+1)` before rotation.
- Reusable keys have a larger exposure window: once `PK_n` is public, theft of `SK_n` remains useful until an
  irreversible rotation. This is an explicit security/performance tradeoff selected by the account.
- Public keys and signatures in accepted or gossiped transactions are observable.
- ML-DSA implementation bugs, side channels, RNG failures, or supply-chain compromise remain possible.
- Disclosure of a proposed successor is permanent even when a registration is later rolled back.
- Legacy accounts and transition-mode permissions remain vulnerable to sufficiently capable quantum attackers.
- A legacy recovery path lowers the effective security of a quantum-only permission to that recovery path.
- Large signatures reduce block capacity and increase network, history, and API amplification risks.

## 19. Wallet and operational requirements

- Wallet storage must distinguish current, next, pending, superseded, and recoverable epochs.
- Wallet storage must persist the permission's lifecycle policy and whether each pending transaction reuses or
  rotates its key.
- Backups must be atomic across key material and public key metadata.
- The wallet must never discard `SK_n` based only on API acceptance or inclusion in a reversible block.
- Under `rotate_per_transaction`, the wallet must never sign two distinct, simultaneously admissible rotations
  with the same `SK_n`.
- Under `reuse_until_rotation`, concurrent reuse transactions are allowed. A rotation is a barrier: stop creating
  new old-key transactions, place the rotation after the intended batch, and retain `SK_n` until irreversibility.
- Hardware-wallet and remote-signer protocols must stream or safely buffer 1952-byte keys and 3309-byte
  signatures.
- Signing services must display account, permission, epoch, actions, and next public key for operator approval.
- `get_required_keys` requires a quantum-aware equivalent because ML-DSA public keys cannot be recovered from a
  signature.
- APIs should expose a preflight call that validates public key/epoch without changing state.

## 20. Test and acceptance plan

### 20.1 Cryptographic tests

- FIPS 204 ML-DSA-65 known-answer tests.
- Exact public/private/signature length tests.
- Cross-language public key and signature digest vectors.
- Malformed and non-canonical encoding corpus.
- Context and domain-separation mismatch tests.

### 20.2 Consensus tests

- On sibling forks rotate from the same parent to different full public keys. Verify the same reuse
  transaction succeeds only on the branch holding its signing key, including with a warm signature cache.
  Compare the exact registered bytes after pop, snapshot resume and offline replay from genesis.
- Reject a reuse carrying key bytes and a rotation with an absent, malformed or identical successor.
  Mutating a well-formed successor after signing must invalidate the current-key signature.

- Repeat one permission across actions, require exactly one lifecycle advance; finalize with rotate verifies
  against the old public key. Reject single-signed finalize and rollback all writes on action failure.
- Replay a transition-era reuse after finalize/reuse and after cancel/rebind with identical initial public key.
  Verify generation mismatch, deletion/recreation, snapshot restore and fork undo.
- Exercise failed versus successful rotations between same-block reuses, reordered arrivals, duplicate IDs
  and cached signatures applied to changed state. Check legacy parent updates, relinking and inline dispatch.
- Reuse a signed external intent through two relayers, across protocol versions and after recovery. Only
  the authorized canonical execution may consume the nonce. Recheck the contract's state after a fork.

- Reject migration of native 2-of-3, delegated and wait-based authorities; exercise their original thresholds.
- Exercise pending proposals in both approval table formats. Finalize between approval and execution in the
  same block; test stale-vote replacement, unaffected quorum, delay restart, expiry and fork undo.
- Exercise legacy and versioned interop routes with a QSA relayer. Reject substituted bindings, mismatched
  chain/protocol, repeated external intents, and legacy outer signatures after relayer cutover.

- Legacy transaction byte-for-byte regression before and after activation.
- Protocol feature rejection before activation.
- Bind an eligible legacy permission, reject duplicate binding and direct cutover, and leave sibling permissions untouched.
- Reject finalization with either signature missing, a mismatched key, or a stale epoch. Test both lifecycle policies.
- In one block accept a valid legacy spend before finalization and reject it afterwards. Undo the block and verify restoration of the transition authority; reproduce the cutover during cold replay.
- `rotate_per_transaction` accepts rotation, advances state exactly once, and rejects reuse.
- A key consumed by rotation cannot authorize another transaction after that rotation in block order.
- `reuse_until_rotation` accepts multiple distinct same-key transactions in one block and across blocks without
  changing epoch or public key.
- A same-height batch accepts reuse transactions before its rotation and rejects an old-key transaction ordered
  after the rotation.
- Competing rotations with different successor registered keys cannot both succeed.
- Wrong account, permission, chain ID, epoch, algorithm, public key, key, signature, or next public key fails.
- Mixed legacy/quantum multi-action transaction.
- Atomic rotation across multiple permissions.
- Duplicate and unused proof rejection.
- Fork switch, aborted block, replay, snapshot restore, and irreversible transition.
- Permission deletion and recovery-delay behavior.

### 20.3 Performance and abuse tests

- Verification throughput at 1, 2, 4, 8, and 16 worker threads.
- End-to-end TPS and block-size comparison against K1 transfers.
- Invalid public key flood versus invalid signature flood.
- Maximum-size compressed and uncompressed transactions.
- P2P multi-peer and HTTP concurrency budget enforcement.
- History, trace, and RPC response amplification.

### 20.4 Acceptance gates

- Construct sibling branches from the same parent: A rotates and consumes an interop nonce; B retains the
  key and includes two distinct reuses. Switch A to B and compare canonical state, nonces, duplicate IDs
  and receipts against cold replay of B. Repeat with a successful first candidate block and invalid second
  block; assert the original A head and all state are restored. Include a sibling crossing activation.
- Replay the same archive with empty and warm signature caches and after a process restart. Compare final
  block ID, receipt roots and deterministically serialized consensus state with uninterrupted execution.
  Repeat from a matching snapshot; exercise wrong-parent snapshots, missing generation tombstones,
  pruned local inputs, authentic malformed receipts and invalid mixed/dual signatures in irreversible blocks.

- No change to legacy transaction IDs, digests, replay results, or authorization behavior.
- All consensus implementations reproduce the published vectors.
- Cold-replay complete blocks from genesis offline with empty caches and no wallet. Compare receipt roots and permission state with live execution, including same-block reuse followed by rotation. Missing key/signature data must prevent full validation; tampering must fail authentication or signature verification.
- Fork rollback restores the exact prior public key and epoch.
- Queue and byte budgets remain bounded during hostile load.
- Wallet recovery is demonstrated from backup at every key lifecycle state.
- Mainnet activation procedure and rollback boundary are approved before feature activation.

### 20.5 Client and contract compatibility acceptance

Run these checks against the same activated testnet fixture, recording transaction IDs, block IDs,
receipt outcomes and permission queries before and after each cutover.

| Component | Required acceptance result |
| --- | --- |
| Wallet and CLI (fuwal, fucli) | Restore a backup, compare the registered public key, bind, and finalize with both keys. A locked wallet rejects signing. Show the selected permission, key action and successor public key before signing; retire the old key only after irreversibility. A legacy-only client can still submit a legacy transaction for an unmigrated permission and reports unsupported QSA operations explicitly. |
| SDK, ABI and RPC readers | Round-trip a signature-only reuse and a rotation with the full successor. Compare digest, ID and packed bytes with node fixtures; round-trip the full registered key in permission queries. Exercise unknown variants, old fixed-size buffers and lossless generation/epoch decoding. Two same-height reuse transactions each verify; an old-epoch transaction after rotation fails. |
| Native multisig and flon.msig | A 2-of-3 native permission retains its threshold and rejects direct QSA migration. An eligible approver can approve through its QSA permission. Exercise a pending proposal across finalization: stale votes drop, unaffected votes count, and a fresh approval restores quorum subject to the delay rules in Section 12.5. Verify the resulting inline actions and balances. |
| Interop SDK, proxy and relayer | Test a legacy route and a versioned binding end-to-end. Validate the external intent independently of the FLON outer signature; reconcile the deployed ABI and route map. Exercise concurrent reuse, stale binding rejection, nonce replay across two relayers, and a post-cutover rejection of legacy-only outer signing. Confirm the intended destination state change occurs exactly once. |

## 21. Open decisions requiring approval

1. V1 supports direct 1-of-1 bindings. Which delegated-authority integration fixtures must pass before activation?
2. Should the required transition stage have a maximum lifetime?
3. What recovery permission and delay are acceptable without weakening the quantum-only claim?
4. Which canonical public-key test vectors will be normative across signer and node implementations?
5. What are the consensus maximum claim count and quantum bytes per transaction/block?
6. Verify the pinned provider against published independent vectors and review it before release.
7. Should signature generation require hedged mode, or merely recommend it?
8. Are producer and finalizer signatures explicitly out of scope for the first activation?
9. What API representation and string prefix identify ML-DSA keys and signatures?
10. Must a quantum-only parent be required before a child permission can enter quantum-only mode?
11. Should `rotate_per_transaction` be the mandatory default for every new quantum binding?
12. Which parent or recovery authority may change `key_policy`, and must weakening the policy have a delay?

Resolve outstanding decisions and convert them into consensus test vectors before activation.

## 22. Implementation and release work breakdown

The implementation sequence below is not an activation checklist. Release requires the acceptance gates above.

1. Cryptographic provider abstraction and ML-DSA-65 test vectors.
2. Canonical public key and quantum signature digest library.
3. Protocol feature, transaction extension, and signature variant.
4. Consensus state object, snapshots, undo, and state-history support.
5. Authorization integration and explicit migration/recovery system operations.
6. P2P/API admission budgets, verification pool, cache, and metrics.
7. Wallet key lifecycle, backup, signer APIs, and CLI support.
8. Replay, fork, mixed-mode, abuse, and performance test suites.
9. Staged testnet activation and security review.

### Software wallet and CLI workflow (feature branch)

Use an isolated network with the feature already active. The commands do not
activate it. Configure both the node URL and a trusted local wallet Unix socket.
The first version handles one directly keyed permission per command, not hardware
signers, delegated permissions, or threshold signing.

1. Run `fucli wallet create_key ML-DSA-65` in the unlocked software wallet.
   The result is a canonical base64 **public** key. Back up the encrypted wallet
   and password before binding it. Legacy key exports do not include PQ seeds.
2. Run `fucli quantum bind alice@active PUBLIC_KEY --policy reuse`. The current
   K1/R1 key authorizes binding. Verify the transition state using `get account`.
3. Run `fucli quantum finalize alice@active`. The wallet signs the same
   transaction with the legacy key and the bound ML-DSA key. Only successful
   finalization cuts over that permission.
4. Run `fucli quantum action alice@active CONTRACT ACTION JSON`. The client
   resolves the current key, generation, and epoch from the selected node.
   The key selector is local wallet RPC metadata, not transaction data.
5. To rotate, generate and back up another key, then add `--next-key NEXT`
   to the action. With the default `strict` policy this is required on
   finalization **and** every subsequent action. Treat an RPC acceptance as
   provisional: retain the previous key across forks and re-read chain state
   before signing a replacement. A stale claim must not be blindly retried.

All three quantum commands accept `-d` to sign without broadcasting. Wallet
files containing PQ seeds require a PQ-aware fuwal; legacy-only wallet files
retain their original format. Do not rely on an old backup to restore a key
generated after that backup. Run `python3 tests/qsa_wallet_e2e.py BUILD_DIR`
with matching funod, fuwal and fucli binaries to exercise a disposable chain.

**Wallet durability.** Creating the first new PQ key converts the encrypted JSON wallet
in place using an exclusive temporary file, fsync, atomic rename, and directory fsync.
Existing V1 PQ seeds are included in that conversion. Subsequent keys use individual
SQLite transactions with rollback journaling and synchronous EXTRA. Each seed is sealed
under a random wallet key (AES-256-GCM-SIV); its binary public-key fingerprint is
authenticated as associated data. The wallet key stays inside the password-encrypted
metadata. The wallet database is not a plaintext seed export. Copy it for backup while
fuwal is stopped cleanly, not while a writer or crash-recovery journal is active.
Old fuwal binaries cannot read the converted wallet. Rehearse restore before migration.

Binding and rotation require the destination key in an unlocked software wallet. fuwal
tests the actual signer using a random challenge in the separate `FLON-QS-POP-v1`
domain; no challenge, proof or current public key is added to ordinary transactions.
Unsupported external signers fail closed. No key is auto-deleted. Only after irreversible
confirmation, reconciliation of all permissions/chains using the key, and a verified
backup should the operator explicitly run `wallet remove_key PUBLIC_KEY`. Removal
does not purge existing backups or establish forensic erasure.

**Rollout order.** This development revision changes the feature digest and writes QSA
snapshot version 10. Do not mix with previously activated experimental v9 chains;
use a fresh test chain (pre-activation v8 snapshots remain supported). Stage matching
node and system-contract binaries before activation. Activate the node feature first
to enable the new WASM imports, then update flon.msig before migrating permissions.
During that window the old reference msig cannot count migrated levels with the legacy
authorization query. The new contract treats untagged votes as generation zero and
revalidates each provided vote at execution. Rotations do not advance approval generation.
Neither build nor test deploys anything to a public chain.

The default E2E uses the real preactivation requirement; `--fast` selects the isolated
producer-scheduling shortcut. Pass `--msig DIR` with the freshly built flon.msig
WASM/ABI for the actual proposal cutover test. Add `--old-msig DIR` with the previous
WASM/ABI to create and approve proposals before the contract upgrade; the test keeps
their table rows across deployment. Use `--cdt PATH_TO_CDT_CPP` if CDT is not on PATH.
Exercise storage faults and measure
local insertion latency with `python3 tests/qsa_wallet_storage.py PATH_TO_FUWAL --count 10000`.

### RWID V1 migration gate (off-chain signer policy)

Before enabling bindings, the operator must identify the authoritative RWID DAO for the
chain and independently review its deployed code and V1 table layout. Set
`qsa-rwid-dao` and `qsa-rwid-code-hash` on the chain API and configure fuwal's
`qsa-rwid-node = http://127.0.0.1:PORT` to a trusted local node. A missing registry
is **unknown**, not an empty registry. Do not configure this single-registry V1 adapter
for an installation with multiple registries or off-chain recovery commitments that
are not represented there. Do not pin a test fixture on a production network.

`POST /v1/chain/qsa_rwid_preflight` takes `{"actor":"alice","permission":"active"}`.
It reads one node view, checks the configured code hash, initialized singleton and
freshness, then tests V1 enrollment, pending registration, managed active authority,
owner delegation, and the account/pending composite order index. Nonempty unresolved
owner delegations are not clearance. V1 restores active via owner; an unrelated custom
permission is not labelled protected solely because the account has an active recovery
order. This is not a recursive dependency audit of other contract systems.

Only `decision=clear` for the expected chain and permission permits signing. fucli
checks the selected node; fuwal independently queries its configured node for every
structured bind transaction, including direct wallet RPC calls. The node signer
does not sign bindings. Failures do not disable ordinary signing or cancellation.
This is not consensus: offline/private signers, digest-only signers and already signed
transactions are outside the gate. Restrict signing RPCs to trusted clients. State can
change after the check: recovery enrollment and migration operators must reconcile
in-flight operations and wait for irreversibility before promising a final state.

During transition, run `fucli quantum cancel alice@active` using the original legacy
authority. It submits the current generation, not a reset by owner. Confirm the
canonical permission is legacy again before resuming the recovery order. Cancellation
does not delete an order, approve it, or reset the key after finalization. Run
`tests/qsa_wallet_e2e.py BUILD --rwid /path/to/rwid.contracts/build/contracts`
with Python to exercise the actual DAO and owner contracts (or configure
`-DQSA_RWID_CONTRACTS=/path/to/rwid.contracts/build/contracts` for CTest).

## 23. References

- [NIST FIPS 204: Module-Lattice-Based Digital Signature Standard](https://doi.org/10.6028/NIST.FIPS.204)
- Existing transaction model: `libraries/chain/include/eosio/chain/transaction.hpp`
- Existing permission model: `libraries/chain/include/eosio/chain/permission_object.hpp`
- Existing authorization flow: `libraries/chain/authorization_manager.cpp`
- Existing protocol feature framework: `libraries/chain/include/eosio/chain/protocol_feature_manager.hpp`
