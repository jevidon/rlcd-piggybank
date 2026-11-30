# Liquid L-BTC balance from a stock Elements Core node (JSON-RPC), plus the Esplora REST equivalent

Research notes for the ESP32 piggy bank (watch-only, shows one Liquid wallet's L-BTC balance).
Written 2026-11-22. Scope: how the device talks to the node. The device-side crypto (SLIP-77 blinding key,
ECDH, rangeproof rewind, Elements transaction parsing) is in `main/liquid.c`; its API is documented in `main/liquid.h`.
This document says what bytes the device gets and from where, and which `liquid.h` call consumes them.

## How to read this document

- **Target version:** `elements-23.3.4`, the latest stable release (tag published 2026-09-09, commit `ca172806f66f`).
  Section 2.9 lists what differs in `elements-23.4.0rc3` and `elements-29.4.1rc1`.
- **Source citations:** "`path` Lnnn" means the file in `github.com/ElementsProject/elements` at tag `elements-23.3.4`,
  around line nnn, unless another tag or repository is named. Line numbers are approximate (±5).
- **[unverified on a node]**: I read this in source code or docs. Nobody has run it against an Elements node.
  No Elements binary was run for this research.
- **[checked on liquid.network 2026-11-22]**: I sent the request to the public `https://liquid.network/api` and
  pasted the real response (long hex shortened). **[checked on blockstream.info 2026-11-22]**: the same for
  `https://blockstream.info/liquid/api`.
- **[estimate]**: a number I worked out myself. It is not from a source.
- All keys and descriptors in the examples are public test data. They use the ELIP-150 test xpub
  `xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMwAdkxj3ZuxV27CprR9LgpeyGmXUbC6wb7ERfvrnKZjXoUmmDznezpbZb7ap6r1D3tgFxHmwMkQTPH`
  and the ELIP-150 SLIP-77 master blinding key `b2396b3ee20509cdb64fe24180a14a72dbd671728eaa49bac69d2bdecb5f5a04`.
  The fingerprint `00000000` is a placeholder.
- The L-BTC asset id (display byte order) is `6f0279e9ed041c3d710a9f57d0c02928416460c4b722ae3457a11eec381c526d`.

---

## 1. Summary and recommendation

### Key findings

1. **`scantxoutset` works with Liquid confidential outputs, but it does not return everything the device needs to unblind.**
   For each confidential unspent output, Elements 23.3.4 returns these fields:
   `txid`, `vout`, `scriptPubKey`, `desc`, `amountcommitment`, `assetcommitment`, `height`.
   For explicit outputs, `amount` replaces `amountcommitment` and `asset` replaces `assetcommitment`.
   It returns **no nonce commitment, no rangeproof, no blockhash and no coinbase flag**.
   The nonce is missing because the Elements chainstate does not store it at all: `TxOutCompression` serializes only
   value, asset and script (`src/compressor.h` L153–156). So the device always needs the raw transaction:
   `getblockhash <height>`, then `getrawtransaction <txid> false <blockhash>`. **[unverified on a node]**
2. **Ranged descriptors work, so the device does not need to derive addresses.**
   Example: `{"desc":"wpkh([00000000/84h/1776h/0h]xpub.../0/*)","range":[0,999]}`.
   The node derives the scripts. Each unspent's `scriptPubKey` is the exact input to the SLIP-77 HMAC.
   Each unspent's `desc` carries the full derivation path, e.g. `wpkh([00000000/84'/1776'/0'/0/7]03…)#…`,
   so the device can also read the chain and index. **[unverified on a node]**
3. **Descriptor names:** `wpkh(...)`, `sh(wpkh(...))`, `pkh`, `combo`, `addr`, `raw`, `wsh`, `multi`/`sortedmulti` and `tr` are accepted.
   **`elwpkh`, `elsh`, `ct(...)` and `slip77(...)` do not exist in Elements Core**, in 23.3.4 or in 29.4.1rc1.
   They fail with `'<expr>' is not a valid descriptor function`.
   **Multipath `<0;1>` is not supported in 23.3.4**: it fails as an invalid key path. Use one scan object per chain.
   Multipath parsing exists in 29.4.1rc1. **[unverified on a node]**
4. **`addr()` accepts confidential addresses** (`lq1…`, `VJL…`) as well as unconfidential ones (`ex1…`, `G…`/`Q…`).
   The blinding pubkey is dropped and only the scriptPubKey is matched. **[unverified on a node]**
5. **`getrawtransaction <txid> false <blockhash>` does not need `-txindex`.** It reads the block from disk.
   On a pruned node it fails with `-1 "Block not available"` once that block is pruned.
   If the transaction is not in that block, it fails with `-5 "No such transaction found in the provided block. Use gettransaction for wallet transactions."`.
   Pruning and `-txindex` cannot be used together. **[unverified on a node]**
6. **`scantxoutset` sees confirmed outputs only.** It reads the on-disk chainstate after a forced flush and does not
   look at the mempool. Outputs already spent in the mempool still count as unspent until the next block.
   Liquid makes a block every 60 s (`src/chainparams.cpp` L1096), so the delay is about one block. **[unverified on a node]**
7. **Run time and locks:** each call walks the whole UTXO set. `cs_main` is held only for the flush and to create the
   cursor; the walk itself runs without it. Only one scan can run node-wide (`"Scan already in progress"`).
   I found no public figure for the size of Liquid's UTXO set. Measure it on the node (checklist item 3).
8. **Watch-only wallet:** Elements 23.3.4 `importdescriptors` takes only Bitcoin-style descriptors (`wpkh`, `sh(wpkh)` and so on).
   **It does not accept `ct(slip77(...),elwpkh(...))` in any release**. The Elements descriptors tracking issue #944
   ("add … slip77 key wrappers") is still open.
   The working route is a wallet plus **`importmasterblindingkey <slip77 master key hex>`**. The master blinding key is
   stored per wallet, not per descriptor. Unblinding uses HMAC-SHA256(master key, scriptPubKey), which is exactly SLIP-77
   (`src/wallet/wallet.cpp` L4070–4092). Elements' own tests exercise `importmasterblindingkey` only on legacy wallets.
   Descriptor-wallet unblinding is therefore **untested upstream** and must be checked (checklist items 9–11). **[unverified on a node]**
9. **Legacy wallets are still the default in 23.3.4.** `createwallet` has `descriptors` default `false`
   (`src/wallet/rpc/wallet.cpp` L317), and the 23.2.1 release notes say Elements is keeping legacy as the default.
   `getbalances` returns per-asset maps keyed by label: `{"mine":{"trusted":{"bitcoin":…},"untrusted_pending":{…},"immature":{…}}}`.
   The wallet does see the mempool: `untrusted_pending` holds incoming unconfirmed coins. **[unverified on a node]**

### Recommendation (details in section 5)

**Use the stateless `scantxoutset` flow (section 2).** Under this flow:

- The node runs stock Elements 23.3.4 with **`prune=0`**.
- `-txindex` is not needed.
- The device has its own RPC user, restricted with `rpcwhitelist`.
- The device keeps the master blinding key; the node never sees it.
- The device derives no addresses.
- The device rewinds each rangeproof only once, the first time it sees a new outpoint, and caches the result by outpoint.

It pays for this with a full UTXO-set walk per poll and no mempool visibility, which is about one minute on Liquid.

Switch to the watch-only descriptor wallet (section 4) if either of these holds:
- the measured scan time on the owner's hardware is too long for the poll interval;
- the owner wants unconfirmed incoming coins on the display.

The wallet route is only usable after checklist items 9–11 pass.

---

## 2. `scantxoutset` flow

### 2.0 Transport (all calls)

- **Request:** HTTP `POST /` (wallet calls go to `POST /wallet/<name>`) to the node's RPC port, with HTTP Basic auth
  (`rpcauth`/`rpcuser`). The default RPC port for `liquidv1` is **7041** (`src/chainparamsbase.cpp` L92).
  By default the RPC server listens on localhost only. A LAN device needs `rpcbind=<node LAN IP>` and
  `rpcallowip=<LAN subnet>` in `elements.conf`. **[unverified on a node]**
- **Body:** JSON-RPC 1.0 style, `{"jsonrpc":"1.0","id":"<any>","method":"<name>","params":[...]}`.
- **Reply** (`src/rpc/request.cpp` L38–48): `{"result": <value>, "error": null, "id": "<same id>"}`.
  On error the reply is `{"result": null, "error": {"code": <int>, "message": "<text>"}, "id": …}`.
  It comes with **HTTP 500**, or 404 for an unknown method and 400 for an invalid request (`src/httprpc.cpp` L81–87).
  The device must read the body even when the status is 500. **[unverified on a node]**
- **Other HTTP-level failures:**
  - 401, empty body: bad credentials (`src/httprpc.cpp` L158/174).
  - 403: method not on the user's `rpcwhitelist` (L191/199).
  - 503 `"Work queue depth exceeded"`: more than 16 queued requests (`src/httpserver.cpp` L271; `DEFAULT_HTTP_WORKQUEUE=16`, `DEFAULT_HTTP_THREADS=4` in `src/httpserver.h` L11–12).

  **[unverified on a node]**
- **While the node is starting**, every call returns error **-28** (`RPC_IN_WARMUP`) with a status text such as
  "Loading block index…" (`src/rpc/server.cpp` L457). **[unverified on a node]**
- **Timeouts:** the server's `-rpcservertimeout` defaults to 30 s (`src/httpserver.h` L13). `elements-cli` uses a
  900 s client timeout (`src/bitcoin-cli.cpp` L47). I did not confirm whether a scan longer than 30 s is ever cut off
  by the server timeout (checklist item 4). The device's HTTP client should allow at least several minutes for
  `scantxoutset`. **[unverified on a node]**
