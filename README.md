# Via Network 🚌

**Cash-free public transit fare payment for Bogotá/Cundinamarca, Colombia — built on Celo.**

[![CI](https://github.com/leonardo1309/Via_Network/actions/workflows/test.yml/badge.svg)](https://github.com/leonardo1309/Via_Network/actions/workflows/test.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)
[![Solidity](https://img.shields.io/badge/Solidity-%5E0.8.20-363636)](src/VIA_Operator.sol)
[![Built on Celo](https://img.shields.io/badge/Built%20on-Celo-FCFF52)](https://celo.org)

## Overview

Via Network is a DePIN (Decentralized Physical Infrastructure Network) project: a physical validator
(ESP32 + PN532 RFID reader + GPS) mounted on a bus reads a passenger's RFID card, determines the
boarding/alighting zone by GPS, and settles the fare for the segment traveled directly on-chain.

Passengers pay in **VIAN**, Via's own closed-loop service token (1 VIAN = 1 COP, non-transferable) —
not a stablecoin. A passenger tops up in Colombian pesos through a conventional rail (bank transfer,
Nequi, Bre-B...); a backend service mints VIAN to their wallet once the payment is confirmed, and the
validator burns it on each fare. This replaced an earlier design that pulled a stablecoin (COPm)
directly from the passenger's wallet: retail crypto onramp fees (~USD $0.88/transaction) made that
unworkable for a $1,500–5,000 COP fare — a passenger would lose more to the onramp than the ride cost.

The validator device signs the authorization locally: the physical tap is the source of truth for
"this passenger, this bus, this fare, this trip" — not whichever backend happens to relay it.

## Table of Contents

- [Architecture](#architecture)
- [Prerequisites](#prerequisites)
- [Smart Contracts](#smart-contracts-foundry)
- [Relayer](#relayer)
- [Backend](#backend)
- [Firmware](#firmware-esp32)
- [Frontend](#frontend-minipay-mini-app)
- [Networks](#networks)
- [Project Status](#project-status)
- [License](#license)

## Architecture

The repository has five independent subprojects, each with its own toolchain:

| Path                       | Stack                       | Purpose                                                          |
| --------------------------- | --------------------------- | ----------------------------------------------------------------- |
| `src/`, `script/`, `test/` | Foundry / Solidity          | On-chain contracts, `VIAN` (the token) + `VIA_Operator`            |
| `firmware/`                | C++ / PlatformIO / ESP32    | Physical validator firmware (ESP32 + PN532 RFID reader + GPS)    |
| `relayer/`                 | TypeScript / viem / Express | Pays gas on behalf of validators via Celo fee abstraction        |
| `backend/`                 | TypeScript / viem / Express | Card registry, VIAN recharges, daily settlement to cooperatives  |
| `frontend/`                | Next.js / viem / TypeScript | "VIA Pay" — passenger-facing MiniPay Mini App                    |

### How a fare gets collected

The validator determines the current zone by GPS (nearest-zone assignment, not a geofence — a
passenger boarding between two towns still gets a valid fare) and runs a tap-in/tap-out state
machine: the first tap opens a trip and records the origin zone; the second closes it, computes the
tariff from the origin→destination pair, and charges it.

`VIA_Operator` exposes two ways to submit that charge, both funneling into the same logic — burning
VIAN from the passenger. The contract never mints or moves VIAN except through these two paths.

1. **`collectFare(user, busId, zoneId, originZone, destinationZone, durationSeconds)`** — the
   validator calls this directly and pays its own gas in native CELO. Requires `VALIDATOR_ROLE`.
2. **`collectFareWithSig(...)`** — the validator signs the same charge as an EIP-712 message
   off-chain instead of submitting a transaction; a relayer (or anyone) can relay it on-chain and
   pay the gas — in a Celo fee-currency token, via Celo's native fee abstraction — but cannot
   fabricate a charge the validator didn't actually sign.

If the passenger's VIAN balance doesn't cover the fare, the contract burns what's there and the
shortfall becomes a one-time "fare loan" (`getDebt`) — the same grace mechanism TuLlave/ConectaSabana
use. A pending loan blocks boarding again until the next recharge pays it off first; the contract
never just reverts and strands someone who already got on the bus.

`setZonePrice`/`setBusOperator` (admin-only) let fares and each bus's assigned cooperative change
without a redeploy, and `deactivateBus` revokes a validator's role immediately if a device is lost or
compromised. A daily cap per validator (`MAX_DAILY_FARES_PER_VALIDATOR`) bounds the damage a
compromised validator key can do, and an unrelated per-passenger signal (`HighFrequencyUsage`) flags
— without ever blocking — a wallet used for what looks like informal fare resale.

## Prerequisites

| Tool                                                                                          | Used for                            | Install                                                     |
| ----------------------------------------------------------------------------------------------- | ------------------------------------ | -------------------------------------------------------------- |
| [Foundry](https://book.getfoundry.sh/getting-started/installation) (`forge`/`cast`/`anvil`)   | Smart contracts                     | `curl -L https://foundry.paradigm.xyz \| bash && foundryup` |
| [Node.js](https://nodejs.org/) 18+                                                            | Relayer, Backend, Frontend          | —                                                             |
| [PlatformIO Core](https://docs.platformio.org/en/latest/core/installation/index.html) (`pio`) | Firmware                            | `pip install -U platformio`, or the VS Code extension       |
| [ngrok](https://ngrok.com/download)                                                           | Testing the Mini App inside MiniPay | —                                                             |

> On Windows, Foundry and PlatformIO are commonly run from WSL / a Python virtualenv respectively — if
> a command isn't found in your shell, check whether it was installed somewhere else before assuming
> it's missing.

## Smart Contracts (Foundry)

```bash
forge build              # compile
forge test -vvv          # run the test suite
forge fmt --check        # formatting check (CI runs this)
```

Deployment (`script/Deploy.s.sol`) deploys `VIAN` and `VIA_Operator` together and wires
`MINTER_ROLE`/`BURNER_ROLE` between them in one script — there's no external payment-token address to
resolve per network anymore (VIAN isn't a stablecoin with a different deployment per chain; it's
minted fresh alongside the operator every time). There's no treasury address either: fares are burned,
not transferred, and settlement to a transport cooperative happens off-chain, in pesos — see
[Backend](#backend).

**Local (Anvil)** — `PRIVATE_KEY` in `.env` is fine here, it's just one of Anvil's well-known
throwaway test keys with no real funds:

```bash
anvil                                                            # local chain, in its own terminal
forge script script/Deploy.s.sol --rpc-url http://localhost:8545 --broadcast   # local
```

**Celo Sepolia / Mainnet** — a real private key never touches `.env`. Import it once into an
encrypted Foundry keystore (prompts for the key and an encryption password interactively; nothing
is written in plaintext):

```bash
cast wallet import via-deployer --interactive
```

Then deploy by name — Foundry prompts for the keystore password at broadcast time:

```bash
forge script script/Deploy.s.sol --rpc-url celo_sepolia --account via-deployer --sender <YOUR_ADDRESS> --broadcast --verify
```

`rpc_endpoints` and `[etherscan]` for `celo_sepolia` and `celo` are preconfigured in `foundry.toml`.

## Relayer

A minimal Express + [viem](https://viem.sh) service that submits validator-signed fare charges on-chain
and pays gas in a Celo fee-currency token instead of native CELO ([CIP-64](https://github.com/celo-org/celo-proposals/blob/master/CIPs/cip-0064.md) fee abstraction).
Unaffected by the VIAN token change — `collectFareWithSig`'s shape didn't move.

```bash
cd relayer
npm install
cp .env.example .env    # RELAYER_PRIVATE_KEY, RPC_URL, OPERATOR_ADDRESS, FEE_CURRENCY_ADDRESS
npm run dev              # tsx watch src/index.ts
```

| Endpoint                | Purpose                                                               |
| ------------------------ | ----------------------------------------------------------------------- |
| `GET /nonce/:validator` | Next nonce a validator should sign for                                |
| `POST /collect-fare`    | Relays a signed `{user, busId, zoneId, nonce, signature}` fare charge |

## Backend

A small Express + viem service with three responsibilities, all reading the chain as the source of
truth rather than keeping a parallel database of what happened:

| Endpoint(s) | Purpose |
| --- | --- |
| `GET /cards/:uid`, `POST /cards` | Card registry — resolves a physical card UID to a passenger wallet. What the validator's `viaCardUidToWallet()` queries when it has network coverage (see Firmware); falls back to an on-card cache otherwise. |
| `POST /webhook/recharge`, `POST /admin/recharge` | Turns a confirmed peso payment into an on-chain `recharge()` call — mints VIAN, or pays down an outstanding fare loan first if the passenger had one. |
| `GET /settlements/:date` | Aggregates that day's `FarePaid`/`FareLoanIssued` events per cooperative, as the input for a bank transfer to each operator. The calculation only — no payout rail is wired up yet. |

**The passenger-recharge collection method is still being decided — Wompi vs. Movii.** Both are
Colombian payment rails; `POST /webhook/recharge` is implemented and verified against Wompi's real,
documented webhook signature scheme, but isn't in production use yet (no merchant account, no
confirmed commercial rate — a small recharge is very sensitive to a gateway's fixed per-transaction
fee, the same problem that killed the original COPm-onramp design). Movii is being evaluated as an
alternative: it aggregates Bre-B collection across ~218 participating entities behind one
integration, rather than one bank/wallet at a time. `POST /admin/recharge` — an operator manually
confirms a bank transfer and triggers the recharge, no gateway involved — is the path actually in use
today while that decision is pending.

```bash
cd backend
npm install
cp .env.example .env    # RECHARGER_PRIVATE_KEY, RPC_URL, OPERATOR_ADDRESS, FEE_CURRENCY_ADDRESS, ...
npm run dev               # tsx watch src/index.ts
```

## Firmware (ESP32)

ESP32 DevKit V1 + PN532 NFC reader (I2C) + GPS module (UART). Built with [PlatformIO](https://platformio.org).
The core logic (NMEA parsing, zone assignment, fare table, the tap-in/tap-out state machine) lives in
`firmware/lib/via_core/`, hardware-agnostic and shared byte-for-byte with a desktop simulator — see
[`firmware/SIMULATION.md`](firmware/SIMULATION.md) for running the whole flow without any hardware at
all, and for the exact list of what's still hardware-dependent.

```bash
cd firmware
cp src/config.example.h src/config.h   # fill in WiFi, RPC, deployed contract address, validator key
pio run -e esp32dev-local -t upload    # or esp32dev-testnet for Celo Sepolia
pio device monitor --port <COMx> --baud 115200
```

The validator's derived address (from `PRIVATE_KEY` in `config.h`) needs `VALIDATOR_ROLE` on the
deployed `VIA_Operator` before it can charge fares:

```bash
cast send <VIA_OPERATOR_ADDRESS> "grantRole(bytes32,address)" $(cast keccak "VALIDATOR_ROLE") <VALIDATOR_ADDRESS> \
  --rpc-url <RPC_URL> --private-key <ADMIN_PRIVATE_KEY>
```

At tap-in, the validator also checks whether the passenger has a pending fare loan (`getDebt`) before
letting them board — first via a live `eth_call`, falling back to a cache written to the card itself
if there's no coverage. That on-card cache requires MIFARE **DESFire** hardware (real AES
authentication) to be trustworthy; it's deliberately left unimplemented against the current Classic
cards rather than shipping crypto code no one could validate against real hardware — see
`firmware/SIMULATION.md` for the reasoning and exactly what's pending.

Cryptography (ABI encoding, transaction signing) is handled locally by the [Web3E](https://github.com/AlphaWallet/Web3E)
library; JSON-RPC transport is a small hand-rolled HTTP client, since Web3E's own RPC methods are
TLS-only and don't recognize Anvil's or Celo's chain IDs.

## Frontend (MiniPay Mini App)

"VIA Pay", built to run inside [MiniPay](https://www.opera.com/products/minipay), Celo's stablecoin
wallet. [wagmi](https://wagmi.sh) (`injected()` connector, no RainbowKit — its multi-wallet modal
breaks MiniPay's required zero-click auto-connect) for connection state and reads.

**Fully read-only under VIAN.** The passenger never signs anything — no `approve()`, no allowance,
no top-up button that calls a contract. The app reads `VIA_Operator.getVianToken()` to find VIAN,
then shows `balanceOf()` as plain pesos and `getDebt()` as a warning (balance and debt share one
card: a positive number normally, a negative one in amber when a fare loan is pending — a passenger
never has both at once, since a fare always burns the balance down to zero before any debt accrues).
Recharging today is a manual bank-transfer-then-tell-Via flow (see [Backend](#backend)), so the "How
to recharge" card just shows suggested amounts and a support link, nothing the app can trigger itself.
The word "VIAN" — or any token name — never appears in the UI; to the passenger it's just pesos.

```bash
cd frontend
npm install
cp .env.local.example .env.local   # NEXT_PUBLIC_RPC_URL, NEXT_PUBLIC_OPERATOR_ADDRESS
npm run dev
```

MiniPay requires a physical device and HTTPS — `localhost` doesn't work there. **Use a production
build, not `npm run dev`** — confirmed on a real device that Next's dev server (HMR/Fast Refresh)
breaks React re-rendering inside MiniPay's WebView (the page paints once and then freezes, even
though the underlying JS keeps running):

```bash
npm run build && npm run start   # PORT=3001 npm run start to run alongside a dev server
npx ngrok http 3000              # or 3001, matching whatever port start used — cloudflared works too
```

Open the ngrok HTTPS URL inside MiniPay (Settings → About → tap Version 7× to unlock Developer
Settings → enable Developer Mode → Load Test Page).

## Networks

Celo migrated to an OP Stack L2 in March 2025. **Alfajores is deprecated** — Celo Sepolia is the current
testnet step before mainnet.

|               | Celo Sepolia (testnet)                                             | Celo Mainnet                                      |
| --------------- | ---------------------------------------------------------------------- | ----------------------------------------------------- |
| Chain ID      | `11142220`                                                         | `42220`                                            |
| RPC           | `https://forno.celo-sepolia.celo-testnet.org`                      | `https://forno.celo.org`                           |
| Explorer      | [celo-sepolia.blockscout.com](https://celo-sepolia.blockscout.com) | [celoscan.io](https://celoscan.io)                 |
| Faucet        | [faucet.celo.org](https://faucet.celo.org)                         | —                                                   |
| Fare token    | VIAN — deployed fresh alongside `VIA_Operator`, no fixed address   | VIAN — same                                        |

> There's no fixed VIAN address to list here the way COPm's used to be: it's Via's own token,
> deployed together with `VIA_Operator` by `script/Deploy.s.sol` on whichever network you target —
> see [Smart Contracts](#smart-contracts-foundry). The relayer and backend still pay their own
> transaction gas in a Celo fee-currency token (USDm on both networks) via CIP-64 — that hasn't
> changed, it just no longer has anything to do with the passenger, who never pays gas at all.

## Project Status

Current state, honestly:

- ✅ **Smart contracts** — `VIAN` + `VIA_Operator` (VIAN token model: recharge, fare loans, daily
  caps, per-cooperative registry), fully tested, and redeployed to Celo Sepolia with the full
  passenger loop (recharge → fare → debt → alert threshold) verified live on-chain, not just in
  `forge test`.
- ✅ **Firmware** — GPS zone detection and the tap-in/tap-out state machine validated end-to-end
  (desktop simulator + a live ESP32 against a real Celo Sepolia deploy), in both directions of the
  corridor. The fare-loan gate at tap-in works both on-chain and via an on-card fallback; the
  fallback itself needs DESFire hardware to be trustworthy, which isn't in hand yet — **real ESP32
  hardware validation of the redeployed contract specifically is still pending**, everything above
  was proven via the desktop simulator plus real chain calls.
- ✅ **Relayer** — functional fee-abstraction service for `collectFareWithSig`, unaffected by the
  token change.
- 🚧 **Backend** — card registry, recharge (webhook + manual), and settlement calculation all built
  and tested against a live server and real chain data, including a dedicated `RECHARGER_ROLE`
  account kept deliberately separate from the admin key. **The actual payment-collection method
  (Wompi vs. Movii) is still being decided** — manual recharge is the real path in production use
  for now.
- ✅ **Frontend** — rewritten for VIAN, fully read-only, tested on a real MiniPay device against the
  live Celo Sepolia deploy (connect, balance, debt warning, recent trips all confirmed on-screen).
- 🔜 **Next up** — a control panel for transport cooperatives (their buses, fares, balance/pending
  settlement). Not started; see `CLAUDE.md` → "Next up: a control panel for cooperatives" for what
  already exists to build on and what's genuinely missing (per-cooperative auth, mainly).

## License

[MIT](LICENSE)

## Open design questions

Kept from earlier notes, annotated with what's since been resolved and what's still genuinely open:

- ~~There must be various treasuries for different companies, right now there's only one~~ —
  **resolved**: there's no treasury at all now. Fares are burned, not transferred; each cooperative
  is settled off-chain in pesos, with an on-chain `busId → operatorId` registry (`setBusOperator`) as
  the auditable link. See [Backend](#backend).
- ~~There must be a way to keep track of fares paid, for a receipt at the end of the month~~ —
  **resolved**: `FarePaid` events are that record; `GET /settlements/:date` aggregates them daily.
- ~~Who is paying the network fees? User must only need one type of token~~ — **resolved**, further
  than originally asked: the passenger doesn't pay gas *or* sign a transaction at all anymore.
- ~~Number of fares allowed — should it add to the actual number?~~ — **resolved by replacement**:
  there's no ride-count allowance concept anymore. Balance is in pesos, and a recharge always pays
  down debt first, then credits the rest.
- ~~When does fare get paid, tap-in or tap-out?~~ — **resolved**: always tap-out, once the full
  segment is known. The allowance-gaming question under it doesn't apply anymore either.
- **Still open** — is tap-in/tap-out per-bus workable, or does it need two validators covering both
  ends of a trip? (See `firmware/SIMULATION.md` → known gaps.)
- **Still open** — tap in with one method (NFC) and out with another (QR)?
- ~~How does onramp work in MiniPay, what allies does MiniPay have in Bogotá?~~ — **superseded**: the
  onramp-into-a-stablecoin approach itself was abandoned (see Overview) — this no longer applies to
  the current design.
- **Still open** — QR generation/scanning as a second tap method (GM65 barcode/QR module).
- **Partially addressed** — offline behavior: the tap-in fare-loan check has a two-tier on-chain/
  on-card fallback (see Firmware), but full offline batching of trips still isn't built — open trip
  state lives in the validator's RAM and is lost on a reset.
- **Promoted to the next planned step** (2026-08-20) — a company/cooperative dashboard: balance
  visibility, buses, fares, and whatever else turns out necessary. `setZonePrice`/`setBusOperator`/
  `deactivateBus` already exist as underlying primitives if it ends up doing more than just
  displaying data; who should be allowed to call `deactivateBus` (Via only, or the cooperative too?)
  is still genuinely open. See `CLAUDE.md` → "Next up" for what already exists to build on.
