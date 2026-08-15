# Demo de extremo a extremo: tap simulado → cobro on-chain → MiniApp

Recorrido completo del flujo **sin lector NFC, sin módulo GPS y sin ESP32**: el "bus" recorre las 4
zonas simuladas, disparás el tap-in en Chía y el tap-out en Tabio, y el pasaje aparece en VIA Pay
dentro de MiniPay.

## Antes de empezar: buena noticia, no hay que redesplegar

Verifiqué el estado real de Celo Sepolia y **casi todo ya está en su lugar**:

| Cosa | Estado |
|---|---|
| `VIA_Operator` desplegado | ✅ `0x26a2415c371671069AA30a00B292c5432B0885eb` |
| Keystore `via-deployer` es ADMIN | ✅ (`0x9875f61e…`, 13.25 CELO para gas) |
| Validador ESP32 tiene VALIDATOR_ROLE | ✅ (`0x10cBc81e…`, 0.47 CELO) |
| Pasajero tiene COPm | ✅ 4.500 COPm |
| Pasajero tiene USDm (red fee) | ✅ 0.497 USDm |
| Pasajero ya aprobó al operador | ✅ 13.500 COPm de allowance |
| `frontend/.env.local` apunta al operador correcto | ✅ con `DEPLOY_BLOCK` correcto |
| **Tarifas 2, 3 y 4 on-chain** | ❌ **lo único que falta** |

El contrato desplegado quedó con `zonePrice(2) = 5200` y las tarifas 3 y 4 en cero. Un contrato ya
desplegado no se actualiza cuando cambiás el constructor, así que hay que alinearlo con
`setZonePrice()` — 3 transacciones. No hace falta redesplegar (y conviene no hacerlo: perderías el
allowance que el pasajero ya dio y tendrías que actualizar el frontend).

> **Terminal:** todos los comandos `forge`/`cast` van en una terminal **WSL**, no en PowerShell.
> En VS Code: `Ctrl+Shift+ñ` para abrir terminal → flechita del `+` → **Ubuntu (WSL)**.
> Los comandos del simulador y del frontend van en **PowerShell**.

---

## Paso 1 — Alinear las tarifas on-chain (WSL)

```bash
cd "/mnt/c/Users/ASUS/Documents/VIA Network"
```

Las tres transacciones. Cada una te va a pedir la contraseña del keystore `via-deployer`:

```bash
cast send 0x26a2415c371671069AA30a00B292c5432B0885eb \
  "setZonePrice(uint256,uint256)" 2 $(cast to-wei 3000) \
  --rpc-url celo_sepolia --account via-deployer
```

```bash
cast send 0x26a2415c371671069AA30a00B292c5432B0885eb \
  "setZonePrice(uint256,uint256)" 3 $(cast to-wei 4000) \
  --rpc-url celo_sepolia --account via-deployer
```

```bash
cast send 0x26a2415c371671069AA30a00B292c5432B0885eb \
  "setZonePrice(uint256,uint256)" 4 $(cast to-wei 5000) \
  --rpc-url celo_sepolia --account via-deployer
```

Verificá que quedaron bien:

```bash
for z in 1 2 3 4; do echo -n "zona $z: "; cast call 0x26a2415c371671069AA30a00B292c5432B0885eb "getZonePrice(uint256)(uint256)" $z --rpc-url celo_sepolia; done
```

Esperado: `1500e21`… es decir `1500000000000000000000`, `3000…`, `4000…`, `5000…`

---

## Paso 2 — Darle VALIDATOR_ROLE a tu cuenta de deploy (WSL)

Para poder disparar el cobro con `cast send` desde tu keystore hace falta que esa cuenta sea
validador. Hoy sólo lo es la llave del ESP32.

```bash
cast send 0x26a2415c371671069AA30a00B292c5432B0885eb \
  "grantRole(bytes32,address)" \
  0x21702c8af46127c7fa207f89d0b0a8441bb32959a0ac7df790e9ab1a25c98926 \
  0x9875f61e3f3bd6f66720b381b245b5d86668886e \
  --rpc-url celo_sepolia --account via-deployer
```

> `0x21702c8a…` es `keccak256("VALIDATOR_ROLE")`. Podés recalcularlo con `cast keccak "VALIDATOR_ROLE"`.

Verificá:

```bash
cast call 0x26a2415c371671069AA30a00B292c5432B0885eb \
  "hasRole(bytes32,address)(bool)" \
  0x21702c8af46127c7fa207f89d0b0a8441bb32959a0ac7df790e9ab1a25c98926 \
  0x9875f61e3f3bd6f66720b381b245b5d86668886e \
  --rpc-url celo_sepolia
```

Esperado: `true`

---

## Paso 3 — Levantar la MiniApp (PowerShell)

**Build de producción, nunca `npm run dev`** — el dev server de Next rompe el re-render de React
dentro del WebView de MiniPay (la UI se congela en el primer estado).

```powershell
cd "C:\Users\ASUS\Documents\VIA Network\frontend"
npm run build
npm run start
```

En otra terminal PowerShell:

```powershell
npx ngrok http 3000
```

Copiá la URL HTTPS que te da ngrok y abrila **dentro de MiniPay**:
Settings → About → tocar "Version" 7 veces → Developer Settings → Load Test Page.

Deberías ver tu saldo (4.500 COPm) y los pasajes restantes.

---

## Paso 4 — Simular el recorrido y el tap (PowerShell)