- **Restricting the device user (recommended).** Example:
  `rpcauth=piggy:<salt>$<hash>` with
  `rpcwhitelist=piggy:getblockchaininfo,getbestblockhash,scantxoutset,getblockhash,getrawtransaction`
  (option defined in `src/init.cpp` L598).
  Caution: once any `rpcwhitelist` is set, `-rpcwhitelistdefault` turns on. **Every user without a whitelist then gets
  HTTP 403 for everything** (`src/httprpc.cpp` L269, L188–191). So whitelist the owner's own user as well, or set
  `rpcwhitelistdefault=0`. **[unverified on a node]**

### 2.1 Step 0 (optional, recommended): node health check

```json
{"jsonrpc":"1.0","id":"bci","method":"getblockchaininfo","params":[]}
```

Fields used: `blocks`, `headers`, `bestblockhash`, `initialblockdownload`, `pruned`, and `pruneheight` (present only
when pruned) (`src/rpc/blockchain.cpp`, getblockchaininfo body, pushKV lines). If `initialblockdownload` is `true`,
the balance would be stale: show "syncing" and do not scan. If `pruned` is `true`, warn: old coins cannot be unblinded (see 2.3).
**[unverified on a node]**

### 2.2 Step 1: `scantxoutset start`

**Request.** One scan object per chain, because multipath does not exist in 23.3.4:

```json
{"jsonrpc":"1.0","id":"scan","method":"scantxoutset","params":["start",[
  {"desc":"wpkh([00000000/84h/1776h/0h]xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMwAdkxj3ZuxV27CprR9LgpeyGmXUbC6wb7ERfvrnKZjXoUmmDznezpbZb7ap6r1D3tgFxHmwMkQTPH/0/*)","range":[0,999]},
  {"desc":"wpkh([00000000/84h/1776h/0h]xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMwAdkxj3ZuxV27CprR9LgpeyGmXUbC6wb7ERfvrnKZjXoUmmDznezpbZb7ap6r1D3tgFxHmwMkQTPH/1/*)","range":[0,999]}
]]}
```

For a P2SH-wrapped wallet, use `sh(wpkh([00000000/49h/1776h/0h]xpub…/0/*))` and the same pattern for `/1/*`.

**Building the scan objects from the owner's `ct()` descriptor (device side).** Elements Core does not parse
`ct(...)`, `slip77(...)` or `el*` (see the table below), so the device sends the plain Bitcoin-style inner descriptor:
drop `ct(slip77(<hex>),` and its closing `)`, turn `elwpkh(` into `wpkh(` and `elsh(wpkh(` into `sh(wpkh(`, split
`/<0;1>/*` into one object ending `/0/*` and one ending `/1/*`, and drop the `#checksum` (it belongs to the `ct()`
string and would not match; the checksum is optional here). The key itself (`[fp/84h/1776h/0h]xpub…`) is passed
unchanged. The master blinding key never leaves the device. `liquid_desc_parse()` already checks all of this
syntax; the rewrite is plain string work for the integration code.
The checksum is optional for `scantxoutset`: the code calls `Parse(desc_str, provider, error)` with
`require_checksum=false` (`src/rpc/util.cpp` L1048; default in `src/script/descriptor.h` L159). If a checksum is
given, it is checked. **[unverified on a node]**

**Accepted scan object forms** (`EvalDescriptorStringOrObject`, `src/rpc/util.cpp` L1028–1065):

- A plain descriptor string, e.g. `"addr(ex1q…)"` or `"raw(0014…)"`. If the string is ranged, the default range
  applies: **`[0,1000]` inclusive, i.e. 1001 indices** (`range = {0, 1000}` at L1031).
- An object `{"desc": "...", "range": N}` (means `[0,N]`) or `{"desc":"...","range":[a,b]}`.
  If the descriptor is not ranged, `range` is ignored and forced to `0..0` (L1052–1055).
- Anything else gives `-8 "Scan object needs to be either a string or an object"`.
  An object without `desc` gives `-8 "Descriptor needs to be provided in scan object"`.

**[unverified on a node]**

**Descriptor functions the 23.3.4 parser knows** (`ParseScript`, `src/script/descriptor.cpp` L1037–1235):
`pk`, `pkh`, `combo`, `multi`, `sortedmulti`, `wpkh`, `sh`, `wsh`, `addr`, `tr`, `raw`.

| Descriptor | Accepted by 23.3.4? | Source / error |
|---|---|---|
| `wpkh(xpub…/0/*)` | yes | L1117 |
| `sh(wpkh(xpub…/0/*))` | yes | L1126 then L1117 in P2SH context |
| `addr(ex1…)`, `addr(G…)`/`addr(Q…)` | yes | L1142, `DecodeDestination` |
| `addr(lq1…)`, `addr(VJL…)` (confidential) | yes. The blinding pubkey is parsed and then ignored for matching | `DecodeDestination` (`src/key_io.cpp` L145–) returns e.g. `PKHash(hash, blinding_pubkey)`. `AddressDescriptor::MakeScripts` uses `GetScriptForDestination`, which builds the plain script (`src/script/descriptor.cpp` L677; `src/script/standard.cpp` L313–316) |
| `elwpkh(…)`, `elsh(wpkh(…))` | **no** | `-5 "'elwpkh(xpub…)' is not a valid descriptor function"` (L1233) |
| `ct(slip77(…),…)` | **no** | `-5 "'ct(slip77(…),…)' is not a valid descriptor function"` |
| `wpkh(xpub…/<0;1>/*)` (multipath) | **no** | `ParseKeyPath` (L909–929) accepts only uint32 with `'`/`h`, so the result is `-5 "Key path value '<0;1>' is not a valid uint32"` |
| hardened wildcard `…/*h` with an xpub | no | `-5 "Cannot derive script without private keys: '<desc>'"` (`src/rpc/util.cpp` L1060) |
| `ypub`/`zpub` (SLIP-132) | no | Only the `xpub` version bytes `0488B21E` are valid on liquidv1 (`src/chainparams.cpp` L1123). Convert SLIP-132 keys to `xpub` first |

All rows are **[unverified on a node]**. The full ELIP-150 / el-descriptor search was done three ways:
grep of the 23.3.4 tree (no `slip77`, `elwpkh` or `ct(`), GitHub code search on `master` (0 hits for `slip77` and for `elwpkh`),
and the list of descriptor functions at `elements-29.4.1rc1`:
`addr combo multi multi_a pk pkh raw rawtr sh sortedmulti sortedmulti_a tr wpkh wsh`.

**Limits** (`ParseDescriptorRange`, `src/rpc/util.cpp` L1012–1026; `scantxoutset`, `src/rpc/blockchain.cpp` L2662–2865):

- `range` must be `N` or `[a,b]`. Otherwise: `-8 "Range must be specified as end or as [begin,end]"`.
- `a > b` gives `-8 "Range specified as [begin,end] must not have begin after end"`.
- `a < 0` gives `-8 "Range should be greater or equal than 0"`.
- `b >= 2^31` gives `-8 "End of range is too high"`.
- `b >= a + 1000000` gives `-8 "Range is too large"`. So the maximum is **1,000,000 indices per scan object**.
- **No limit on the number of scan objects** appears in the code. All derived scripts go into one `std::set<CScript>` of needles.
- **One scan at a time, node-wide.** A second `start` while one is running gives
  `-8 "Scan already in progress, use action \"abort\" or \"status\""` (L2759). This also applies to scans from other clients.
- `start` without the array gives `-1 "scanobjects argument is required for the start action"` (L2763).
  Any other action word gives `-8 "Invalid command"` (L2860).
- **`status`**: `{"jsonrpc":"1.0","id":"st","method":"scantxoutset","params":["status"]}`. It returns `null` when no scan
  is running, otherwise `{"progress": <0–100>}`. Progress is estimated from the first two bytes of the current txid
  and updated every 256 entries (L2618–2622).
- **`abort`**: `{"jsonrpc":"1.0","id":"ab","method":"scantxoutset","params":["abort"]}`. It returns `true` if a scan
  was running (that scan then stops with `success:false`) and `false` otherwise. The abort flag is checked every
  8192 entries (L2612–2617).
- `status` and `abort` only make sense on a **second** HTTP connection, because `start` blocks until it finishes.

All limits above are **[unverified on a node]**.

**Response.** Elements-mode branch, quoted from `src/rpc/blockchain.cpp` L2830–2857 @elements-23.3.4:

```cpp
UniValue unspent(UniValue::VOBJ);
unspent.pushKV("txid", outpoint.hash.GetHex());
unspent.pushKV("vout", (int32_t)outpoint.n);
unspent.pushKV("scriptPubKey", HexStr(txo.scriptPubKey));
unspent.pushKV("desc", descriptors[txo.scriptPubKey]);
if (txo.nValue.IsExplicit()) {
    unspent.pushKV("amount", ValueFromAmount(txo.nValue.GetAmount()));
} else {
    unspent.pushKV("amountcommitment", HexStr(txo.nValue.vchCommitment));
}
if (txo.nAsset.IsExplicit()) {
    unspent.pushKV("asset", txo.nAsset.GetAsset().GetHex());
} else {
    unspent.pushKV("assetcommitment", HexStr(txo.nAsset.vchCommitment));
}
unspent.pushKV("height", (int32_t)coin.nHeight);
...
result.pushKV("unspents", unspents);
result.pushKV("total_unblinded_bitcoin_amount", ValueFromAmount(total_in_explicit_parent));
```

