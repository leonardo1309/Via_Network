#!/usr/bin/env bash
#
# Redespliega VIA_Operator en Celo Sepolia y deja todo el proyecto apuntando al contrato nuevo.
#
# Automatiza los pasos que es facil olvidar despues de un deploy:
#   1. despliega (las 4 tarifas ya vienen en el constructor, no hace falta setZonePrice)
#   2. le da VALIDATOR_ROLE al firmante, para que pueda cobrar pasajes
#   3. actualiza frontend/.env.local (direccion + bloque de deploy)
#   4. actualiza firmware/src/config.h (CONTRACT_ADDRESS del perfil testnet)
#
# Uso, desde una terminal WSL:
#   bash scripts/redeploy-sepolia.sh --account via-admin --sender 0x10cBc81e290C803Db2d96A3b6230147B38c2493F
#
# El script NO conoce ni pide tu llave privada: la firma la hace forge/cast con tu keystore, que te
# va a pedir la contrasena.
set -euo pipefail

ACCOUNT=""
SENDER=""
VALIDATOR=""
SKIP_VERIFY=0

while [[ $# -gt 0 ]]; do
  case "$1" in
    --account)   ACCOUNT="$2";   shift 2 ;;
    --sender)    SENDER="$2";    shift 2 ;;
    --validator) VALIDATOR="$2"; shift 2 ;;
    --no-verify) SKIP_VERIFY=1; shift ;;
    -h|--help)
      sed -n '2,20p' "$0" | sed 's/^# \?//'
      exit 0 ;;
    *) echo "Argumento no reconocido: $1"; exit 2 ;;
  esac
done

if [[ -z "$ACCOUNT" || -z "$SENDER" ]]; then
  echo "Faltan argumentos. Uso:"
  echo "  bash scripts/redeploy-sepolia.sh --account <keystore> --sender <0x...> [--validator <0x...>]"
  exit 2
fi

# El firmante queda como admin. VALIDATOR_ROLE va a otra cuenta salvo que se pida lo contrario:
# la llave del validador viaja dentro del bus y esta en texto plano en config.h, asi que juntarla
# con la de admin significaria que robar el dispositivo da control total del contrato.
VALIDATOR="${VALIDATOR:-$SENDER}"

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

CHAIN_ID=11142220
BROADCAST_JSON="broadcast/Deploy.s.sol/${CHAIN_ID}/run-latest.json"
ENV_LOCAL="frontend/.env.local"
CONFIG_H="firmware/src/config.h"
VALIDATOR_ROLE="0x21702c8af46127c7fa207f89d0b0a8441bb32959a0ac7df790e9ab1a25c98926"

# Foundry no siempre esta en el PATH de un shell no interactivo.
FORGE="$(command -v forge || echo "$HOME/.foundry/bin/forge")"
CAST="$(command -v cast || echo "$HOME/.foundry/bin/cast")"

if [[ ! -x "$FORGE" || ! -x "$CAST" ]]; then
  echo "ERROR: no encuentro forge/cast. Instala Foundry o ajusta el PATH."
  exit 1
fi

# ---------------------------------------------------------------------------
# 1. Mostrar que se va a hacer y confirmar
# ---------------------------------------------------------------------------
TREASURY="$(grep -E '^TREASURY_ADDRESS=' .env | tail -1 | cut -d= -f2- | tr -d '"'"'"' \r')"
BALANCE_WEI="$("$CAST" balance "$SENDER" --rpc-url celo_sepolia)"
BALANCE_CELO="$("$CAST" from-wei "$BALANCE_WEI")"

cat <<EOF

================================================================
  REDESPLIEGUE DE VIA_Operator EN CELO SEPOLIA
