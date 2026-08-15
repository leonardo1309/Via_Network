# Demo de extremo a extremo: tap simulado → cobro on-chain → MiniApp

Recorrido completo del flujo **sin lector NFC, sin módulo GPS y sin ESP32**: el "bus" recorre las 4
zonas simuladas, disparás el tap-in en Chía y el tap-out en Tabio, y el pasaje aparece en VIA Pay
dentro de MiniPay.

> **Terminal:** los comandos `forge`/`cast`/`bash` van en una terminal **WSL**, no en PowerShell.
> En VS Code: `Ctrl+Shift+ñ` → flechita del `+` → **Ubuntu (WSL)**.
> Los comandos del simulador y del frontend van en **PowerShell**.

---

## Estado verificado

Casi todo ya está en su lugar en Celo Sepolia:

| Cosa | Estado |
|---|---|
| `VIA_Operator` desplegado | ✅ `0x26a2415c371671069AA30a00B292c5432B0885eb` |
| Admin del contrato | ✅ `0x9875f61e3f3bd6f66720b381b245b5d86668886e` (13.25 CELO) |
| Validador ESP32 tiene `VALIDATOR_ROLE` | ✅ `0x10cBc81e…` (0.473 CELO) |
| Pasajero: saldo COPm | ✅ 4.500 |
| Pasajero: USDm para la red fee | ✅ 0.497 |
| Pasajero: allowance al operador | ✅ 13.500 COPm |
| `frontend/.env.local` | ✅ apunta al operador correcto, con `DEPLOY_BLOCK` |
| `zoneId 1` (fracción) = 1500 | ✅ ya correcto |
| **`zoneId` 2, 3 y 4** | ❌ **lo único que falta** |

El contrato se desplegó antes de que el constructor tuviera las 4 tarifas, y cambiar el constructor
no actualiza una instancia existente. Hoy tiene `zonePrice(2) = 5200` y las tarifas 3 y 4 en cero,
así que un tramo Chía→Tabio revertiría con `VIA_Operator__ZonaNoConfigurada`.

**Se arregla con 3 `setZonePrice()`, sin redesplegar.** Conviene mucho no redesplegar: mantenés la
dirección, el allowance que el pasajero ya dio, y la configuración del frontend.

---

## Paso 0 — Identificar el keystore del admin (WSL)

`setZonePrice()` es `onlyRole(DEFAULT_ADMIN_ROLE)`, así que hace falta la llave de
`0x9875f61e3f3bd6f66720b381b245b5d86668886e`. Los keystores de Foundry no guardan la dirección en
claro, así que la única forma de saber cuál es, es abrirlos:

```bash
cast wallet address --account via-admin
```

Si no es ese, probá el resto (Ctrl+C para saltar los que no recuerdes):

```bash
for k in default defaultKey testAccount testAccountKey updraft via-deployer; do echo -n "$k -> "; cast wallet address --account "$k" 2>/dev/null || echo "(contraseña incorrecta o cancelada)"; done
```

Buscás el que imprima `0x9875f61e3f3bd6f66720b381b245b5d86668886e`.

---

## Paso 1 — Alinear las tarifas (WSL)

Un comando. Te muestra las tarifas actuales, pide confirmación, y **solo manda transacción para las
que no coincidan** (la 1 ya está bien, así que son 3):

```bash
cd "/mnt/c/Users/ASUS/Documents/VIA Network" && bash scripts/align-tariffs.sh --account <KEYSTORE-ADMIN> --grant-validator 0x9875f61e3f3bd6f66720b381b245b5d86668886e
```

Te va a pedir la contraseña una vez por transacción.

El `--grant-validator` le da `VALIDATOR_ROLE` a la propia cuenta admin, para que puedas cobrar
pasajes con `cast send` desde ese mismo keystore. Es opcional: si preferís firmar el cobro con la
llave del ESP32 (que **ya tiene el rol**), omitilo e importá esa llave a un keystore:

```bash
cast wallet import via-validator --interactive
```

(la llave está en `firmware/src/config.h`, constante `PRIVATE_KEY` del bloque `APP_PROFILE_TESTNET`)

Al final el script verifica las 4 tarifas y el rol, y te dice si quedó algo mal.

---

## Paso 2 — Levantar la MiniApp (PowerShell)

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

Abrí la URL HTTPS **dentro de MiniPay**: Settings → About → tocar "Version" 7 veces → Developer
Settings → Load Test Page.

Deberías ver el saldo (4.500 COPm) y los pasajes restantes. **No hace falta volver a recargar**: el
allowance de 13.500 COPm sigue vigente porque el contrato no cambió de dirección.

---