The top-level fields `success`, `txouts`, `height` and `bestblock` are pushed before this (L2801–2804).

**Illustrative response.** I built this from the code; it is **not a real node response**. Hex values are placeholders,
and the confidential commitments are copied from the real liquid.network output in section 6.

```json
{"result":{
  "success":true,
  "txouts":1234567,
  "height":4155600,
  "bestblock":"<64 hex: tip block hash>",
  "unspents":[
    {"txid":"53ef4536a9fc50d9a0ac5468b2cb03e550d5d01495f60aa67157c9d58b3e5702",
     "vout":1,
     "scriptPubKey":"0014<40 hex>",
     "desc":"wpkh([00000000/84'/1776'/0'/0/7]03<64 hex>)#<8 chars>",
     "amountcommitment":"083412b09a08e42eac2328e0d64b201ca54744ac5581ead6c71c51b9c71f51d445",
     "assetcommitment":"0b1f7cc293673327c275b9f443786437ef8c6cad0871cbefab0ed6c44b0ed38e0b",
     "height":4155536},
    {"txid":"<64 hex>",
     "vout":0,
     "scriptPubKey":"0014<40 hex>",
     "desc":"wpkh([00000000/84'/1776'/0'/1/2]02<64 hex>)#<8 chars>",
     "amount":0.00100000,
     "asset":"6f0279e9ed041c3d710a9f57d0c02928416460c4b722ae3457a11eec381c526d",
     "height":4150000}
  ],
  "total_unblinded_bitcoin_amount":0.00100000
},"error":null,"id":"scan"}
```

Field notes. All are **[unverified on a node]**.

- **`success`** is `false` if the scan was aborted or a cursor read failed. **The code still pushes whatever partial
  `unspents` it collected** (L2800–2857). Treat `success:false` as "no result".
- **`txouts`** is the number of UTXO entries walked. This is the Liquid UTXO-set size, measured for free.
- **`height` / `bestblock`** are the tip when the cursor was created.
- **`unspents` order:** they come from a `std::map<COutPoint, Coin>`, so they are sorted by outpoint (txid in internal
  byte order, then vout). They are **not** sorted by height or by index.
- **`txid`** is in display (RPC) byte order.
- **`amountcommitment`** is 33 bytes hex with prefix `08`/`09`. **`assetcommitment`** is 33 bytes hex with prefix `0a`/`0b`.
  These are the same encodings as Esplora's `valuecommitment`/`assetcommitment`.
- An output can mix kinds, e.g. an explicit asset with a confidential amount. Each pair is reported independently.
- **`amount`** (explicit only) is a JSON number in L-BTC with 8 decimals (`ValueFromAmount`).
  Parse it as a decimal string to satoshis. Do not go through a float.
- **`asset`** (explicit only) is `CAsset::GetHex()`, i.e. display byte order: the same string as the well-known L-BTC id.
- **`desc`** is `InferDescriptor(script, provider)->ToString()` (L2775). It carries the full key origin:
  - The origin is built by `BIP32PubkeyProvider::GetPubKey` (`src/script/descriptor.cpp` L337–) and
    `OriginPubkeyProvider` (L202–208). It is recorded during expansion (L639) and printed by `InferPubkey` (L1237–1245).
  - With an origin `[fp/84h/1776h/0h]`, the output is `[fp/84'/1776'/0'/<chain>/<index>]`.
    Hardened steps are printed with `'` (`FormatHDKeypath`, `src/util/bip32.cpp` L53–61).
  - Without an origin, the fingerprint is the xpub's own key fingerprint and the path is `/<chain>/<index>`.
    The Elements test `test/functional/rpc_scantxoutset.py` L119–121 asserts exactly this form,
    e.g. `pkh([0c5f9a1e/1/1/1500]03…)#vchwd07g`.
  - For `sh(wpkh(...))` the output is `sh(wpkh([…]…))#…`.
  - For `addr()`/`raw()` inputs it is `addr(<unconfidential address>)#…` or `raw(<hex>)#…`
    (`InferScript` fallback, `src/script/descriptor.cpp` L1353–1359).
  - **The device can read `<chain>/<index>` from the last two origin path elements.**
    Accept both `'` and `h`, because 29.x may print `h` (it has an `apostrophe` flag, see 2.9).
- **Missing fields:** there is **no `blockhash`, `coinbase`, `confirmations`, nonce commitment, rangeproof or
  surjection proof**. The nonce cannot be returned: the chainstate `Coin` is serialized with `TxOutCompression`
  (`src/coins.h` L60–65), which writes only `nValue`, `nAsset` and `scriptPubKey` (`src/compressor.h` L153–156).
  The output witness (rangeproof) is never in the UTXO set.
- **`total_amount` is not returned in Elements mode.** Only `total_unblinded_bitcoin_amount` is, and it sums
  **explicit** L-BTC outputs only. The 23.3.4 help text wrongly lists `total_amount` and lists
  `total_unblinded_bitcoin_amount` inside the `unspents` array; 23.4.0rc3 fixes the help text.
- **Explicit outputs are covered by an upstream test.** The Elements functional test checks
  `total_unblinded_bitcoin_amount` for `pkh`, `wpkh`, `sh(wpkh)`, `combo`, `addr` and ranged xpub/xprv descriptors
  using explicit outputs only (`test/functional/rpc_scantxoutset.py` L74–116). **No upstream test covers the
  confidential branch** (`amountcommitment`/`assetcommitment`).

### 2.3 Step 2: fetch the raw transaction for each **new** outpoint

The device caches unblinding results by `txid:vout`. It fetches only outpoints it has not seen before.

**2.3a `getblockhash`** (`src/rpc/blockchain.cpp` L920–945):

```json
{"jsonrpc":"1.0","id":"bh","method":"getblockhash","params":[4155536]}
```
```json
{"result":"50082cf5261ee816a58ac3df14aef01d8cce633ea1d0b1ffc962e6e318fb6dec","error":null,"id":"bh"}
```

The result is a 64-hex string. If the height is greater than the tip or negative:
`-8 "Block height out of range"` (L941). **[unverified on a node]**
(The example hash is the real hash of Liquid block 4155536, as reported by liquid.network.)

**2.3b `getrawtransaction` with blockhash** (`src/rpc/rawtransaction.cpp` L150–308; `GetTransaction` in
`src/node/transaction.cpp` L125–156):

```json
{"jsonrpc":"1.0","id":"tx","method":"getrawtransaction","params":["53ef4536a9fc50d9a0ac5468b2cb03e550d5d01495f60aa67157c9d58b3e5702",false,"50082cf5261ee816a58ac3df14aef01d8cce633ea1d0b1ffc962e6e318fb6dec"]}
```
```json
{"result":"0200000001…<whole tx, Elements serialization, hex>…","error":null,"id":"tx"}
```

Behaviour, from the code. All points are **[unverified on a node]**.

- **When a blockhash is given:**
  - The mempool is skipped (`if (mempool && !block_index)` at L127).
  - If `-txindex` is on, it is tried first.
  - Otherwise the code calls `ReadBlockFromDisk` and does a linear search of that block's transactions (L144–154).
  - **So `-txindex` is not required.** The cost is reading one block from disk. Liquid blocks are usually small.
- **Without a blockhash and without `-txindex`**, only mempool transactions are found. Error:
  `-5 "No such mempool transaction. Use -txindex or provide a block hash to enable blockchain transaction queries. Use gettransaction for wallet transactions."` (L290, L296).
- **Unknown blockhash:** `-5 "Block hash not found"` (L269).
- **Pruned block:** pruning clears `BLOCK_HAVE_DATA`, so the result is **`-1 "Block not available"`** (L284–286).
  On a pruned node this hits **every coin older than the prune window**. Such coins can never be unblinded through
  RPC, because the rangeproof exists only in the block.
- **`txid` not in that block**, or the block file failed to read: `-5 "No such transaction found in the provided block. Use gettransaction for wallet transactions."` (L288, L296).
  This can happen after a reorg between `scantxoutset` and `getblockhash`. Retry on the next poll.
- **Pruning and `-txindex` cannot be combined:** `"Prune mode is incompatible with -txindex."` (`src/init.cpp` L909–911).
- **Result format:**
  - `verbose=false` gives `EncodeHexTx(tx, RPCSerializationFlags())`. That includes the witness section, and so
    the per-output rangeproofs and surjection proofs, **unless the node runs with `-rpcserialversion=0`**.
    `-rpcserialversion=0` strips all witness data and makes unblinding impossible (`src/rpc/server.cpp` L540–546;
    default 1 in `src/rpc/server.h` L19).
  - In Elements serialization, the witnesses come **after** `nLockTime`, input witnesses first, then output witnesses
    (`src/primitives/transaction.h` ~L450–471; `doc/elements-tx-format.md`).
  - `verbose=true` JSON shows `commitmentnonce`, `valuecommitment`, `assetcommitment` and `surjectionproof` per vout,
    but **not the rangeproof bytes** (`src/core_write.cpp` L370–396). Use `verbose=false`.

**Notes for the crypto side** (from `src/blind.cpp` L108–175, `UnblindConfidentialPair`). **[unverified on a node]**

- The rewind nonce is `SHA256( secp256k1_ecdh(default hash) )`, i.e. a second SHA256 over libsecp's ECDH output (L122–123; `CKey::ECDH` in `src/key.cpp` L214–221).
- The `extra_commit` passed to `secp256k1_rangeproof_rewind` is the raw scriptPubKey.
- The 64-byte message is asset id (32 bytes, **internal byte order**) followed by the asset blinding factor.
  Compare the recovered asset with the **byte-reversed** display id:
  `6d521c38ec1ea15734ae22b7c46064412829c0d0579f0a713d1c04ede979026f` is L-BTC in internal order.
