# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project overview

Via Network is a DePIN (Decentralized Physical Infrastructure Network) project for public transit fare
payment in Bogotá/Cundinamarca, Colombia, built on Celo. A physical validator (ESP32 + PN532 RFID reader
+ GPS module) mounted on a bus reads a passenger's RFID card, determines the boarding/alighting zone by
GPS, and settles the fare for the segment traveled directly on-chain.

Passengers pay in **VIAN**, Via's own closed-loop service token (1 VIAN = 1 COP, non-transferable) — not
a stablecoin. A passenger tops up in Colombian pesos through a conventional rail (bank transfer, Nequi,
Bre-B...); the backend mints VIAN to their wallet once the payment is confirmed, and the validator burns
it on each fare. **This replaced an earlier design** that pulled a real stablecoin (COPm) directly from
the passenger's wallet — retail crypto onramp fees (~USD $0.88/transaction) made that unworkable for a
$1,500–5,000 COP fare. If you see COPm, `HelperConfig.s.sol`, a treasury address, or an `approve()` flow
mentioned anywhere, that's the old design; don't extend it, it's gone (including from `frontend/` now —
see Frontend below).

The repo has five independent subprojects that don't share a build system:

| Path | Stack | Purpose |
|---|---|---|
| `src/`, `script/`, `test/` (repo root) | Foundry / Solidity | On-chain contracts: `VIAN` (the token) + `VIA_Operator` |
| `firmware/` | C++ / PlatformIO / ESP32 | Physical validator firmware (GPS zone detection + tap-in/tap-out) |
| `relayer/` | TypeScript / viem / Express | Pays gas on behalf of validators via Celo fee abstraction |
| `backend/` | TypeScript / viem / Express | Card registry, VIAN recharges, daily settlement to cooperatives |
| `frontend/` | Next.js / wagmi / viem / TypeScript | "VIA Pay" — passenger-facing MiniPay Mini App, read-only under VIAN |

`backend/` is a real, populated subproject now — an earlier version of this file said it was an empty
leftover and to avoid it; that's no longer true, ignore any old instruction to that effect.

## Next up: a control panel for cooperatives

Not started — this is the next planned piece of work, decided 2026-08-20 once the VIAN redeploy was
fully validated end-to-end (see the "Currently deployed" and "Full loop verified live" notes under
Smart Contracts below). The goal, in the user's own words: an interface each transport cooperative
uses to see their own account — their buses, their fares collected, their balance/pending settlement,
and whatever else turns out to be necessary once this gets scoped properly.

What already exists to build on:
- `backend/src/settlement.ts` (`GET /settlements/:date`) already aggregates `FarePaid`/`FareLoanIssued`
  per cooperative for one day, keyed by `operatorId` via `VIA_Operator.getBusOperator(busId)`.
- `backend/src/operators.ts` already holds each cooperative's name/bank account/commission, JSON-backed.
- `setZonePrice`/`setBusOperator`/`deactivateBus` already exist on `VIA_Operator` as the underlying
  primitives, if the dashboard ends up doing more than just displaying data — see the still-open
  question in `README.md` → "Open design questions" about who should be allowed to call
  `deactivateBus` (Via only, or the cooperative too?).

What's genuinely missing, and needs to be figured out before writing code, not assumed:
- **Per-cooperative auth doesn't exist.** `ADMIN_SECRET` today is one shared secret gating
  Via-internal admin actions — the wrong model for "each cooperative logs in and sees only their own
  data." This needs actual per-cooperative identity, not a bigger shared secret.
- **No running balance/payout tracking.** `settlement.ts` computes a snapshot for one day on request;
  it doesn't track what's already been paid out vs still owed. A dashboard showing "your balance"
  needs that state to exist somewhere first.