================================================================
  Firmante (sera ADMIN)  : $SENDER
  Keystore               : $ACCOUNT
  Saldo del firmante     : $BALANCE_CELO CELO
  Validador (cobrara)    : $VALIDATOR
  Tesoreria (del .env)   : $TREASURY

  Tarifas que quedan grabadas en el constructor:
    zoneId 1 = 1500  (fraccion)
    zoneId 2 = 3000  (1 banda)
    zoneId 3 = 4000  (2 bandas — Chia -> Tabio)
    zoneId 4 = 5000  (3 bandas)

  Esto va a:
    - desplegar un contrato NUEVO (el viejo queda inservible pero intacto)
    - darle VALIDATOR_ROLE a $VALIDATOR
    - reescribir $ENV_LOCAL y el CONTRACT_ADDRESS de testnet en $CONFIG_H
================================================================

EOF

if [[ "${VALIDATOR,,}" == "${SENDER,,}" ]]; then
  echo "  AVISO: admin y validador son la misma cuenta. Para separarlos, pasa"
  echo "         --validator <direccion del validador>."
  echo ""
fi

if [[ "$TREASURY" == "0x3C44CdDdB6a900fa2b585dd299e03d12FA4293BC" ]]; then
  echo "  AVISO: la tesoreria es la cuenta #2 de Anvil — su llave privada es publica."
  echo "         Sirve para testnet, pero cambia TREASURY_ADDRESS en .env antes de mainnet."
  echo ""
fi

read -r -p "Continuar? [s/N] " answer
if [[ "${answer,,}" != "s" ]]; then
  echo "Cancelado."
  exit 0
fi

# ---------------------------------------------------------------------------
# 2. Desplegar
# ---------------------------------------------------------------------------
echo ""
echo ">>> Desplegando..."
VERIFY_FLAG="--verify"
[[ $SKIP_VERIFY -eq 1 ]] && VERIFY_FLAG=""

"$FORGE" script script/Deploy.s.sol \
  --rpc-url celo_sepolia \
  --account "$ACCOUNT" --sender "$SENDER" \
  --broadcast $VERIFY_FLAG

# ---------------------------------------------------------------------------
# 3. Sacar direccion y bloque del artefacto de broadcast
# ---------------------------------------------------------------------------
if [[ ! -f "$BROADCAST_JSON" ]]; then
  echo "ERROR: no se encontro $BROADCAST_JSON — el deploy no llego a registrarse."
  exit 1
fi

read -r NEW_ADDR DEPLOY_BLOCK <<<"$(python3 -c "
import json
d = json.load(open('$BROADCAST_JSON'))
addr = next(t['contractAddress'] for t in d['transactions'] if t.get('contractAddress'))
block = int(d['receipts'][0]['blockNumber'], 16)
print(addr, block)
")"

NEW_ADDR="$("$CAST" to-check-sum-address "$NEW_ADDR")"

echo ""
echo ">>> Contrato nuevo: $NEW_ADDR  (bloque $DEPLOY_BLOCK)"

# ---------------------------------------------------------------------------
# 4. VALIDATOR_ROLE para el firmante
# ---------------------------------------------------------------------------
echo ""
echo ">>> Otorgando VALIDATOR_ROLE a $VALIDATOR..."
"$CAST" send "$NEW_ADDR" "grantRole(bytes32,address)" "$VALIDATOR_ROLE" "$VALIDATOR" \
  --rpc-url celo_sepolia --account "$ACCOUNT" >/dev/null

# Forno esta balanceado entre varios nodos: una lectura inmediatamente despues de una escritura
# puede caer en uno que todavia no tiene el bloque y devolver `false` aunque la transaccion ya se
# haya minado. Se reintenta antes de dar la asignacion por fallida — sin esto el script abortaba
# por un falso negativo y dejaba a medias la actualizacion de configuracion de abajo.
HAS_ROLE="false"
for attempt in 1 2 3 4 5 6; do
  HAS_ROLE="$("$CAST" call "$NEW_ADDR" "hasRole(bytes32,address)(bool)" "$VALIDATOR_ROLE" "$VALIDATOR" --rpc-url celo_sepolia)"
  [[ "$HAS_ROLE" == "true" ]] && break
  echo "    (intento $attempt: el RPC aun reporta false, reintentando en 3 s)"
  sleep 3