- The SLIP-77 per-script key the node wallet would use is `HMAC_SHA256(key=master_blinding_key, msg=scriptPubKey bytes without length prefix)`
  (`src/wallet/wallet.cpp` L4083–4085). This matches SLIP-77.

### 2.4 Per-step failure cases (summary)

| Step | Condition | Response | Device action |
|---|---|---|---|
| any | bad credentials / not whitelisted | HTTP 401 / HTTP 403, empty body | configuration error, stop |
| any | node starting | `-28` + status text | retry later |
| any | work queue full | HTTP 503 | retry later |
| 0 | `initialblockdownload:true` | normal result | show "node syncing", skip scan |
| 1 | another scan running | `-8 Scan already in progress…` | retry after a delay. Never send `abort`: it would kill someone else's scan |
| 1 | bad descriptor | `-5 <parser error>` | configuration error |
| 1 | bad range | `-8 Range…` | configuration error |
| 1 | aborted / cursor error | `success:false` (partial `unspents`) | discard, keep last balance |
| 1 | HTTP client timeout | connection closed | increase timeout. Check `scantxoutset status` from a second connection |
| 2a | height beyond tip (reorg) | `-8 Block height out of range` | rescan next poll |
| 2b | pruned block | `-1 Block not available` | mark coin "cannot unblind". Tell the owner the node must be unpruned |
| 2b | tx not in block (reorg) | `-5 No such transaction found in the provided block…` | retry next poll |
| 3 | rewind fails (not our blinding key, or not blinded to SLIP-77 key) | (device side) | count as unknown. Show a warning flag. Do not count it as 0 silently |

All rows are **[unverified on a node]**.

### 2.5 Timing, locking, resource use

What the source shows. All points are **[unverified on a node]**.

- `scantxoutset start` takes `cs_main` only to run `ForceFlushStateToDisk()`, create the LevelDB cursor and read the
  tip (L2787–2797). The walk (`FindScriptPubKey`, L2603–2630) runs **without `cs_main`** on the cursor's snapshot,
  so block validation continues during a scan.
- Each scan is one full walk over every UTXO, deserializing each `Coin` and doing a `std::set` lookup of its script.
  The cost grows with **UTXO-set size**, not with the number of scripts searched; set lookup is logarithmic.
- Every call flushes the dirty coins cache to disk first. When polling every few minutes, each flush is small, but it
  is still a write per poll.
- One of the 4 RPC worker threads is busy for the whole scan.
- The node derives the scripts at the start. For `[0,999]` on two chains that is 2002 child keys, each re-derived from
  the xpub through the unhardened path (`BIP32PubkeyProvider::GetPubKey` without cache, L366–373). That is about
  4000 CKD operations. **[estimate]**: well under 1 s on desktop hardware, a few seconds at worst on a small ARM board.

What I could find on run time:

