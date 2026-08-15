#!/usr/bin/env bash
#
# Alinea las tarifas de un VIA_Operator YA DESPLEGADO con la tabla del firmware
# (firmware/lib/via_core/via_fare.cpp), sin redesplegar.
#
# El constructor de VIA_Operator ya define las 4 tarifas correctas, pero un contrato desplegado
# antes de ese cambio conserva las viejas — cambiar el constructor no actualiza una instancia
# existente. Esto lo arregla con setZonePrice(), que es onlyRole(DEFAULT_ADMIN_ROLE).
#
# Uso, desde una terminal WSL:
#   bash scripts/align-tariffs.sh --account <keystore-admin>
#
# Opcionalmente, dale VALIDATOR_ROLE a una cuenta para poder cobrar con `cast send`:
#   bash scripts/align-tariffs.sh --account <keystore-admin> --grant-validator 0x...
#
# El script NO conoce ni pide tu llave privada: firma cast con tu keystore, que te pide la
# contrasena en cada transaccion.
set -euo pipefail

ACCOUNT=""
OPERATOR="0x26a2415c371671069AA30a00B292c5432B0885eb"
GRANT_VALIDATOR=""

while [[ $# -gt 0 ]]; do
  case "$1" in
    --account)          ACCOUNT="$2";         shift 2 ;;
    --operator)         OPERATOR="$2";        shift 2 ;;
    --grant-validator)  GRANT_VALIDATOR="$2"; shift 2 ;;
    -h|--help)
      sed -n '2,18p' "$0" | sed 's/^# \?//'
      exit 0 ;;
    *) echo "Argumento no reconocido: $1"; exit 2 ;;
  esac
done

if [[ -z "$ACCOUNT" ]]; then
  echo "Falta --account. Uso:"
  echo "  bash scripts/align-tariffs.sh --account <keystore-admin> [--grant-validator 0x...]"
  exit 2
fi

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

CAST="$(command -v cast || echo "$HOME/.foundry/bin/cast")"
ADMIN_ROLE="0x0000000000000000000000000000000000000000000000000000000000000000"
VALIDATOR_ROLE="0x21702c8af46127c7fa207f89d0b0a8441bb32959a0ac7df790e9ab1a25c98926"

# Tarifas objetivo, en pesos. Deben coincidir con TARIFF_COP de via_fare.cpp y con el constructor.
declare -A TARIFFS=( [1]=1500 [2]=3000 [3]=4000 [4]=5000 )

# ---------------------------------------------------------------------------
# 1. Comprobaciones previas
# ---------------------------------------------------------------------------
echo ">>> Resolviendo la direccion del keystore '$ACCOUNT'..."
SIGNER="$("$CAST" wallet address --account "$ACCOUNT")"
echo "    firmante: $SIGNER"

IS_ADMIN="$("$CAST" call "$OPERATOR" "hasRole(bytes32,address)(bool)" "$ADMIN_ROLE" "$SIGNER" --rpc-url celo_sepolia)"
if [[ "$IS_ADMIN" != "true" ]]; then
  echo ""
  echo "ERROR: $SIGNER no tiene DEFAULT_ADMIN_ROLE en $OPERATOR."
  echo "       setZonePrice() solo lo puede llamar el admin. Proba con otro keystore."
  exit 1
fi
echo "    tiene DEFAULT_ADMIN_ROLE: si"

echo ""
echo ">>> Tarifas actuales:"
for z in 1 2 3 4; do
  cur="$("$CAST" call "$OPERATOR" "getZonePrice(uint256)(uint256)" "$z" --rpc-url celo_sepolia | awk '{print $1}')"
  printf "    zoneId %s = %s\n" "$z" "$cur"
done

echo ""
echo "    Se van a fijar en: 1=1500  2=3000  3=4000  4=5000  (x1e18)"
echo "    Solo se envia transaccion para las que ya no coincidan."
read -r -p "Continuar? [s/N] " answer
if [[ "${answer,,}" != "s" ]]; then echo "Cancelado."; exit 0; fi

# ---------------------------------------------------------------------------
# 2. setZonePrice para las que hagan falta
# ---------------------------------------------------------------------------
for z in 1 2 3 4; do
  want="$("$CAST" to-wei "${TARIFFS[$z]}")"
  cur="$("$CAST" call "$OPERATOR" "getZonePrice(uint256)(uint256)" "$z" --rpc-url celo_sepolia | awk '{print $1}')"

  if [[ "$cur" == "$want" ]]; then
    echo ">>> zoneId $z ya vale ${TARIFFS[$z]} — se omite."
    continue
  fi

  echo ">>> zoneId $z: $cur -> $want  (te va a pedir la contrasena)"
  "$CAST" send "$OPERATOR" "setZonePrice(uint256,uint256)" "$z" "$want" \
    --rpc-url celo_sepolia --account "$ACCOUNT" >/dev/null
done

# ---------------------------------------------------------------------------
# 3. VALIDATOR_ROLE opcional
# ---------------------------------------------------------------------------
if [[ -n "$GRANT_VALIDATOR" ]]; then
  already="$("$CAST" call "$OPERATOR" "hasRole(bytes32,address)(bool)" "$VALIDATOR_ROLE" "$GRANT_VALIDATOR" --rpc-url celo_sepolia)"
  if [[ "$already" == "true" ]]; then
    echo ">>> $GRANT_VALIDATOR ya tenia VALIDATOR_ROLE — se omite."
  else
    echo ">>> Otorgando VALIDATOR_ROLE a $GRANT_VALIDATOR..."
    "$CAST" send "$OPERATOR" "grantRole(bytes32,address)" "$VALIDATOR_ROLE" "$GRANT_VALIDATOR" \
      --rpc-url celo_sepolia --account "$ACCOUNT" >/dev/null
  fi
fi

# ---------------------------------------------------------------------------
# 4. Verificacion final
# ---------------------------------------------------------------------------
echo ""
echo "================================================================"
echo "  ESTADO FINAL DE $OPERATOR"
echo "================================================================"
ok=1
for z in 1 2 3 4; do
  want="$("$CAST" to-wei "${TARIFFS[$z]}")"
  cur="$("$CAST" call "$OPERATOR" "getZonePrice(uint256)(uint256)" "$z" --rpc-url celo_sepolia | awk '{print $1}')"
  if [[ "$cur" == "$want" ]]; then
    printf "  zoneId %s = %-24s OK\n" "$z" "${TARIFFS[$z]}"
  else
    printf "  zoneId %s = %-24s MAL (esperaba %s, hay %s)\n" "$z" "${TARIFFS[$z]}" "$want" "$cur"
    ok=0
  fi
done

if [[ -n "$GRANT_VALIDATOR" ]]; then
  has="$("$CAST" call "$OPERATOR" "hasRole(bytes32,address)(bool)" "$VALIDATOR_ROLE" "$GRANT_VALIDATOR" --rpc-url celo_sepolia)"
  echo "  VALIDATOR_ROLE($GRANT_VALIDATOR) = $has"
  [[ "$has" == "true" ]] || ok=0
fi

echo "================================================================"
if [[ $ok -eq 1 ]]; then
  echo "  Todo alineado. No hace falta tocar el frontend ni config.h:"
  echo "  la direccion del contrato no cambio."
else
  echo "  Quedaron diferencias — revisa las transacciones."
  exit 1
fi