done

echo "    hasRole(VALIDATOR_ROLE, validador) = $HAS_ROLE"
if [[ "$HAS_ROLE" != "true" ]]; then
  echo "ERROR: el rol no quedo asignado despues de varios intentos."
  echo "       Comproba a mano antes de repetir el despliegue — el contrato en $NEW_ADDR ya existe:"
  echo "       cast call $NEW_ADDR \"hasRole(bytes32,address)(bool)\" $VALIDATOR_ROLE $VALIDATOR --rpc-url celo_sepolia"
  exit 1
fi

# ---------------------------------------------------------------------------
# 5. Actualizar configuracion del frontend y del firmware
# ---------------------------------------------------------------------------
echo ""
echo ">>> Actualizando $ENV_LOCAL"
python3 - "$ENV_LOCAL" "$NEW_ADDR" "$DEPLOY_BLOCK" <<'PY'
import sys, pathlib
path, addr, block = pathlib.Path(sys.argv[1]), sys.argv[2], sys.argv[3]
lines = path.read_text().splitlines()
out, seen = [], set()
for line in lines:
    if line.startswith("NEXT_PUBLIC_OPERATOR_ADDRESS="):
        out.append(f"NEXT_PUBLIC_OPERATOR_ADDRESS={addr}"); seen.add("addr")
    elif line.startswith("NEXT_PUBLIC_DEPLOY_BLOCK="):
        out.append(f"NEXT_PUBLIC_DEPLOY_BLOCK={block}"); seen.add("block")
    else:
        out.append(line)
if "addr" not in seen:
    out.append(f"NEXT_PUBLIC_OPERATOR_ADDRESS={addr}")
if "block" not in seen:
    out.append(f"NEXT_PUBLIC_DEPLOY_BLOCK={block}")
path.write_text("\n".join(out) + "\n")
print(f"    NEXT_PUBLIC_OPERATOR_ADDRESS={addr}")
print(f"    NEXT_PUBLIC_DEPLOY_BLOCK={block}")
PY

echo ""
echo ">>> Actualizando CONTRACT_ADDRESS (perfil testnet) en $CONFIG_H"
python3 - "$CONFIG_H" "$NEW_ADDR" <<'PY'
import sys, pathlib, re
path, addr = pathlib.Path(sys.argv[1]), sys.argv[2]
text = path.read_text()
# config.h define CONTRACT_ADDRESS dos veces (perfil testnet y perfil Anvil local). Solo se toca
# la PRIMERA, que es la del bloque #if defined(APP_PROFILE_TESTNET).
pattern = re.compile(r'(const char\* CONTRACT_ADDRESS = ")0x[0-9a-fA-F]{40}(";)')
new_text, n = pattern.subn(rf'\g<1>{addr}\g<2>', text, count=1)
if n == 0:
    print("    AVISO: no se encontro CONTRACT_ADDRESS; actualizalo a mano.")
else:
    path.write_text(new_text)
    print(f"    CONTRACT_ADDRESS = {addr}")
PY

# ---------------------------------------------------------------------------
# 6. Resumen
# ---------------------------------------------------------------------------
cat <<EOF

================================================================
  LISTO
================================================================
  Contrato : $NEW_ADDR
  Bloque   : $DEPLOY_BLOCK
  Explorer : https://celo-sepolia.blockscout.com/address/$NEW_ADDR

  FALTA HACER A MANO:

  1. Rehacer el build del frontend (las NEXT_PUBLIC_* se hornean en el build):
       cd frontend && npm run build && npm run start

  2. En MiniPay, volver a tocar "recargar" — el allowance viejo apuntaba al
     contrato anterior y no sirve para este.

  3. Correr el simulador apuntando al contrato nuevo:
       .\build_sim.ps1 -- --operator $NEW_ADDR --account $ACCOUNT
================================================================

EOF