- Elements has no timing statement for `scantxoutset`, in either 23.3.4 or 29.4.1rc1.
- The Bitcoin Core PR author (#12196, 2018-05-19) wrote that a sweep "takes less then a minute" on Bitcoin mainnet.
- A user report in the same thread (2020-10-01, Bitcoin Core 0.20) says "1-2 minutes".
- Both figures are for Bitcoin's UTXO set at the time (tens of millions of entries). I found **no public figure for
  Liquid's UTXO-set size** (`gettxoutsetinfo` numbers for liquidv1 are not published anywhere I could find).
- **Measure it on the owner's node** (checklist items 3–4). Use `time elements-cli scantxoutset start …` and read `txouts`.
  `gettxoutsetinfo none` walks the same set and is a good proxy.

**Design consequence:** set the poll interval to at least about 10× the measured scan time (and at least 5 minutes).
Never run two scans in parallel.

### 2.6 What this flow cannot see

All points are **[unverified on a node]**.

- **Mempool.** Incoming unconfirmed coins appear only after the next block (about 60 s on Liquid).
  Coins spent in the mempool keep showing until the spending transaction confirms.
  (The PR #12196 author agrees: "It currently does not scan the mempool (hence the command name `scantxoutset`)".)
- **History / "address used" signal.** Spent outputs vanish, so there is no gap-limit signal. Section 3 gives the rule to use instead.
- **Coins on scripts outside the scanned range.** Same reason.

### 2.7 Where `gettxout` fits (not needed)

`gettxout <txid> <n>` prints `commitmentnonce` (`src/rpc/blockchain.cpp` ~L1530). For a **confirmed** coin, the coin
comes from the chainstate, which does not store the nonce (see 2.2), so this field should be an empty string.
Only mempool coins carry the nonce there. This is an inference from `src/compressor.h`; checklist item 8 checks it.
Either way, `gettxout` never returns the rangeproof, so the raw transaction is needed. **[unverified on a node]**

### 2.8 Per-poll sequence (device)

1. `getblockchaininfo`. Abort if in IBD.
2. `scantxoutset start` with both chain descriptors. Require `success:true`.
3. For each unspent:
   - read the chain/index from `desc`;
   - if `txid:vout` is cached, reuse it;
   - else run `getblockhash(height)`, then `getrawtransaction(txid,false,blockhash)`, then on the device
     (`main/liquid.h`):
     - `liquid_hex_decode()` the `result` string (in place is fine);
     - `liquid_tx_output(tx, len, vout, &info, &out)`, and check `info.txid` equals the unspent's `txid` and
       `out.script` equals its `scriptPubKey` (guards against a wrong or truncated response);
     - `liquid_blinding_key(master, scriptPubKey)` (SLIP-77 HMAC; no BIP32 derivation needed);
     - `liquid_unblind_txout(&out, priv, &res)` (ECDH with the output's nonce, range-proof rewind, asset check).
       This needs a task stack of at least `LIQUID_UNBLIND_STACK` (48 KB);
   - cache `{value_sat, asset, ok}` by `txid:vout`. `res.asset` is in display byte order: compare it with
     `LIQUID_LBTC_ASSET`.
4. Drop cache entries whose outpoint was not returned: they were spent.
5. Balance = sum of `value_sat` over entries whose asset is L-BTC.
   Explicit L-BTC entries use `amount`/`asset` directly (section 3).

### 2.9 Differences in later tags (brief)

- **`elements-23.4.0rc3`:** `scantxoutset` help text fixed (`total_amount` and `total_unblinded_bitcoin_amount` marked
  optional, top level). `getrawtransaction` verbose help gains `discountvsize`, `wtxid`, `fee` and others.
  `descriptor.cpp` is identical. No change to the device flow. **[unverified on a node]**
- **`elements-29.4.1rc1`** (pre-release). Sources: `src/rpc/blockchain.cpp` L2440–2635, `src/script/descriptor.cpp`,
  `src/rpc/util.cpp`, `src/wallet/rpc/wallet.cpp` at that tag. All points are **[unverified on a node]**.
  - Each `scantxoutset` unspent also carries **`coinbase`, `blockhash` and `confirmations`** (L2623–2626), so the
    `getblockhash` step can be skipped there.
  - **Still no nonce.** `TxOutCompression` is unchanged.
  - **Multipath `<0;1>` parses** (`ParseKeyPath` with `allow_multipath`, ~L1440). `scantxoutset`
    (`EvalDescriptorStringOrObject` loops over all parsed descriptors) and `importdescriptors` both expand it.
  - Key origins can be printed with `h` instead of `'` (`OriginPubkeyProvider` has an `apostrophe` flag).
  - **Still no `ct()`, `slip77()` or `el*` descriptors.**
  - `createwallet` defaults to `descriptors=true`. Legacy wallets need `-deprecatedrpc=create_bdb` (L364–366).
  - New `scanblocks` (needs `-blockfilterindex`) and `getdescriptoractivity` RPCs exist; 23.3.4 has neither.
  - From Bitcoin Core 28: requests with `"jsonrpc":"2.0"` get JSON-RPC 2.0 replies (HTTP 200 on errors). Keep
    sending `"1.0"` to get the same reply format on both versions. (Core behaviour; not checked in Elements 29 source.)

---

## 3. Scanning rule (no "address used" signal)

### Why a large fixed window is cheap

The node walks the whole UTXO set whatever the number of needles (2.5). Scanning indices 0..999 costs almost the same
as 0..19. The only extra cost is node-side key derivation. The response contains only matches. So use a generous
window, not a Bitcoin-style gap of 20. **[unverified on a node]**

### Recommended values

- **Receive chain `/0/*`: `[0, N]` with N = 999. Change chain `/1/*`: `[0, M]` with M = 999.**
  - This is the same size as Elements' own default scan range (1000, `src/rpc/blockchain.cpp` L2692).
  - It is also the descriptor wallet's keypool look-ahead (`DEFAULT_KEYPOOL_SIZE = 1000`,
    `src/wallet/scriptpubkeyman.h` L50).
  - It is 50× the gap limit of 20 used by common singlesig wallets. A wallet that hands out addresses sequentially
    therefore stays well inside the window.
- **Widen rule, K = 200:**
  - Keep a persisted high-water mark `high_c` per chain: the highest index ever seen in an unspent, read from `desc`.
  - If `high_c > end_c − K`, set `end_c = high_c + 1000`, persist it in NVS, and rescan on the next poll.
  - Never shrink the window.
  - K = 200 leaves room for up to 200 addresses that were handed out (and possibly used and spent) beyond the
    highest unspent one. That is ten times a 20-address gap limit.
- **Provisioning "deep scan":** once at setup, scan `[0, 9999]` on both chains to find the true high-water mark.
  This is a single scan; only node-side derivation is about 10× longer. Optionally repeat it once a day as
  `[end_c+1, end_c+10000]`.
  This covers the one case the window rule cannot detect: a wallet whose low indices are all spent and whose
  remaining coins sit above the window.
- **Manual override:** let the owner enter the wallet's current receive index. Seed `high_c` with it.
- **Range limit:** up to 1,000,000 indices per scan object. Stay far below it; derivation time grows linearly.

### Balance computation

- For each unspent with `success:true`:
  - **Explicit:** if `asset == "6f0279e9…526d"`, add `amount` (decimal L-BTC → satoshis).
  - **Confidential:** unblind on the device. If the rewind succeeds and the recovered asset is L-BTC, add the
    recovered value (satoshis). The range-proof message holds the asset in internal order (`6d521c38…79026f`);
    `liquid_unblind_txout()` returns it reversed to display order, so compare with `LIQUID_LBTC_ASSET` (`6f0279e9…526d`).
  - Other assets: ignore (or list separately).
  - Rewind failure: show a warning (2.4).
- **Do not use `total_unblinded_bitcoin_amount` as the balance.** It counts explicit outputs only. It is still a useful
  cross-check for explicit coins.
- **Unconfirmed coins are invisible to this flow** (incoming not shown, outgoing still counted until confirmed).
  Display a "confirmed balance as of block `height`" label.

All of the above is **[unverified on a node]**. N/M/K are my design choices, not taken from a source.

---

## 4. Alternative: watch-only wallet on the node

### 4.1 What Elements 23.3.4 can and cannot import

All points are **[unverified on a node]**.

- **`ct(slip77(<hex>),elwpkh(...))` (ELIP-150): not accepted by any Elements Core release.**
  - `importdescriptors` uses the same parser as `scantxoutset`, `Parse(…, require_checksum=true)`
    (`src/wallet/rpc/backup.cpp` L1507). The error is `-5 "'ct(slip77(…),elwpkh(…))' is not a valid descriptor function"`,
    returned inside that request's `{"success":false,"error":{…}}` entry.
  - No release notes in `doc/release-notes/` (up to 23.1) or on the GitHub releases pages (22.0.2 … 23.3.4) mention ct
    or SLIP-77 descriptors.
  - Issue ElementsProject/elements#944 "Descriptors tracking issue" (opened 2020-12-03, still open) lists
    "publish design doc which adds CT and pegin descriptors" and "add musig and slip77 key wrappers" as unchecked.
  - ELIP-150 itself has status Draft (`elip-0150.mediawiki` header). Its `el*`/`ct()` descriptors live in the Rust
    stack (elements-miniscript / LWK), not in Elements Core. That last point is from general knowledge; I did not check it here.
- **`elsh(wpkh(...))`, `elwpkh(...)`:** not accepted (same error).
- **`wpkh(xpub…/0/*)`, `sh(wpkh(xpub…/0/*))`:** accepted. **The checksum is mandatory for `importdescriptors`**
  (`#xxxxxxxx`; get it from `getdescriptorinfo`).
- **Multipath `<0;1>`:** not accepted in 23.3.4. Import `/0/*` and `/1/*` as two requests.
  Bitcoin Core added multipath in v26; Elements 23 is based on Core 23. 29.4.1rc1 parses it (2.9).
- **Blinding keys therefore come from a separate RPC: `importmasterblindingkey <64 hex>`** (`src/wallet/rpc/backup.cpp` L2103–2140).
  - It sets the **wallet-level** `blinding_derivation_key` (`CWallet::SetMasterBlindingKey`, `src/wallet/wallet.cpp` L4121–4129).
  - `CWallet::GetBlindingKey` (L4070–4092) uses it for **every** script the wallet considers its own: first a
    per-script key from `importblindingkey`, otherwise `HMAC_SHA256(master, scriptPubKey)`.
  - Nothing in this path checks the wallet type, so it should apply to descriptor wallets as well as legacy ones.
  - The HMAC is SLIP-77's per-script derivation exactly, so **the SLIP-77 master blinding key (32 bytes) can be imported as-is**.
  - It overwrites the random master key that every new wallet gets on first load (`src/wallet/walletdb.cpp` L959–967).
  - The RPC help warns: "wallets can only have one master blinding key at a time".
- **Caveat:** Elements' only functional test of `importmasterblindingkey` (`test/functional/feature_confidential_transactions.py` L53–103)
  runs with `--legacy-wallet` only (`test/functional/test_runner.py` L107). **Descriptor-wallet unblinding with an
  imported master key is not tested upstream.** Checklist item 10 tests it without funds.
- **Order of calls:** import the master key **before** the descriptors, so the rescan unblinds immediately.
  The reverse order should also work: `importmasterblindingkey` calls `MarkDirty()`, which runs
  `WipeUnknownBlindingData` and re-unblinds outputs whose cached value was unknown (`src/wallet/transaction.h` ~L275–283;
  `src/wallet/wallet.cpp` L4021–4035).
- **Legacy wallets are still creatable in 23.3.4. They are in fact the default** (`descriptors` default `false`, `src/wallet/rpc/wallet.cpp` L317).
  - The 23.2.1 release notes say: "In contrast to Bitcoin, Elements is not changing the default wallet format from legacy
    to descriptors, this is because many things (like peg-ins and peg-outs) still work only on legacy wallets."
  - A legacy wallet needs a build with BDB (`"Compiled without bdb support (required for legacy wallets)"`, L373–377).
    I did not check whether the release binaries include BDB. Core 23 release builds do. Checklist item 9.

### 4.2 Descriptor-wallet sequence (recommended variant of this alternative)

All requests and responses below are **[unverified on a node]**.

**(a) Create the wallet.** Node endpoint `POST /`. Positional params:
`wallet_name, disable_private_keys, blank, passphrase, avoid_reuse, descriptors, load_on_startup`
(`src/wallet/rpc/wallet.cpp` L306–399). Use `null` for the passphrase. An empty string triggers the warning
"Empty string given as passphrase, wallet will not be encrypted."

```json
{"jsonrpc":"1.0","id":"cw","method":"createwallet","params":["piggy",true,true,null,false,true,true]}
```
```json
{"result":{"name":"piggy","warning":""},"error":null,"id":"cw"}
```

`load_on_startup=true` matters. If the wallet is not loaded, it stops following the chain. On a pruned node it can
then fail to load later with "Prune: last wallet synchronisation goes beyond pruned data. You need to -reindex …"
(`src/wallet/wallet.cpp` L3226).

**(b) Import the SLIP-77 master blinding key.** Wallet endpoint `POST /wallet/piggy`:

```json
{"jsonrpc":"1.0","id":"mbk","method":"importmasterblindingkey","params":["b2396b3ee20509cdb64fe24180a14a72dbd671728eaa49bac69d2bdecb5f5a04"]}
```
```json
{"result":null,"error":null,"id":"mbk"}
```

Errors:
- `-5 "Invalid hexadecimal for key"`.
- `-5 "Invalid hexadecimal key length"` (not 32 bytes).
- With several wallets loaded and the node endpoint used by mistake: `-19 "Wallet file not specified (must request wallet RPC through /wallet/<filename> uri-path)."`
  (`src/wallet/rpc/util.cpp` L77).

**(c) Get checksums** (node endpoint, `src/rpc/misc.cpp` getdescriptorinfo):

```json
{"jsonrpc":"1.0","id":"gdi","method":"getdescriptorinfo","params":["wpkh([00000000/84h/1776h/0h]xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMwAdkxj3ZuxV27CprR9LgpeyGmXUbC6wb7ERfvrnKZjXoUmmDznezpbZb7ap6r1D3tgFxHmwMkQTPH/0/*)"]}
```

The result is `{"descriptor": "<canonical form>#<cs>", "checksum": "<cs of the input string>", "isrange": true, "issolvable": true, "hasprivatekeys": false}`.
Either `input#checksum` or the canonical `descriptor` can be imported.
For the test strings in this document I computed the checksums offline with the BIP-380 algorithm. The same code
reproduces ELIP-150 vector 6's checksum `#545pl285`, and Elements uses the unchanged algorithm
(`src/script/descriptor.cpp` L80–120). Results:
- `wpkh([00000000/84h/1776h/0h]xpub69H7…TPH/0/*)#s0dk88n2`
- `wpkh([00000000/84h/1776h/0h]xpub69H7…TPH/1/*)#pmgh6jrj`
- `sh(wpkh([00000000/49h/1776h/0h]xpub69H7…TPH/0/*))#aa9g64q7`, `…/1/*))#gut7z24p`
- `wpkh(xpub69H7…TPH)#lef4t2e4`

Confirm them with `getdescriptorinfo`.

**(d) Import the descriptors** (wallet endpoint; `src/wallet/rpc/backup.cpp` L1489–1784):

```json
{"jsonrpc":"1.0","id":"imp","method":"importdescriptors","params":[[
  {"desc":"wpkh([00000000/84h/1776h/0h]xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMwAdkxj3ZuxV27CprR9LgpeyGmXUbC6wb7ERfvrnKZjXoUmmDznezpbZb7ap6r1D3tgFxHmwMkQTPH/0/*)#s0dk88n2",
   "timestamp":1735689600,"active":true,"internal":false,"range":[0,999]},
  {"desc":"wpkh([00000000/84h/1776h/0h]xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMwAdkxj3ZuxV27CprR9LgpeyGmXUbC6wb7ERfvrnKZjXoUmmDznezpbZb7ap6r1D3tgFxHmwMkQTPH/1/*)#pmgh6jrj",
   "timestamp":1735689600,"active":true,"internal":true,"range":[0,999]}
]]}
```
```json
{"result":[{"success":true},{"success":true}],"error":null,"id":"imp"}
```

Parameters and rules (`ProcessDescriptorImport`):
- `timestamp` (required): UNIX time or `"now"`. Use the wallet's birthday, i.e. just before its first receive.
  `0` means the whole chain. Scanning starts 2 h before the earliest timestamp.
- `range` is inclusive. If omitted, `-keypool` (1000) is used, with the warning "Range not given, using default keypool range".
- `active` requires a ranged descriptor.
- `internal` marks change.
- `label` is not allowed on ranged descriptors.
- `next_index` is optional.
- The wallet must be a descriptor wallet, or the call fails with `-4 "importdescriptors is not available for non-descriptor wallets"` (L1692).
- A watch-only wallet rejects private keys: `"Cannot import private keys to a wallet with private keys disabled"`.

Behaviour:
- **The call blocks until the rescan finishes** (`RescanFromTime`, L1735). The help says it "can take over an hour".
  Set no client timeout (`elements-cli -rpcclienttimeout=0`). Progress shows in `getwalletinfo` → `scanning`.
  A second import or rescan during that time gives `-4 "Wallet is currently rescanning. Abort existing rescan or wait."`.
- **Gap handling is automatic.** Whenever an output pays to index `i ≥ next_index`, `MarkUnusedAddresses` advances
  `next_index` and `TopUp` extends the derived range to `next_index + keypool (1000)`
  (`src/wallet/scriptpubkeyman.cpp` L1811–1899). This is a 1000-address look-ahead that moves forward by itself.

**(e) Poll the balance** (wallet endpoint; `src/wallet/rpc/coins.cpp` L487–555):

```json
{"jsonrpc":"1.0","id":"bal","method":"getbalances","params":[]}
```
```json
{"result":{"mine":{"trusted":{"bitcoin":0.00150000},"untrusted_pending":{"bitcoin":0.00010000},"immature":{"bitcoin":0.00000000}}},"error":null,"id":"bal"}
```
(Values illustrative.)

- Every balance is an **asset map** built by `AmountMapToUniv` (`src/rpc/util.cpp` L1238–1266).
  - The policy asset (L-BTC, the default `-feeasset`) is always present.
  - Keys are labels: L-BTC is labelled **`"bitcoin"`** (`-defaultpeggedassetname` default `"bitcoin"`, `src/init.cpp` L1116;
    set in `src/assetsdir.cpp` L50–51).
  - Other assets appear under their hex id unless labelled with `-assetdir`.
- **Descriptor watch-only wallets report under `mine`.** `DescriptorScriptPubKeyMan::IsMine` returns `ISMINE_SPENDABLE`
  for every script in the descriptor (`src/wallet/scriptpubkeyman.cpp` L1711–1718). The `watchonly` object appears only
  for legacy wallets with watch-only scripts (`coins.cpp` L541–548).
- **`untrusted_pending` = unconfirmed incoming coins in the mempool from others**
  (`GetBalance`, `src/wallet/receive.cpp` L357–388). So **this route does show mempool receipts**.
  Display `trusted + untrusted_pending`, or show the pending part separately.
- **Single-number form:** `{"method":"getbalance","params":["*",0,true,false,"bitcoin"]}` returns a plain number
  (`coins.cpp` L194–257). It returns **trusted only**; mempool coins from others are excluded.
- **Silent failure mode:** an output the wallet cannot unblind has cached value −1 and a null asset. It is credited as
  `max(0, −1) = 0` to the null asset (`CachedTxGetAvailableCredit`, `src/wallet/receive.cpp` L230–245), and
  `AmountMapToUniv` skips the null asset ("Unknown assets", `src/rpc/util.cpp` L1255–1257). A wrong master key does not
  raise an error; the balance is just low. `listunspent` can show per-output values for a cross-check.

### 4.3 Legacy-wallet variant (if 4.2 fails checklist item 10)

All of this is **[unverified on a node]**.

1. `createwallet ["piggy_legacy", true, true, null, false, false, true]` (descriptors=false).
2. `importmasterblindingkey ["<hex>"]`.
3. Import with `importmulti`:
   `[{"desc":"wpkh([00000000/84h/1776h/0h]xpub…/0/*)#s0dk88n2","range":[0,999],"timestamp":1735689600,"watchonly":true,"internal":false,"keypool":false}, {…/1/*…,"internal":true}]`
   (`src/wallet/rpc/backup.cpp` L1296–).

Differences from the descriptor wallet:
- **The imported range is fixed.** A legacy watch-only import does not top up on its own. Re-run `importmulti` with a
  larger range if the wallet grows past it.
- **The balance is under `getbalances.watchonly`.**

### 4.4 Rescan cost and pruning

All of this is **[unverified on a node]**.

- **Rescan cost:** `RescanFromTime` reads **every block** from the timestamp to the tip.
  Liquid makes 1440 blocks/day, about 525,600 per year. It checks each output script against the wallet; unblinding
  happens only for matches.
  - Elements says nothing on duration. The help text says it "can take over an hour to complete if using an early timestamp".
  - Release 23.3.0 includes "Wallet: avoid scanning after the last known block" (PR #1376).
  - Choose the timestamp carefully. "now" is fine for a wallet that has never received anything.
- **Pruned node:**
  - If any block after the timestamp is pruned, the import still **adds the descriptor**: `AddWalletDescriptor` runs
    before the rescan. But it returns `success:false` with "Rescan failed for descriptor with timestamp … This error could
    be caused by pruning or data corruption …" (L1755–1779).
  - `rescanblockchain` refuses: `-1 "Can't rescan beyond pruned data. Use RPC call getblockchaininfo to determine your pruned height."` (`src/wallet/rpc/transactions.cpp` L962).
  - Once synced, the wallet keeps working on a pruned node, as long as it stays loaded.
- **Ongoing cost:** none per poll beyond `getbalances`. The wallet updates on each block and mempool transaction.
- **Secrets on the node:** the xpub and the **SLIP-77 master blinding key** are stored in the node's wallet file
  (`dumpwallet` prints "Master private blinding key", `src/wallet/rpc/backup.cpp` L797–798).
  Anyone with node or RPC access can read the balance and the full history. Spending is impossible: there are no private keys.

---

## 5. Comparison and recommendation

| | A. `scantxoutset` + raw tx (section 2) | B. Watch-only descriptor wallet (section 4) |
|---|---|---|
| Node setup | none beyond RPC access and **prune=0** | one-time: createwallet, importmasterblindingkey, importdescriptors (+ rescan, possibly hours) |
| Secrets on node | xpub only, sent with each request | xpub **and SLIP-77 master blinding key**, stored |
| Device BIP32 derivation | **none** (node derives; index read from `desc`) | none |
| Device unblinding | HMAC + ECDH + rangeproof rewind **once per new outpoint** (**estimated** 0.3–1.5 s each on the ESP32-S3 for a 52-bit proof, not yet measured; 1.7–3.4 ms on the development Mac), needs a 48 KB task stack; cached | **none** |
| Data per new coin | `getblockhash` + `getrawtransaction` (one tx hex; tx `09828847…` with 3 confidential outputs + fee is 13,556 bytes = 27,112 hex chars, per liquid.network) | none |
| Per-poll node cost | full UTXO-set walk + chainstate flush; one global scan slot | trivial (`getbalances`) |
| Mempool | **not visible** (about 1 block / 60 s lag; spent-in-mempool still counted) | **visible** (`untrusted_pending`) |
| Pruned node | **breaks** for coins older than the prune window (`Block not available`) | rescan of pruned history fails; works going forward if wallet stays loaded |
| Gap / used signal | none; use a fixed window + high-water mark (section 3) | automatic 1000 look-ahead |
| State | stateless node; device keeps a small outpoint cache | stateful wallet on node; must stay loaded and in sync |
| Upstream test coverage | explicit outputs tested; confidential fields only by reading the code | `importmasterblindingkey` tested on **legacy** wallets only |
| Version sensitivity | 29.x adds `blockhash` (saves a call); otherwise same | 29.x defaults to descriptor wallets; legacy deprecated |

Everything in the table is **[unverified on a node]**, apart from the observed tx-hex size, which was checked on liquid.network.

**Recommendation: A (`scantxoutset`)**, because:
- the device already needs SLIP-77 and rangeproof code (a separate engineer is building it);
- A keeps the master blinding key off the node, needs no wallet state on the node, and works with a wallet-disabled
  (`-disablewallet`) stock node;
- every failure in A is an explicit RPC error, not a silently low balance;
- the rewind cost is paid once per coin, not per poll;
- the one functional gap, mempool, costs about a minute on Liquid.

Conditions for A:
1. Run the node unpruned (`prune=0`). `-txindex` is optional.
2. Keep `rpcserialversion` at its default (1).
3. Give the device its own `rpcauth` user with an `rpcwhitelist`, and whitelist the owner's own user too.
4. Measure the scan time (checklist items 3–4). Poll no more often than every `max(5 min, 10 × scan time)`.
5. Use the window rule in section 3.

**Switch to B** if either of these is true:
- the measured scan takes too long (as a rule of thumb, more than about 60 s on the owner's hardware);
- the owner wants unconfirmed receipts on screen.

Only switch after checklist items 9–11 pass. If B is chosen, the device needs no crypto at all for the balance.
Keep A's code path as a cross-check.

---

## 6. Esplora REST flow (liquid.network / blockstream.info)

The same balance can come from a public or self-hosted Esplora/electrs instead of the node. The device then must
derive its own scripts (BIP32, about 0.2 s/address with mbedTLS; derive once and cache the scripts in flash). Unlike
`scantxoutset`, Esplora has **history**, so the normal gap-limit rule works.

Base URL: `https://liquid.network/api` or `https://blockstream.info/liquid/api`. Source for field names:
`Blockstream/electrs` branch `new-index`, `src/rest.rs` (`TxOutValue` ~L300–340, `UtxoValue` L396–432,
`address_to_scripthash` L2043–2063). liquid.network runs mempool's electrs fork. I did not read that fork's source,
but the live responses below match the Blockstream struct.

### 6.1 `GET /address/:address` (or `GET /scripthash/:sha256(scriptPubKey)`)

Used address, from a recent block. **[checked on liquid.network 2026-11-22]**

```
GET https://liquid.network/api/address/ex1q329qz62gvnwcyd87avzly2mv2qzzgkstzllhv6
200
{"address":"ex1q329qz62gvnwcyd87avzly2mv2qzzgkstzllhv6","chain_stats":{"funded_txo_count":72,"spent_txo_count":71,"tx_count":72},"mempool_stats":{"funded_txo_count":0,"spent_txo_count":0,"tx_count":0}}
```

Unused address (the ELIP-150 test vector). **[checked on liquid.network 2026-11-22]**

```
GET https://liquid.network/api/address/ex1qtfsllr4h4t9rqyxmjl4a5asjzcgt0qyktcafre
200
{"address":"ex1qtfsllr4h4t9rqyxmjl4a5asjzcgt0qyktcafre","chain_stats":{"funded_txo_count":0,"spent_txo_count":0,"tx_count":0},"mempool_stats":{"funded_txo_count":0,"spent_txo_count":0,"tx_count":0}}
```

- **No `funded_txo_sum` / `spent_txo_sum` on Liquid.** Only counts are returned, because amounts are confidential.
  **[checked on liquid.network 2026-11-22]**
- **Confidential addresses are accepted, and the blinding key is ignored.** I built a confidential address from the
  same scriptPubKey as `ex1q329qz…` with an arbitrary blinding pubkey (secp256k1 generator G) as a parser test:
  `lq1qqfumuen7l8wthtz45p3ftn58pvrs9xlumvkuu2xet8egzkcklqte3z52q955sexasg60a6c97g4kc5qyy3dqkjrvq73ewu8jk`.
  It returned identical stats (`funded 72 / spent 71 / tx 72`). The ELIP-150 confidential vector `lq1qqdx5…hpw23` also
  returned 200 (unused). This matches electrs source, which parses the address and hashes `addr.script_pubkey()`
  (`src/rest.rs` L2043–2063). **[checked on liquid.network 2026-11-22]**
- **By scripthash: no address encoding needed on the device.** The path takes `sha256(scriptPubKey)` as plain hex,
  **not byte-reversed** (unlike Electrum). **[checked on liquid.network 2026-11-22]**

  ```
  GET https://liquid.network/api/scripthash/cec704d8e2a150db43eaf947a7d3422c4de1066cafdb111e3eae21987d78c960   (= sha256(00148a8a01694864dd8234feeb05f22b6c5004245a0b))
  200
  {"chain_stats":{"funded_txo_count":72,"spent_txo_count":71,"tx_count":72},"mempool_stats":{"funded_txo_count":1,"spent_txo_count":1,"tx_count":1},"scripthash":"cec704d8…c960"}
  ```
- **Errors:** `GET /address/bc1qar0srrr7xfkvy5l643lydnw9re59gtzzwf5mdq` → `400 base58 error: decode`.
  `GET /address/ex1qnotanaddress` → `400 bech32 error: parsing unchecked hrpstring failed`.
  **[checked on liquid.network 2026-11-22]**

### 6.2 `GET /address/:address/utxo` (or `/scripthash/:hash/utxo`)

Trimmed: one confirmed entry and one mempool entry, from `ex1q0d2nty2c5en6np8x20pujl4pmsnk0slguc20y5` (7 UTXOs at the time).
**[checked on liquid.network 2026-11-22]**

```json
[
 {"txid":"53ef4536a9fc50d9a0ac5468b2cb03e550d5d01495f60aa67157c9d58b3e5702","vout":1,
  "status":{"confirmed":true,"block_height":4155536,"block_hash":"50082cf5261ee816a58ac3df14aef01d8cce633ea1d0b1ffc962e6e318fb6dec","block_time":1795301710},
  "valuecommitment":"083412b09a08e42eac2328e0d64b201ca54744ac5581ead6c71c51b9c71f51d445",
  "assetcommitment":"0b1f7cc293673327c275b9f443786437ef8c6cad0871cbefab0ed6c44b0ed38e0b",
  "noncecommitment":"024d59219b3ef50cd60a97da85cfbc89d50abe1959569ee49e71ba8f6cf273bb96"},
 {"txid":"fab7c4aaab5744c6fe8024249e4ee2c62d2f52d7ebfd227b27b0b3b2637f86cc","vout":1,
  "status":{"confirmed":false},
  "valuecommitment":"09cdad1722dccef12ba6f84d85c411e540963cc0c4245e143ed12261172af02ca1",
  "assetcommitment":"0b6c4b1f1cbfff0b0a53e0c2cce79db4692eeb78a2992fa77762e7efa007b4777a",
  "noncecommitment":"03fc22523ebcef54888aa1f5965e3ad9d21552d94fdaafa76d5e302e8073f2197f",
  "surjection_proof":"0200036c591b4e99…e1d89134 <198 hex chars>",
  "range_proof":"6033000000000000…58b963b5 <8348 hex chars>"}
]
```

What the live responses show:
- **`noncecommitment` is present for confirmed and unconfirmed UTXOs.**
- **`range_proof` and `surjection_proof` are present only for unconfirmed (mempool) UTXOs.**
  blockstream.info/liquid behaves the same way (same address, same 7 UTXOs; the order differs between the two servers).
  **[checked on liquid.network and blockstream.info 2026-11-22]**
- So for confirmed coins the device must still fetch `/tx/:txid/hex` to get the rangeproof. The electrs source maps
  `utxo.witness.rangeproof` into the field (`src/rest.rs` L455–457). My inference is that the confirmed-UTXO index
  does not keep the witness.
- **Explicit outputs** carry `value` (satoshis) and `asset` instead of `valuecommitment`/`assetcommitment`
  (`UtxoValue`, `src/rest.rs` L401–418). I did not observe an explicit UTXO live.
- **Mempool spends are applied.** Between two requests a few minutes apart, `c980304e…:2` disappeared from
  `ex1q329qz…`'s UTXO list once `fab7c4aa…` (unconfirmed) spent it, and `fab7c4aa…:2` appeared as unconfirmed.
  **[checked on liquid.network and blockstream.info 2026-11-22]**
- **Unused address:** `GET /address/ex1qtfsllr4h4t9rqyxmjl4a5asjzcgt0qyktcafre/utxo` → `200 []`.
  **[checked on liquid.network 2026-11-22]**

### 6.3 `GET /tx/:txid` (JSON) has no nonce. Use `GET /tx/:txid/hex`

`/tx/:txid` vouts: trimmed from `09828847997c8f87d2e96068ee54bae7199e68b4249c93ba6d97d7f5d6b7fd0a`, block 4155582.
**[checked on liquid.network 2026-11-22]**

```json
{"txid":"09828847…fd0a","version":2,"locktime":0,
 "vout":[
  {"scriptpubkey":"0014b1faf31cce61cd87989a04cd0dbc34631106e757","scriptpubkey_asm":"OP_0 OP_PUSHBYTES_20 b1fa…e757","scriptpubkey_type":"v0_p2wpkh",
   "scriptpubkey_address":"ex1qk8a0x8xwv8xc0xy6qnxsm0p5vvgsde6hy5lxcp",
   "valuecommitment":"0810550febda9bab489b1561bd24116d6784465b6ba0e951639e97d7e839d8c2f0",
   "assetcommitment":"0a7b3214dd8844fe8a34f516aeb9cf64ff68d09d31f4cbcda91b494de12f88f602"},
  "…two more confidential outputs…",
  {"scriptpubkey":"","scriptpubkey_asm":"","scriptpubkey_type":"fee","value":40,"asset":"6f0279e9ed041c3d710a9f57d0c02928416460c4b722ae3457a11eec381c526d"}],
 "size":13556,"weight":15065,"fee":40,
 "status":{"confirmed":true,"block_height":4155582,"block_hash":"f9c8da14…323c","block_time":1795304470}}
```

- The `/tx` JSON vouts have `valuecommitment` and `assetcommitment` but **no nonce commitment, no rangeproof and no
  surjection proof** (also the `TxOutValue` struct, `src/rest.rs` ~L300–340). **[checked on liquid.network 2026-11-22]**
- `GET /tx/c980304ef614cee1480a405c4fc4b196de7b080a1a1ae5ef36f162a9e51c3669/hex` → `200`, `content-type: text/plain`,
  27,112 hex chars, starting `0200000001 02 303ea926…`. That is version 2, then the Elements witness flag `01`, then 2 inputs.
  It is the same Elements serialization that `getrawtransaction` returns. **[checked on liquid.network 2026-11-22]**
- Unknown txid → `404 Transaction not found`. **[checked on liquid.network 2026-11-22]**

### 6.4 Esplora scanning rule (gap limit works here)

1. For each chain (`/0`, `/1`), for i = 0, 1, 2, … :
   - derive the script (cached);
   - `GET /scripthash/<sha256(spk)>`;
   - the index is **used** if `chain_stats.tx_count + mempool_stats.tx_count > 0`;
   - stop after **20 consecutive unused** indices (the standard BIP44 gap limit, the same as the Bitcoin path).
2. For used indices with `(chain.funded + mempool.funded) − (chain.spent + mempool.spent) > 0`, call
   `GET /scripthash/<h>/utxo`.
3. For each new outpoint:
   - **unconfirmed:** the `/utxo` entry already has `noncecommitment` + `range_proof`, so unblind directly;
   - **confirmed:** `GET /tx/<txid>/hex` and take output `vout`'s rangeproof (the nonce is in `/utxo` or in the hex).
4. Cache by outpoint and sum L-BTC as in section 3.
   Unlike the node flow, Esplora **includes mempool** receipts and spends.

The rule itself is my design (standard practice), not from a source. Cost: one HTTPS request per index per poll.
Use keep-alive, and re-check only used indices plus the 20 look-ahead.

---

## 7. Open questions to check on the owner's node

Run these on the node with `elements-cli` (chain `liquidv1`). Placeholders: `XPUB=xpub…`, `FP=00000000`.
For the owner's real wallet, substitute the real xpub on the node itself. **Do not paste private descriptors anywhere.**
The ELIP-150 public test xpub works for every parser test.

1. **Version, pruning, serialization.**
   `elements-cli -version; elements-cli getblockchaininfo | jq '{chain,blocks,headers,initialblockdownload,pruned,pruneheight}'; elements-cli getnetworkinfo | jq .version`.
   Expect `chain:"liquidv1"`, `pruned:false`. Also check that `elements.conf` has no `rpcserialversion=0`.
2. **Help text matches the source.** `elements-cli help scantxoutset`. Look for "range … default=1000" and
   `total_unblinded_bitcoin_amount`.
3. **UTXO-set size and walk time.**
   `time elements-cli gettxoutsetinfo none | jq '{height,txouts,disk_size}'`.
   Record `txouts`, `disk_size` and wall time. This answers the missing "Liquid UTXO-set size" figure.
4. **`scantxoutset` timing, parser and output format,** using the public test xpub
   (expect `success:true`, `unspents:[]`, and `txouts` equal to item 3):
   `time elements-cli scantxoutset start '[{"desc":"wpkh([00000000/84h/1776h/0h]xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMwAdkxj3ZuxV27CprR9LgpeyGmXUbC6wb7ERfvrnKZjXoUmmDznezpbZb7ap6r1D3tgFxHmwMkQTPH/0/*)","range":[0,999]},{"desc":"wpkh([00000000/84h/1776h/0h]xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMwAdkxj3ZuxV27CprR9LgpeyGmXUbC6wb7ERfvrnKZjXoUmmDznezpbZb7ap6r1D3tgFxHmwMkQTPH/1/*)","range":[0,999]}]'`.
   - Repeat with `"range":[0,9999]` to see how much derivation adds.
   - While it runs, from a second shell: `elements-cli scantxoutset status` (expect `{"progress":n}`) and a second
     `start` (expect `-8 Scan already in progress…`).
   - Also run it once over raw HTTP with a client timeout shorter than the scan, e.g.
     `curl --max-time 600 --user piggy:… --data-binary '{"jsonrpc":"1.0","id":"t","method":"scantxoutset","params":["start",[…]]}' -H 'content-type: text/plain;' http://127.0.0.1:7041/`.
     This confirms that scans longer than `-rpcservertimeout` (30 s) are not cut off.
5. **Confidential `addr()` accepted:**
   `elements-cli scantxoutset start '["addr(lq1qqdx5wnttttzulcs6ujlg9pfts6mp3r4sdwg5ekdej566n5wxzk88vknpl78t02k2xqgdh9ltmfmpy9ssk7qfvr33xa22hpw23)"]'`
   and the same with `ex1qtfsllr4h4t9rqyxmjl4a5asjzcgt0qyktcafre`. Both should succeed with no unspents.
6. **Rejected forms.** Expect error -5 for each:
   - `elements-cli scantxoutset start '["ct(slip77(b2396b3ee20509cdb64fe24180a14a72dbd671728eaa49bac69d2bdecb5f5a04),elwpkh(xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMwAdkxj3ZuxV27CprR9LgpeyGmXUbC6wb7ERfvrnKZjXoUmmDznezpbZb7ap6r1D3tgFxHmwMkQTPH))"]'`
   - `elements-cli scantxoutset start '["elsh(wpkh(xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMwAdkxj3ZuxV27CprR9LgpeyGmXUbC6wb7ERfvrnKZjXoUmmDznezpbZb7ap6r1D3tgFxHmwMkQTPH))"]'`
   - `elements-cli scantxoutset start '[{"desc":"wpkh(xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMwAdkxj3ZuxV27CprR9LgpeyGmXUbC6wb7ERfvrnKZjXoUmmDznezpbZb7ap6r1D3tgFxHmwMkQTPH/<0;1>/*)","range":[0,9]}]'`
   - `elements-cli scantxoutset start '[{"desc":"wpkh(xpub…/0/*)","range":[0,1000000]}]'` (expect `-8 Range is too large`).
7. **Real confidential unspent shape and `desc` format.** Owner's wallet, on the node:
   `elements-cli scantxoutset start '[{"desc":"wpkh([FP/84h/1776h/0h]XPUB/0/*)","range":[0,999]},{"desc":"wpkh([FP/84h/1776h/0h]XPUB/1/*)","range":[0,999]}]' | jq '.unspents[0], .total_unblinded_bitcoin_amount, (has("total_amount"))'`.
   Confirm:
   - the field names `amountcommitment` and `assetcommitment`;
   - no nonce field;
   - `desc` looks like `wpkh([FP/84'/1776'/0'/0/<i>]…)#…`;
   - `total_amount` is absent.
8. **Raw tx without txindex; no nonce in the chainstate.** For one unspent from item 7:
   `H=$(elements-cli getblockhash <height>); elements-cli getrawtransaction <txid> false $H | head -c 12` (expect `0200000001`, flag 01 = witness present);
   `elements-cli getrawtransaction <txid>` (no blockhash; expect `-5 No such mempool transaction…` unless txindex is on);
   `elements-cli gettxout <txid> <vout> false | jq .commitmentnonce` (expected `""` for a confirmed coin).
9. **Wallet build features.** Use `-named`: `elements-cli` does not convert the `passphrase` argument from JSON, so a
   positional `null` would become the passphrase string "null" (`src/rpc/client.cpp` L192–197).
   - `elements-cli -named createwallet wallet_name=probe_legacy disable_private_keys=true blank=true descriptors=false load_on_startup=false` (works only if BDB is compiled in)
   - `elements-cli -named createwallet wallet_name=probe_desc disable_private_keys=true blank=true descriptors=true load_on_startup=false`

   Unload and delete both afterwards.
10. **SLIP-77 compatibility of a descriptor wallet, without funds,** using ELIP-150 vector 6.
    Run each command against `-rpcwallet=probe_desc`:
    - `elements-cli -rpcwallet=probe_desc importmasterblindingkey b2396b3ee20509cdb64fe24180a14a72dbd671728eaa49bac69d2bdecb5f5a04`
    - `elements-cli -rpcwallet=probe_desc importdescriptors '[{"desc":"wpkh(xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMwAdkxj3ZuxV27CprR9LgpeyGmXUbC6wb7ERfvrnKZjXoUmmDznezpbZb7ap6r1D3tgFxHmwMkQTPH)#lef4t2e4","timestamp":"now"}]'`
    - `elements-cli -rpcwallet=probe_desc getaddressinfo ex1qtfsllr4h4t9rqyxmjl4a5asjzcgt0qyktcafre | jq '{ismine,confidential}'`

    Expect `ismine:true` and `confidential:"lq1qqdx5wnttttzulcs6ujlg9pfts6mp3r4sdwg5ekdej566n5wxzk88vknpl78t02k2xqgdh9ltmfmpy9ssk7qfvr33xa22hpw23"`
    (ELIP-150 vector 6; the address is computed by `DescribeWalletBlindAddressVisitor`, `src/wallet/rpc/addresses.cpp` L515–580).
    A match shows that the node wallet derives SLIP-77 blinding keys from the imported master key. It does not yet prove
    rangeproof unblinding (item 11).
    I checked the expected value offline: `HMAC_SHA256(b2396b3e…5a04, 00145a61ff8eb7aaca3010db97ebda76121610b78096)` gives
    blinding pubkey `034d474d6b5ac5cfe21ae4be82852b86b6188eb06b914cd9b99535a9d1c6158e76`, which is exactly the key inside
    `lq1qqdx5…hpw23`. (This used a Python script, not a node. It is also a ready test vector for the device's SLIP-77 code.) Also check `importdescriptors` rejects the `ct(slip77(...),elwpkh(...))#545pl285` form.
11. **Descriptor-wallet unblinding with real coins.** On a throwaway watch-only wallet with the owner's descriptors
    (4.2 a–d; `timestamp` = wallet birthday), run `getbalances` and compare `mine.trusted.bitcoin` with the device's
    section-3 sum for the same tip. Then send a small payment and watch `mine.untrusted_pending.bitcoin` before the
    next block. If they disagree, try 4.3 (legacy).
12. **Whitelist behaviour.** With `rpcwhitelist=piggy:getblockchaininfo,scantxoutset,getblockhash,getrawtransaction`,
    check that `piggy` gets HTTP 403 for `getbalances` and that the owner's own user still works (needs its own
    whitelist or `rpcwhitelistdefault=0`).