## Paso 3 — Simular el recorrido y el tap (PowerShell)

```powershell
cd "C:\Users\ASUS\Documents\VIA Network\firmware\sim"
.\build_sim.ps1 -- --operator 0x26a2415c371671069AA30a00B292c5432B0885eb --account <KEYSTORE-ADMIN>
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

En el tap-out imprime el cobro y el comando exacto para ejecutarlo:

```
  TAP-OUT  tarjeta 04:A2:B3:C1  en ZONA 4 (Tabio)
           tramo  Chia -> Tabio  (2 bandas)
           TARIFA $4000 COP   (tarifa on-chain zoneId=3)

           --- Para cobrarlo de verdad, pega esto en la terminal (WSL): ---
           cast send 0x26a2415c371671069AA30a00B292c5432B0885eb \
             "collectFare(address,uint256,uint256)" \
             0x0c3eF153D16a760e1C6a9A2c1223b0058e3332D7 101 3 \
             --rpc-url celo_sepolia --account <KEYSTORE-ADMIN>
```

> Para ver los rechazos: hacé `t1` cuando el bus está **en tránsito** (entre zonas) y sale
> `RECHAZADO … sin zona GPS`. Es correcto: sin zona no hay origen ni destino.

---

## Paso 4 — Ejecutar el cobro y verlo en la MiniApp (WSL)

Pegá el comando que imprimió el simulador. Después:

- **En la MiniApp**: en ~3 segundos (hace polling) aparece el pasaje en el historial —
  `Bus 101 · Zona 3`, monto `4.000`. El saldo baja de 4.500 a 500 COPm.
- **En el explorador**: buscá el hash en
  [celo-sepolia.blockscout.com](https://celo-sepolia.blockscout.com) y vas a ver el evento
  `FarePaid` más el `Transfer` de COPm del pasajero a la tesorería.

---

## Cosas que te van a morder (verificadas, no hipotéticas)

**Saldo para un solo viaje.** El pasajero tiene 4.500 COPm y el viaje Chía→Tabio cuesta 4.000.
Alcanza para **una sola** corrida. Para repetir hace falta más COPm — swap en
[v2-app.mento.org](https://v2-app.mento.org) (la v3 casi no tiene liquidez en testnet).

**El contador de "pasajes restantes" es optimista.** El frontend calcula
`allowance / getZonePrice(1)`, o sea usa siempre la tarifa más barata (1.500). Después de un viaje de
4.000 el contador baja más de lo esperado. No rompe nada — el cobro y el historial muestran el monto
correcto — pero el número de "pasajes" no es exacto con tarifas distintas. Es un cambio chico en
`frontend/app/page.tsx` si querés que lo arregle.

**La tesorería es la cuenta #2 de Anvil** (`0x3C44CdDd…`, llave privada pública). En testnet da
igual, pero antes de mainnet hay que poner la wallet real con `setTreasury()` y arreglar
`TREASURY_ADDRESS` en `.env` (además está duplicado en ese archivo, dos líneas con el mismo valor).

**No corras el ESP32 y `cast send` al mismo tiempo** si ambos usan la misma llave: las dos
transacciones piden el mismo nonce y una queda huérfana.

**El simulador no firma transacciones.** No tiene con qué — la firma la hace Web3E en el ESP32. Por
eso imprime el `cast send` en vez de enviarlo.

---

## Variante: con el ESP32 a mano (sin lector NFC ni GPS)

Si tenés la placa, el env `esp32dev-sim` corre la misma simulación **dentro** del ESP32 y el
dispositivo firma y envía la transacción solo — sin `cast send` manual. Su `CONTRACT_ADDRESS` ya
apunta al operador correcto y su cuenta ya tiene `VALIDATOR_ROLE`:

```powershell
cd "C:\Users\ASUS\Documents\VIA Network\firmware"
pio run -e esp32dev-sim -t upload
pio device monitor
```

En el monitor serial, los mismos comandos: `n` para avanzar, `t1` para tap, `s` para estado.

---

## Anexo: redesplegar desde cero

No hace falta para esta demo, pero si alguna vez perdés el acceso al admin (o querés el contrato con
las tarifas ya en el constructor), `scripts/redeploy-sepolia.sh` despliega, asigna `VALIDATOR_ROLE`
y deja el frontend y el firmware apuntando al contrato nuevo:

```bash
bash scripts/redeploy-sepolia.sh --account <keystore> --sender <0x...>
```

Ojo con lo que cuesta: el pasajero **pierde el allowance** (era para la dirección vieja) y hay que
rehacer `npm run build` del frontend, porque las `NEXT_PUBLIC_*` se hornean en el build.