- **No inverse bus→cooperative index for "which buses are mine."** `getBusOperator(busId)` only
  answers "who owns this bus," not "which buses does operator X own" — fine for settlement (which
  already knows all `FarePaid` events and looks up each one's operator), but a dashboard listing "your
  buses" needs the reverse direction.
- This is very likely a **new subproject** (different audience, different auth model from
  `frontend/`'s MiniPay passengers), not an extension of `frontend/` — but the exact shape (a new
  `dashboard/` web app? extend `backend/` with authenticated routes first and build the UI after?) is
  deliberately undecided here — don't start structuring it without checking in on scope first.

## Commands

### Smart contracts (Foundry) — run from repo root

Foundry (`forge`/`cast`/`anvil`) is **not on PATH in a native Windows shell** on this machine — the user
runs it from WSL. If `forge` isn't found, don't conclude Foundry is missing; try invoking it through WSL,
e.g. (from Git Bash, disabling its path-mangling and calling the binary directly since login-shell PATH
sourcing doesn't pick it up non-interactively):

```bash
MSYS2_ARG_CONV_EXCL="*" wsl /home/l30/.foundry/bin/forge build --root '/mnt/c/Users/ASUS/Documents/VIA Network'
MSYS2_ARG_CONV_EXCL="*" wsl /home/l30/.foundry/bin/forge test --root '/mnt/c/Users/ASUS/Documents/VIA Network' -vv
```

Otherwise, standard Foundry commands apply:

```bash
forge build                              # compile
forge build --sizes                      # compile + contract size report (used in CI)
forge fmt --check                        # formatting check (used in CI, run forge fmt to fix)
forge test -vvv                          # run all tests
forge test --match-test test_CollectFareWithSig_Success -vvv   # run a single test
```

CI (`.github/workflows/test.yml`) runs exactly: `forge fmt --check`, `forge build --sizes`, `forge test -vvv`.

`script/Deploy.s.sol` deploys `VIAN` and `VIA_Operator` together and wires `MINTER_ROLE`/`BURNER_ROLE`
between them in one script — **no env var for a payment-token address anymore** (VIAN isn't external,
it's minted fresh alongside the operator every deploy) and **no `TREASURY_ADDRESS` either** (fares are
burned, not transferred to a treasury — see Architecture). `HelperConfig.s.sol` and
`test/mocks/MockPaymentToken.sol` are gone; there was nothing left to resolve per-network once the
payment token stopped being an external stablecoin with a different address on each chain.

**Signing key**: `Deploy.s.sol` branches on `block.chainid` — on Anvil (`31337`) it signs with
`PRIVATE_KEY` from `.env` (fine, it's just one of Anvil's public throwaway test keys); on any real
network it calls `vm.startBroadcast()` with no arguments and expects `--account <name> --sender
<address>` on the CLI instead, so a real private key never sits in `.env` in plaintext. Import a
key into an encrypted keystore once with `cast wallet import <name> --interactive` (prompts for the
key + an encryption password, stores it under `~/.foundry/keystores/`), then:

```bash
forge script script/Deploy.s.sol --rpc-url celo_sepolia --account via-admin --sender <ADDRESS> --broadcast --verify
```

`rpc_endpoints` and `[etherscan]` for `celo_sepolia` (11142220) and `celo` (42220) are already configured
in `foundry.toml`.

**Currently deployed on Celo Sepolia (redeployed 2026-08-20, block 33962860):**
- `VIA_Operator`: `0x98bc193B803319E7653529280581934D91d7C8dF`
- `VIAN`: `0x23952E76F8aB30F59537a41Db1134D9D3CDAdE2A`
- Deployer/admin: `via-admin` keystore (`0x9875f61e3F3Bd6F66720b381B245b5d86668886E`) — holds
  `DEFAULT_ADMIN_ROLE` on both contracts. Nothing else — it was briefly also granted `RECHARGER_ROLE`
  during initial testing and that was deliberately **reverted** (see below), so `via-admin`'s key can
  never end up in a service's `.env` with more than admin already implies.
- `VALIDATOR_ROLE` granted to `0x10cBc81e290C803Db2d96A3b6230147B38c2493F` (the testnet validator key
  in `firmware/src/config.h` — already funded with testnet CELO, pays its own gas for direct
  `collectFare` calls).
- `RECHARGER_ROLE` granted to a **dedicated** `via-recharger` keystore
  (`0x3462EBD4f50c6cd9170402b6f3515DF6074Dd48D`), not to `via-admin` — this was a deliberate correction
  mid-session: reusing `via-admin` as the recharger would have meant `backend/.env`'s
  `RECHARGER_PRIVATE_KEY` carried full admin control of the contract (`setZonePrice`, `setBusOperator`,
  `grantRole`, everything), not just `recharge()`. `via-recharger` has RECHARGER_ROLE and nothing else,
  so the worst case of that `.env` leaking is someone minting VIAN via recharges — bad, but bounded.
  Funded with 0.1 USDm (pays `recharge()` gas via CIP-64) **and 0.05 native CELO** — see the gas
  finding further down, `eth_estimateGas` needs a nonzero native balance to simulate even though the
  actual payment settles in the fee currency.
- The old deployment (`0xA120fc8811c66Ee8458692155Dd4132b22F02EdE`, pre-VIAN) is no longer referenced
  anywhere — `firmware/src/config.h` and `frontend/.env.local` both point at the address above.
- **Full loop verified live on this deployment, not just in `forge test`**: manual recharge → real
  `cast send collectFare` (via the desktop simulator's printed command, see Firmware below) → VIAN
  balance/`getDebt` updated correctly → a second `collectFare` while debt was still pending reverted
  with `VIA_Operator__DeudaPendiente` exactly as designed, twice (full debt, then again after only a
  partial recharge) → 20 fares for one passenger in one day emitted `HighFrequencyUsage` exactly once,
  on the 20th, without blocking any of them. Every abuse-control and fare-loan code path in
  `VIA_Operator.sol` has now been exercised against a real chain, not just local tests.

### Relayer (`relayer/`)

```bash
npm install
npm run dev        # tsx watch src/index.ts
npm run start       # run once
npm run typecheck   # tsc --noEmit
npm run build        # tsc -> dist/
```

Requires `relayer/.env` (see `relayer/.env.example`): `RELAYER_PRIVATE_KEY`, `CHAIN`, `RPC_URL`,
`OPERATOR_ADDRESS`, `FEE_CURRENCY_ADDRESS`, `PORT`. Unaffected by the VIAN change —
`collectFareWithSig`'s shape didn't move when the payment token did.

### Backend (`backend/`)

```bash
npm install
npm run dev         # tsx watch src/index.ts
npm run start        # run once
npm run typecheck    # tsc --noEmit
```

Requires `backend/.env` (see `backend/.env.example`): `RECHARGER_PRIVATE_KEY`, `CHAIN`, `RPC_URL`,
`OPERATOR_ADDRESS`, `DEPLOY_BLOCK`, `FEE_CURRENCY_ADDRESS`, `PORT`, `CARD_REGISTRY_FILE`,
`ADMIN_SECRET`, `WOMPI_EVENTS_SECRET`, `WOMPI_PUBLIC_KEY`, `WOMPI_API_BASE_URL`, `MIN_RECHARGE_COP`,
`PROCESSED_PAYMENTS_FILE`, `OPERATORS_FILE`. Same shape as `relayer/` (Express + viem, `tsx` scripts),
separate service because the trust boundary is different — the relayer's key can only spend gas; the
backend's key can mint VIAN.

Persistence is plain JSON files under `backend/data/` (gitignored) — a deliberate placeholder, not a
real database. Fine for validating the logic; replace before handling real passenger data at any scale.

### Firmware (`firmware/`, PlatformIO)

```bash
pio run -e esp32dev-local          # default env, points at a local Anvil node
pio run -e esp32dev-testnet        # Celo Sepolia profile
pio run -e esp32dev-sim            # both peripherals simulated, real chain calls (bare ESP32, no hardware)
pio run -e esp32dev-local -t upload
pio device monitor
```

Requires `firmware/src/config.h` (gitignored — copy from `firmware/src/config.example.h` and fill in
real WiFi/RPC/key values; it holds a plaintext private key and WiFi credentials). Also has
`CARD_REGISTRY_URL`/`CARD_REGISTRY_USE_TLS` now (see Backend/card registry below) — fine to leave as
the `YOUR_` placeholder, the validator falls back gracefully when it's unconfigured.

**Desktop simulator** (`firmware/sim/`, no ESP32/PN532/GPS needed at all): links the exact same
`firmware/lib/via_core/` sources as the real firmware.

```bash
cd firmware/sim
powershell -ExecutionPolicy Bypass -File .\build_sim.ps1        # interactive console
powershell -ExecutionPolicy Bypass -File .\build_sim.ps1 -Test  # automated end-to-end (85 checks)
```

The script finds `g++` on PATH or falls back to MSVC (`cl.exe`) — **there is no `g++` on this machine
at all**, native or WSL, so it's always the MSVC path in practice. `pio run -e native` does **not**
work here for the same reason (PlatformIO's `native` platform invokes `g++` unconditionally).

`firmware/platformio.ini`'s `[env]` section sets shared `build_flags` (currently just `-Isrc`, needed
so `lib/via_core`'s real card-reader implementation can see `src/config.h` — see Architecture below).
**Per-`[env:name]` `build_flags` replace the `[env]` block instead of extending it** — every
`[env:name]` section must start with `${env.build_flags}` or it silently loses whatever's shared.

### Frontend (`frontend/`, Next.js MiniPay Mini App)

**Rewritten for VIAN — now fully read-only.** It reads `VIA_Operator.getVianToken()` to find VIAN's
address, then `balanceOf()` (shown directly as pesos, no conversion factor) and `getDebt()` (shown as a
pending-fare-loan warning when nonzero) — no `getPaymentToken()`/`allowance()`/`approve()` anywhere
anymore, since VIAN has no allowance concept and the passenger never signs anything at all: a recharge
is triggered by the backend, not the passenger (see Backend below). The old top-up buttons that called
`approve()` are gone; in their place is a "Cómo recargar" card that just shows the suggested amounts
(`TOP_UP_SUGGESTED_COP` in `lib/config.ts`, same $10k/$20k/$50k values `MIN_RECHARGE_COP` was already
suggesting) and a link to support — recharge today is a manual bank-transfer-then-tell-Via flow (see
Backend), not something a contract call from this app can do, so the UI doesn't pretend otherwise.
`lib/minipay.ts`'s `getWalletClient()` (the plain-viem-walletClient-outside-wagmi helper described
below) was removed along with it — there is currently no passenger-signed transaction left in the app
at all, so the empirical finding below about wagmi silently dropping `feeCurrency` is preserved as
reference, not live code; resurrect the same pattern (`createWalletClient({ chain, transport:
custom(window.ethereum) })`, never `useSendTransaction`) if a passenger-signed flow is ever added back.
The wagmi/MiniPay integration findings below (zero-click connect, module augmentation, prod-build-only
testing) are otherwise unaffected — they're about the WebView and wallet transport, not the token model.

**Balance and debt share one card, not two** (`app/page.tsx`) — user feedback mid-session: a passenger
never has both a positive balance and a pending debt at once (`_collectFare` always burns the balance
to zero before any debt accrues, see Architecture below), so showing them as two separate UI concepts
was redundant and confusing. One "Saldo" card shows the normal balance in the default color, or the
debt as a **negative** number in amber/warning styling when `getDebt() > 0` — same card, same title,
just a sign and a color flip. **The word "VIAN" (or any token name) never appears anywhere in the
UI** — also user feedback: the passenger should never know there's a token involved at all, only
pesos. `VIAN_SYMBOL` was removed from `lib/config.ts` entirely rather than left unused.
TOS/Privacy (`app/tos/page.tsx`, `app/privacy/page.tsx`) were rewritten too — they still described the
old COPm/`approve()`/treasury model, which is now factually wrong, not just stale.

```bash
cd frontend
npm install
cp .env.local.example .env.local   # NEXT_PUBLIC_RPC_URL, NEXT_PUBLIC_OPERATOR_ADDRESS
npm run dev                        # then expose via ngrok to test inside MiniPay — see below
npm run build && npm run lint
```

Uses **wagmi** (`injected()` connector only — no RainbowKit, whose multi-wallet selector modal
breaks MiniPay's required zero-click auto-connect) + `@tanstack/react-query`. An earlier version of
this project avoided wagmi entirely, reasoning that MiniPay's "2MB" figure was a hard Mini App
bundle cap — that's wrong: the 2MB figure is a marketing stat about the MiniPay **host app**, not a
documented Mini App bundle limit (checked directly against `docs.minipay.xyz`'s best-practices and
deployment pages, neither of which mention any such cap). MiniPay's own best-practices examples use
wagmi hooks. `lib/wagmi.ts` registers the app's `Config` type via TypeScript module augmentation
(`declare module "wagmi" { interface Register { config: typeof wagmiConfig } }`) — without this,
wagmi's hooks fall back to a generic `Config` type and lose Celo's chain-specific `feeCurrency`
field on transaction params. `useWriteContract` does **not** expose `feeCurrency` at all (not in its
parameter type even with the chain registered), and **`useSendTransaction` accepts `feeCurrency` at
the type level but silently drops it at runtime inside MiniPay** — confirmed on a real device: it
submits a plain legacy tx demanding native CELO instead of the requested fee currency. The working fix
(back when the app still sent a transaction — the pre-VIAN `approve()` top-up) was to stop using wagmi
for that one call and build a plain `createWalletClient({ chain, transport: custom(window.ethereum) })`
directly, matching the exact pattern in the Celo skill's `minipay-guide.md` "Send Stablecoin Payment"
example — see the Frontend intro above for why that helper is gone now and how to bring the pattern
back if a passenger-signed transaction ever returns. wagmi is still used for connection state
(`useAccount`/`useConnect`) and all reads (`useReadContract`/`useReadContracts`).
`lib/config.ts` reads `NEXT_PUBLIC_*` env vars **lazily** (not at module scope) — Next.js evaluates
that file during the build/SSR static-generation pass, and throwing there breaks the build even
though the page itself is `"use client"`. `isConfigured()` gates the UI instead.

MiniPay requires a physical device and HTTPS — `localhost` doesn't work. **Test against a production
build (`npm run build && npm run start`), never `npm run dev`** — confirmed empirically that Next's
dev server (Turbopack HMR/Fast Refresh) breaks React re-rendering inside MiniPay's WebView: the app
paints its initial state fine (proving hydration itself succeeds) but every subsequent `setState`
silently fails to commit, freezing the UI on whatever rendered first (e.g. permanently stuck on
"Conectando…") even though the underlying JS (timers, `window.ethereum` access) keeps running
correctly underneath. This was confirmed by comparing React state against a plain `setInterval` +
raw `textContent` counter injected outside React — the counter kept advancing while React's own
output never changed. The dev server's `/_next/webpack-hmr` WebSocket also fails outright over an
ngrok tunnel (visible in ngrok's request log as repeated `status_code: 0` upgrade attempts), which
is the likely trigger. Switching to a production build resolved it completely — the passenger
connected, balance/allowance loaded (this predates the VIAN rewrite; today it'd be balance/debt), and
the UI updated normally. MiniPay's own WebView is a release
build with `setWebContentsDebuggingEnabled` off (no `chrome://inspect` entry, even with the device
authorized via `adb`), so this had to be diagnosed via a temporary in-page error catcher
(`window.onerror`/`unhandledrejection` writing to a plain DOM node via a `beforeInteractive`
`next/script`) rather than remote DevTools — that scaffolding was removed once the cause was found,
except for the retry loop it led to (below).

```bash
npm run build && npm run start   # or PORT=3001 npm run start to run alongside `next dev`
npx ngrok http 3000              # (or 3001, matching whatever port start used)
```
then open the ngrok HTTPS URL inside MiniPay (Settings → About → tap Version 7× → Developer
Settings → Load Test Page).

**`ngrok` is not actually installed on this machine** (`npx ngrok` fails to find/download a binary) —
what's confirmed working here instead is **cloudflared**, already present at
`C:\Program Files (x86)\cloudflared\cloudflared.exe` (see the toolchain memory note). A quick tunnel
needs no account or token:

```powershell
Start-Process "C:\Program Files (x86)\cloudflared\cloudflared.exe" -ArgumentList "tunnel","--url","http://localhost:3001","--metrics","127.0.0.1:20241" -WindowStyle Hidden
```
then read the assigned hostname from the metrics endpoint (`curl http://127.0.0.1:20241/quicktunnel`)
instead of parsing it from stdout, since the process is detached. Used successfully this session to
test the VIAN rewrite on a real MiniPay device end-to-end (connect, balance, debt banner, recent
trips, all confirmed visually on-device). Quick tunnels expire silently — the hostname stops
resolving but the process stays alive — so "the link stopped working" means kill and relaunch, not
debug the app.

`app/page.tsx`'s wallet-detection effect retries for ~4s (polling every 200ms) instead of checking
`window.ethereum` once on mount — some wallets inject their provider a moment after the page's first
render, and a single synchronous check can race that and permanently report "no wallet".

## Architecture

### `VIAN.sol` — the fare token

Closed-loop ERC20, 1 VIAN = 1 COP, 18 decimals (no conversion factor to keep in sync anywhere). Only
`MINTER_ROLE`/`BURNER_ROLE` (granted to `VIA_Operator` alone at deploy) can move it; `_update` reverts
any transfer that isn't a mint (`from == 0`) or a burn (`to == 0`) — intransferible by construction,
not convention. `burn()` takes no allowance into account on purpose: the passenger never approves
anything, and the protection against an arbitrary charge comes from the price being contract-controlled
(`s_zonePrices`) and gated by a validator's signature, not from a spending cap the passenger set.

### `VIA_Operator.sol`

Fares are burned from the passenger's VIAN, not transferred to a treasury — there is no treasury
concept anymore.

**Collecting a fare** — two entry points funnel into the same private `_collectFare`:
- `collectFare(user, busId, zoneId, originZone, destinationZone, durationSeconds)` —
  `onlyRole(VALIDATOR_ROLE)`, the validator calls this directly and pays its own gas in native CELO.
- `collectFareWithSig(..., nonce, signature)` — **permissionless caller**. The validator signs an
  EIP-712 message off-chain; anyone (the relayer) can submit it on-chain and pay the gas, but
  `ecrecover` + `hasRole(VALIDATOR_ROLE, signer)` + a per-signer nonce mean the relayer can only relay
  a charge a real validator actually authorized. The typehash doesn't mention VIAN or any amount — the
  signature certifies "this trip happened," never what the contract does as a consequence, so it
  didn't need to change when the payment mechanism did.

`originZone`/`destinationZone` are places on the corridor (GPS-derived, see Firmware); `zoneId` is a
*tariff* — how many "bands" apart those places are, which is what actually prices the fare
(`s_zonePrices`). `FarePaid` emits all of it so a receipt can read "Chía → Tabio" instead of just a
tariff number.

**Fare loans**: if the passenger's balance falls short of the price, `_collectFare` burns whatever they
have and the remainder becomes debt (`getDebt`) — the same one-passenger-loan grace mechanic
TuLlave/ConectaSabana use, so a rider is never just stranded with no way to pay for a trip they're
already on. **The block on a second loan is enforced on-chain, not just in firmware**:
`_collectFare` reverts with `VIA_Operator__DeudaPendiente` at the very first line if
`s_debt[_user] > 0`, full stop, regardless of who calls it or how — a raw `cast send collectFare(...)`
bypassing firmware entirely hits the exact same revert. Firmware's own pre-check (`getDebt()` before
opening a trip, see below) is a UX/gas nicety that avoids sending a transaction that would revert
anyway; the contract is the real, only line of defense. Verified live: a second `collectFare` while
$4,000 of debt was still outstanding reverted, and reverted again after only partially repaying it
(any debt `> 0` blocks, not a threshold) — the "no second loan while the first is unpaid" rule holds
exactly. A recharge always pays down debt before crediting anything new:
`recharge(user, copAmount, paymentRef)` — `onlyRole(RECHARGER_ROLE)`, called by the backend — pays
down debt first and mints only the remainder, idempotent by `paymentRef` (the same reference twice
reverts with `VIA_Operator__PagoYaProcesado`, so a retried/duplicated webhook can't double-mint).

**Abuse controls**, both counters, neither one gates a real trip in the resale case:
- `MAX_DAILY_FARES_PER_VALIDATOR` (200) — hard cap, keyed by the authenticated **validator** (`msg.sender`
  for `collectFare`, the recovered `signer` for `collectFareWithSig`), never by the caller-supplied
  `busId` — `busId` has no cryptographic binding to anything, so keying the cap on it would let a
  compromised validator key spread cobros across invented bus ids to dodge the limit.
- `RESALE_ALERT_THRESHOLD` (20) — soft signal, keyed by **passenger**. Crossing it emits
  `HighFrequencyUsage` once and does *not* block boarding: every trip behind it is real (the bus
  carried them, GPS validated the zone), so the harm is informal fare resale, not ledger fraud — the
  right response is flagging for review, not stranding a family that shares one card on a normal day
  (that's exactly why there's no per-passenger cooldown either — see `git log` if curious why one was
  tried and reverted).

**Fare-category discount** (`FareCategory` enum, `setFareCategory`/`setCategoryDiscount`) — scaffolding
for student/senior discounts, applied in the price calculation but **inert today**: every wallet
defaults to `REGULAR` with 0% discount, so nothing currently changes behavior. It's there so that
activating a real discount later is just calling the two setters once eligibility verification exists
outside the contract, not another redeploy. Deliberately not modeled as a separate ERC-1155 token type
— a discount is a pricing rule based on who's riding, not a different currency, and multiplying token
types would just be reinventing the same pricing-table problem with more state.

**Cooperative registry** (`setBusOperator`/`getBusOperator`, `uint256 busId => uint256 operatorId`) —
an opaque id only; a cooperative's bank details deliberately never go on-chain (same reasoning as not
emitting passenger GPS coordinates — a public immutable ledger is the wrong place for either). See
Backend for what actually happens with the id.

Solidity in this repo follows the **Patrick Collins / Cyfrin Updraft style** — always apply this, not
just to these two contracts:
- Layout: license/pragma → imports → custom errors → contract (type declarations → state vars → events
  → modifiers → functions); functions ordered constructor → external → public → internal → private,
  view/pure last in each group.
- Naming: `s_` prefix for mutable storage, `i_` for immutables, `SCREAMING_SNAKE_CASE` constants, leading
  `_` on internal/private functions and their params.
- Custom errors (`VIA_Operator__Reason()`), not `require(cond, "string")`.
- Full NatSpec (`@title`/`@notice`/`@dev` on the contract, `@param`/`@return` on external/public
  functions).
- State is `private` with explicit `getXxx()` getters rather than `public` auto-getters (keeps the ABI
  name stable regardless of the `s_`/`i_` prefix).
- `forge-lint` (built into `forge build`) will flag the `s_`/`i_` naming as non-default — that's
  intentional, don't "fix" it back to mixedCase.

If a function's local variables push past ~12-14 (params + locals combined), the compiler fails with
"Stack too deep" — this has hit both `_collectFare` (fixed by extracting `_priceForUser` as its own
function) and a test helper (`_signCollectFare`/`_signStructHash` split). The fix is always the same:
pull a self-contained piece into its own function, not `--via-ir`.

### Firmware (`firmware/`) — GPS zone detection + tap-in/tap-out

`firmware/lib/via_core/` is hardware-agnostic C++ shared byte-for-byte between the real ESP32 firmware
and a desktop simulator (`firmware/sim/`) — nothing in it includes `<Adafruit_PN532.h>`, touches a
UART, or knows whether a UID/GPS fix came from real hardware or a fake array. Each peripheral has one
interface with two implementations chosen at compile time by `via_hal_config.h`
(`VIA_SIMULATED_CARD`/`VIA_SIMULATED_GPS`, or the coarse `VIA_SIMULATED_HARDWARE`):

| Interface | Simulated | Real |
|---|---|---|
| `viaReadCardUID()` / `viaCardUidToWallet()` (`via_card_reader.h`) | `via_card_reader_sim.cpp` | `via_card_reader_real.cpp` |
| `viaGpsReadFix()` (`via_gps_source.h`) | `via_gps_source_sim.cpp` | `via_gps_source_real.cpp` |

**Zone assignment is by nearest-neighbor, not a geofence.** An earlier design used 2.5km geofences and
silently failed to charge anyone boarding between two towns (worse: an unrecognized tap-in didn't
reject visibly, the *next* tap just opened a fresh trip instead of closing the real one). `viaZoneNearest()`
always returns the closest zone on the corridor; `VIA_ZONE_MAX_SNAP_M` (15km) is the only remaining
rejection, for a genuinely corrupt/out-of-corridor fix. Side effect accepted deliberately: the fare
jumps at the midpoint between two zones, which is inherent to any zone-based fare, not a bug.

**Neither zone assignment nor the fare table cares which direction the bus is going** —
`viaZoneNearest()` is a pure function of position, and `via_fare.cpp` prices by band-count between two
zones, not by which one came first (`viaFareCop(4, 1) == viaFareCop(1, 4)`, already covered by
`testFareTable()`). The desktop simulator's `firmware/lib/via_core/via_gps_source_sim.cpp` originally
only walked its 10-point route forward (Portal Norte → Tabio) — `viaSimGpsRetreat()` was added to walk
the same array backward for a return trip (`p`/`prev`/`b`/`back` in `sim_main.cpp`'s console; the
simulated clock still advances even going backward, since retreating is the bus, not time), and
`testReverseTrip()` exercises a full Tabio → Portal Norte round trip through the real GPS+tap flow
(not just the fare table in isolation) — checks went from 74 to 85. No changes needed anywhere else;
this was purely a gap in the toy test fixture, not the real logic.

**Tap-in/tap-out** (`via_trip.h/.cpp`, pure — no RPC, no hardware): first tap opens a trip and records
the origin zone; second tap (same UID) closes it, computes the tariff from origin→destination via
`via_fare.cpp`, and reports it. A `VIA_TRIP_DEBOUNCE_MS` (3s) window, keyed per-card not globally,
absorbs a PN532 reporting the same tap repeatedly while a card sits on the reader. Duration is only
ever knowable here — the tap-in never becomes a transaction, so if `durationSeconds` isn't captured in
the tap-out event it's lost for good.

**The fare-loan gate**: `viaTripHandleTap()` takes a `hasPendingDebt` bool, resolved by the caller
(`main.cpp`/`sim_main.cpp`) before calling in — it rejects opening a new trip (never closing one) if
true. Two-tier resolution, same pattern for both the wallet lookup and the debt check: try live
on-chain/network first (an `eth_call` to `getDebt()` for debt; an HTTP `GET` to the backend's card
registry for the wallet), fall back to a value cached on the card itself only when there's no
coverage. **The card cache is never the source of truth** — worst case of a stale or tampered cached
value is one wrong boarding decision in a dead zone, self-corrected the next time there's signal; it
never changes what gets charged, since that always comes from `s_zonePrices` on-chain.

**The on-card cache (`viaCard{Read,Write}Cached{Wallet,Debt}`) is deliberately unimplemented in the
real build** — not an oversight, a decision. It needs MIFARE **DESFire** (real AES authentication) to
mean anything; the cards in hand today are Classic, whose Crypto1 cipher is broken badly enough
(a Proxmark3 or some phone apps recover a sector key in seconds) that writing the auth+read/write
exchange without real DESFire hardware to validate against risks shipping crypto that looks right and
isn't. `firmware/SIMULATION.md` has the full reasoning and exactly what's pending. The sim-side
implementation (`via_card_reader_sim.cpp`) is real, in-memory, and drives the desktop simulator's
`d1`/`d2`/`d3` debt-toggle commands and its automated test coverage.

Two of the three hardcoded `SIM_CARDS` wallet addresses in `via_card_reader_sim.cpp` had **invalid
EIP-55 checksums** (Pasajero 2 and 3 — only Pasajero 1's happened to be correct) — harmless on-chain
(Solidity doesn't check checksums) but rejected outright by viem's strict address validation the
moment either was used with the backend or any viem-based script. Fixed to the correct checksummed
casing (same bytes, different case) — worth remembering if a fourth test card is ever added by hand
instead of via `cast wallet new`/`getAddress()`.

**`viaCardUidToWallet()`'s real implementation** does an HTTP `GET` to the backend's `CARD_REGISTRY_URL`
+ hex(uid) (see Backend below), write-through caching the result to the card on success. Both this and
the debt check share a small last-lookup memo (`g_lastResolvedUid`/`g_lastResolvedWallet` in
`via_card_reader_real.cpp`) so one physical tap — which needs the wallet resolved twice, once by
`main.cpp` to decide on the debt check and once inside `via_trip.cpp` for the event — doesn't fire the
HTTP call twice.

Board: ESP32 DevKit V1 today (target migration: ESP32-S3). Uses the **Web3E** Arduino library, but only
for offline cryptography — `Contract::SetupContractData` (ABI encoding, also reusable for read-only
`eth_call` data, no signing needed), `Contract::SignTransaction` (local signing), `KeyID` (address
derivation). It deliberately does **not** use Web3E's own `Web3::Eth*()` RPC methods, because those are
structurally broken for this project:
- `Web3::exec()` always opens a `WiFiClientSecure` (TLS-only) — no plain HTTP, so it can't talk to a
  local Anvil node.
- `selectHost()` resolves the RPC host from a hardcoded table keyed by chain ID (`nodes.h`) that has
  **no entry for 31337 (Anvil) or any Celo chain** — falls through to an empty host.
- Its RLP encoder (`Contract::RlpEncode`) only builds **legacy (type-0) transactions** (6 fields +
  EIP-155 chain ID) — there's no way to express Celo's CIP-64 `feeCurrency` field. This is why fee
  abstraction lives in the relayer/backend, not the firmware.

So `main.cpp` implements its own tiny JSON-RPC client (`rpcCall()` via `HTTPClient`) against
`RPC_HOST:RPC_PORT` from `config.h`, and uses Web3E only for signing/encoding.

`main.cpp`'s `collectFare()` signs and submits a legacy tx calling `collectFare(...)` directly —
validated end-to-end against a live ESP32 + a real Celo Sepolia deploy (real `FarePaid` event, real
VIAN `Transfer`/burn, confirmed via `eth_getLogs`, not just a tx hash — though that deploy predates
VIAN, see the Commands note above). It still calls the contract directly (`onlyRole(VALIDATOR_ROLE)`,
pays its own gas in native CELO) rather than going through the relayer's `collectFareWithSig` meta-tx
path — that rewrite (sign EIP-712, POST to `/collect-fare`) is still future work.

**`GAS_PRICE` in `config.h` is a hardcoded constant and *will* go stale** — hit this directly on a real
device against Celo Sepolia: `GAS_PRICE` was 20 Gwei while the network's actual current price had
drifted to 52.5 Gwei. The signed tx was still fully valid (correct signature, correct recovered sender,
correct chain ID, correct calldata) and the RPC happily accepted it (`eth_sendRawTransaction` returned
a real hash, logged as `[ÉXITO]`), but it just sat under-priced in the mempool indefinitely with no
error ever surfacing back. **A tx being accepted by the RPC is not proof it will ever be mined** — for
a legacy/manually-signed tx specifically, check for a receipt (or the nonce advancing) before trusting
`[ÉXITO]`. Fixed by `getNonceAndGasPrice()`, which calls `eth_gasPrice` (batched together with the
nonce fetch) before every `collectFare()` and signs with that value **+20%** headroom, falling back to
the `GAS_PRICE` constant only if the RPC call itself fails. (The backend independently hit the exact
same class of bug from a different angle — see Backend below — and used the identical fix: fetch fresh,
pad by 20%, right before sending, never trust a value computed earlier.)

**`getNonceAndGasPrice()` batches the nonce + gas price fetch into one JSON-RPC array request** instead
of two sequential `rpcCall()`s — each call is a full TLS handshake from the ESP32 over Wi-Fi, the
dominant source of tap-to-confirmation delay (not the PN532 — a MIFARE read is sub-second even on a
cheap module). `extractQuotedJsonField()` has an optional `searchFrom`/`endPosOut` pair so the same
`"result"` key can be pulled out twice from one batch response without a full JSON parser.

**Destruction-order bug, found once already and worth re-checking in any new networking code**: both
`rpcCall()` and `getNonceAndGasPrice()` must declare `WiFiClientSecure client` in the **same, outer
scope as `HTTPClient http`, before it** (not nested inside an `if` block) — C++ destroys locals in
reverse declaration order, and `http.begin(client, url)` stores a reference to `client` that
`~HTTPClient()` dereferences at teardown. Get the order wrong and it's a real, silent
`Guru Meditation Error (LoadProhibited)` reboot with nothing reaching Serial — looked identical to
"nothing happened" until the full unfiltered boot log was captured.

**Two real bugs found in vendored Web3E, patched in `.pio/libdeps/*/Web3E/src/Contract.cpp` (all
PlatformIO envs) — live in a gitignored, fetched dependency, so they're silently lost on any clean
libdeps reinstall (`pio pkg install`, CI, a fresh clone) and must be reapplied. Consider reporting
upstream or vendoring a patched fork if this keeps biting:**
- `SetupContractData`'s `char tmp[strlen(func)]` is missing the `+1` for the null terminator —
  guaranteed one-byte stack overflow on every call. Fix: `strlen(func) + 1`.
- `RlpEncodeForRawTransaction` RLP-encodes `R`/`S` as fixed 32-byte arrays without stripping leading
  zero bytes; RLP requires canonical (minimal) integer encoding, and ~1/256 of real signatures have a
  leading zero, so Anvil/revm rejects those with `"Failed to decode transaction"` — a probabilistic
  fraction of taps failing, nothing to do with payload size. Fix: strip leading zero bytes from `R`
  and `S` before encoding (mirroring what `export_bits_truncate()` already does for `V`/`value`).

### Backend (`backend/`) — recharges and settlement

Express + viem, same shape as `relayer/`. Three responsibilities, all reading the chain as the source
of truth rather than keeping a parallel database of what happened:

- **Card registry** (`cardRegistry.ts`, `GET`/`POST /cards`) — what the validator's
  `viaCardUidToWallet()` queries over HTTP (see Firmware above). JSON-file backed
  (`CARD_REGISTRY_FILE`), `POST` gated by a shared `X-Admin-Secret` header.
- **Recharge** (`recharge.ts`, `manualRecharge.ts`, sharing a core in `rechargeCore.ts`) — turns a
  confirmed peso payment into `VIA_Operator.recharge()`. Both entry points call the exact same
  `submitRecharge()`, so they submit an identical transaction regardless of how the backend heard
  about the payment:
  - `POST /webhook/recharge` — a payment gateway's webhook. Implemented against **Wompi** specifically
    (not a generic placeholder): the signature scheme (SHA256 of `signature.properties` values,
    concatenated in order, + `timestamp` + the dashboard's events secret) was verified character-for-
    character against Wompi's own documented worked example before trusting it, and
    `verifyPaymentWithGateway()` re-queries `GET /v1/transactions/{id}` against Wompi's real API
    (sandbox by default; production is an explicit opt-in via `WOMPI_API_BASE_URL`) rather than
    trusting the webhook's payload — a valid signature proves Wompi sent *that* payload, not that the
    transaction's status is still current (a later chargeback/void wouldn't retroactively invalidate
    an old signature). **Not in production use.** See "Wompi vs. Movii" below.
  - `POST /admin/recharge` — an operator manually confirms a bank transfer and triggers the recharge
    by hand, `X-Admin-Secret`-gated, no gateway involved. **This is the real path in production use
    today.** Deliberately exempt from `MIN_RECHARGE_COP` (see below) — that floor exists only to
    absorb a gateway's fixed per-transaction fee, and a manual recharge has none.
  - `MIN_RECHARGE_COP` (default 10,000) on the gateway path only: with a percentage + fixed-fee
    gateway, a small recharge loses an absurd fraction to the fee (~30% on a $3,000 recharge at
    Wompi's public card/Nequi rate — the same failure mode that killed the original COPm-onramp
    design, just smaller in absolute pesos). The three amounts already suggested in the (stale)
    frontend UI — $10k/$20k/$50k — turn out to roughly bound where the fee stops being absurd.
- **Settlement** (`settlement.ts`, `GET /settlements/:date`) — aggregates a day's `FarePaid` (full
  fare) and `FareLoanIssued` (uncollected portion) events per cooperative (via `getBusOperator`,
  cached per run), chunked `getLogs` in `LOGS_CHUNK_BLOCKS` (100k, same limit already confirmed
  against Forno in `frontend/lib/config.ts`) from `DEPLOY_BLOCK` up to the **`'finalized'`** block tag
  — not `'latest'`: Celo is an OP Stack L2, the recent tip can still reorg, and a daily/T+1 settlement
  can afford the ~20 minutes finality takes on Celo Sepolia rather than risk paying out on a fare a
  reorg later erases. Groups by the event's own `timestamp` field, not block number, so day boundaries
  don't need block-timestamp resolution. Calculation only — no real payout rail wired up yet;
  `operators.ts` holds each cooperative's name/bank account/commission (JSON-backed, deliberately
  off-chain — same reasoning as `getBusOperator` being an opaque on-chain id).

**Wompi vs. Movii — still being decided, not resolved.** Researched both in depth (not from memory —
verified against each provider's real documentation/worked examples):
- **Wompi** (Bancolombia's gateway): real sandbox, real documented webhook signature scheme (now
  implemented and verified, see above), supports card/PSE/Nequi for collection today; **Bre-B as a
  collection method is "próximamente,"** not live. Public rate card is roughly 3.49%+$700+IVA
  (card/PSE) or 1.99%+$700+IVA (Nequi) — Wompi itself says real commercial rates are negotiated by
  volume, so treat these as an upper bound, not a quote. Merchant onboarding needs a legal-entity
  RUT + a Bancolombia (or Nequi) account to receive settled funds — a real banking relationship, not
  just an API signup.
- **Movii**: an SEDPE (Colombian e-money fintech) positioning itself as a Bre-B *aggregator* — "one
  connection opens all ~218 participating entities," covering collection (not just the
  payout/dispersion side other providers like Wompi and Cobre focus on). No public self-serve docs
  found (unlike Wompi's), no confirmed pricing or signature scheme — the site funnels to a sales
  conversation, so nothing here has been implemented or verified the way the Wompi path has.
- The deeper finding underneath both: **Bre-B itself has no unified public API.** It's "not an
  application" (Banco de la República's own words) — accessed only through each participating
  entity's own channels. Every aggregator (Movii, Minka, Cobre, Wompi) built its own private N-way
  integration with individual banks/wallets and sells access to *that*, rather than there being one
  API to integrate with once. This is why "just build our own Bre-B listener across every bank" was
  ruled out as a serious option — it's redoing infrastructure work these companies already sell.

`rechargeCore.ts`'s `submitRecharge()` fetches fresh `maxFeePerGas`/`maxPriorityFeePerGas` via
`publicClient.estimateFeesPerGas()` and pads both 20% before every `sendTransaction` — found live,
testing the manual endpoint against real Celo Sepolia: viem's automatic estimate occasionally landed
below the block's base fee by send time ("max fee per gas less than block base fee"). Same class of
bug, same fix, as the firmware's own `GAS_PRICE` staleness (see Firmware above) — don't reuse a
gas/fee value computed earlier than the moment of signing on this network.

**A `RECHARGER_ROLE` account needs a small *native* CELO balance, not just the `feeCurrency` (USDm),
even though `recharge()` pays its gas in USDm via CIP-64.** Found live setting up a fresh
`via-recharger` account (funded with 0.1 USDm, 0 native CELO): every `submitRecharge()` call reverted
with `"gas required exceeds allowance (0)"` — the exact generic error CLAUDE.md already documented for
a *totally* unfunded account — even though the fee-currency balance was real and sufficient.
`eth_estimateGas` apparently checks native balance during simulation regardless of the `feeCurrency`
override. Sending 0.05 CELO (from `via-admin`, which has plenty) fixed it immediately; the actual
recharge still settles in USDm as intended, this is purely an estimation-time requirement. Keep any
new `RECHARGER_ROLE`/`VALIDATOR_ROLE` account topped up with a trace of native CELO even if its real
spending is entirely in a fee currency.

### Networks

Celo migrated to an L2 (OP Stack) in March 2025. **Alfajores is deprecated** — confirmed live via
`docs.celo.org` and `faucet.celo.org` (which now only offers Celo Sepolia). Use Celo Sepolia as the
testnet step before mainnet.

| | Celo Sepolia (testnet) | Celo Mainnet |
|---|---|---|
| Chain ID | `11142220` | `42220` |
| RPC | `https://forno.celo-sepolia.celo-testnet.org` | `https://forno.celo.org` |
| Explorer | celo-sepolia.blockscout.com | celoscan.io |
| Faucet | faucet.celo.org, Google Cloud Web3 faucet | — |
| Fare token | VIAN — deployed fresh alongside `VIA_Operator`, no fixed address | VIAN — same |

There's no fixed VIAN address to record here the way COPm's used to be — it's Via's own token,
deployed together with `VIA_Operator` on whichever network you target (see Commands above). The
relayer and backend still pay their own transaction gas in a Celo fee-currency token via CIP-64 — that
hasn't changed, it just no longer has anything to do with the passenger, who doesn't pay gas at all
under VIAN:
- USDm, Celo Sepolia: `0xdE9e4C3ce781b4bA68120d6261cbad65ce0aB00b`
- USDm, Celo Mainnet: `0x765DE816845861e75A25fCA122bb6898B8B1282a`
- FeeCurrencyDirectory, Celo Sepolia (queried directly with `getCurrencies()` to confirm which tokens
  are valid `feeCurrency` values at the protocol level): `0x9212Fb72ae65367A7c887eC4Ad9bE310BAC611BF`

### `.agents/skills/celopedia-skill` — Celo reference skill, verify before trusting

Installed via `npx skills add celo-org/celopedia-skills`, symlinked at `.claude/skills/celopedia-skill`.
Useful for Celo ecosystem questions (network info, contract addresses, fee-abstraction mechanics,
MiniPay/DeFi reference). **Its bundled `contracts.md` testnet address table has been caught stale at
least once** (a USDm address that didn't match the real on-chain token) — always independently verify
any address it gives you against Blockscout/Celoscan before using it in a deploy or config.

## Blockchain code conventions (from `celopedia.md`)

`celopedia.md` at the repo root is a Celo-specific rules file (originally written for Copilot, applies
here too):
- Always write blockchain code in **viem** + TypeScript. Never ethers.js or web3.js.
- For any React/Next.js frontend, use **Wagmi** hooks.
- Target wallet is **MiniPay**: user identity is a phone number, not a raw hex address.
- Banned jargon in user-facing strings: no "Gas" or "Tokens" — use "Network fee" and "Digital Pesos
  (cCOP)" / "Digital Dollars". (With VIAN this mostly stops applying to the passenger at all — they
  never see gas or a token name — but still applies to any Via-internal/admin-facing surface that
  talks about the underlying mechanics.)
- Always pass viem's `feeCurrency` param with the real fee-currency contract address when sending a
  transaction (native fee abstraction).

## Git workflow

- Commits land in small, scoped batches (contracts, firmware, backend, frontend, docs each committed
  separately) — easier to review and to revert independently if one part turns out wrong. Don't
  bulk-stage the whole working tree in one commit. (This repo used to be tracked under Celo's "Proof
  of Ship" program; that program has since ended, but the scoped-commit habit is worth keeping on its
  own merits.)
- Commit messages do **not** include a `Co-Authored-By` trailer.
- Merging `feature/vian-token` into `main` (and opening the PR — `gh` isn't installed here, do it from
  the GitHub web UI) is intentionally being held until the system has been validated against real
  ESP32 hardware, not just the desktop simulator + a real chain. Don't merge or open the PR
  proactively; wait to be asked.