```powershell
cd "C:\Users\ASUS\Documents\VIA Network\firmware\sim"
.\build_sim.ps1 -- --operator 0x26a2415c371671069AA30a00B292c5432B0885eb --account via-deployer
```

Se abre la consola del validador. La secuencia exacta:

| Escribís | Qué pasa |
|---|---|
| `n` | El bus sale de Portal Norte → en tránsito |
| `n` | sigue en tránsito |
| `n` | **llega a Chía (zona 2)** |
| `t1` | **TAP-IN** del pasajero 1 — abre el viaje |
| `n` `n` `n` | pasa por Cajicá (zona 3), el viaje sigue abierto |
| `n` `n` `n` | llega a **Tabio (zona 4)** |
| `t1` | **TAP-OUT** — calcula la tarifa Chía→Tabio |

En el tap-out te imprime el cobro y el comando exacto para ejecutarlo:

```
  TAP-OUT  tarjeta 04:A2:B3:C1  en ZONA 4 (Tabio)
           tramo  Chia -> Tabio  (2 bandas)
           TARIFA $4000 COP   (tarifa on-chain zoneId=3)

           --- Para cobrarlo de verdad, pega esto en la terminal (WSL): ---
           cast send 0x26a2415c371671069AA30a00B292c5432B0885eb \
             "collectFare(address,uint256,uint256)" \
             0x0c3eF153D16a760e1C6a9A2c1223b0058e3332D7 101 3 \
             --rpc-url celo_sepolia --account via-deployer
```

> Si querés probar rechazos: hacé `t1` cuando el bus está **en tránsito** (entre zonas) y vas a ver
> `RECHAZADO … sin zona GPS`. Es el comportamiento correcto: sin zona no hay origen ni destino.

---

## Paso 5 — Ejecutar el cobro y verlo en la MiniApp (WSL)

Pegá el comando que imprimió el simulador. Después:

- **En la MiniApp**: en unos 3 segundos (hace polling) aparece el pasaje en el historial —
  `Bus 101 · Zona 3`, monto `4.000`. El saldo baja de 4.500 a 500 COPm.
- **En el explorador**: buscá el hash de la transacción en
  [celo-sepolia.blockscout.com](https://celo-sepolia.blockscout.com) y vas a ver el evento
  `FarePaid` + el `Transfer` de COPm del pasajero a la tesorería.

---

## Cosas que te van a morder (verificadas, no hipotéticas)

**El pasajero tiene 4.500 COPm y el viaje cuesta 4.000.** Alcanza para **una sola** corrida
Chía→Tabio. Para repetir la demo necesitás más COPm — se consigue haciendo un swap en
[v2-app.mento.org](https://v2-app.mento.org) (la v3 casi no tiene liquidez en testnet).

**El contador de "pasajes restantes" es optimista.** El frontend calcula
`allowance / getZonePrice(1)`, o sea usa siempre la tarifa más barata (1.500). Después de un viaje
de 4.000 vas a ver el contador bajar más de lo que esperabas. No rompe nada — el cobro y el
historial muestran el monto correcto — pero el número de "pasajes" no es exacto cuando hay tarifas
distintas. Es un cambio chico en `frontend/app/page.tsx` si querés que lo arregle.

**La tesorería es una cuenta de prueba de Anvil** (`0x3C44CdDd…`, la cuenta #2, cuya llave privada es
pública). En testnet no importa, pero antes de mainnet hay que poner la wallet real de la empresa con
`setTreasury()` y arreglar el `TREASURY_ADDRESS` del `.env` (además está duplicado en ese archivo).

**El simulador no firma transacciones.** No tiene con qué — la firma la hace Web3E en el ESP32. Por
eso imprime el `cast send` en vez de enviarlo. Si querés que el cobro salga solo, sin copiar y pegar,
usá el ESP32 (abajo).

---

## Variante: con el ESP32 a mano (sin lector NFC ni GPS)

Si tenés la placa, el env `esp32dev-sim` corre la misma simulación **dentro** del ESP32, y el
dispositivo firma y envía la transacción él solo — sin `cast send` manual:

```powershell
cd "C:\Users\ASUS\Documents\VIA Network\firmware"
pio run -e esp32dev-sim -t upload
pio device monitor
```

En el monitor serial, los mismos comandos: `n` para avanzar, `t1` para tap, `s` para estado.
El cobro sale con la llave del validador (`0x10cBc81e…`, que ya tiene VALIDATOR_ROLE y 0.47 CELO),
así que en este caso **no hace falta el Paso 2**.

---

## Variante: redesplegar desde cero

Sólo si querés el contrato con las tarifas ya en el constructor:

```bash
cd "/mnt/c/Users/ASUS/Documents/VIA Network"
forge script script/Deploy.s.sol \
  --rpc-url celo_sepolia \
  --account via-deployer --sender 0x9875f61e3f3bd6f66720b381b245b5d86668886e \
  --broadcast --verify
```

Si lo hacés, acordate de que el pasajero **pierde el allowance** (era para la dirección vieja) y hay
que actualizar `frontend/.env.local`:

- `NEXT_PUBLIC_OPERATOR_ADDRESS` → la nueva dirección
- `NEXT_PUBLIC_DEPLOY_BLOCK` → el bloque del deploy (sale de
  `broadcast/Deploy.s.sol/11142220/run-latest.json`, campo `receipts[0].blockNumber`, en hex)

…y volver a hacer `npm run build` (las `NEXT_PUBLIC_*` se hornean en el build, no se leen en runtime).
