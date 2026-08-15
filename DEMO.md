# Demo de extremo a extremo: tap simulado → cobro on-chain → MiniApp

Recorrido completo del flujo **sin lector NFC, sin módulo GPS y sin ESP32**: el "bus" recorre las 4
zonas simuladas, disparás el tap-in en Chía y el tap-out en Tabio, y el pasaje aparece en VIA Pay
dentro de MiniPay.

> **Terminal:** los comandos `forge`/`cast`/`bash` van en una terminal **WSL**, no en PowerShell.
> En VS Code: `Ctrl+Shift+ñ` → flechita del `+` → **Ubuntu (WSL)**.
> Los comandos del simulador y del frontend van en **PowerShell**.

---

## Situación: hay que redesplegar

El `VIA_Operator` que estaba vivo en Celo Sepolia (`0x26a2415c…`) quedó con las tarifas viejas
(`zonePrice(2) = 5200`, y las tarifas 3 y 4 en cero), así que un tramo Chía→Tabio revertiría con
`VIA_Operator__ZonaNoConfigurada`.

Arreglarlo sin redesplegar requiere `setZonePrice()`, que es `onlyRole(DEFAULT_ADMIN_ROLE)`, y el
único admin es `0x9875f61e…` — la cuenta del keystore `via-deployer`, cuya contraseña se perdió. Una
llave cifrada sin su contraseña no se recupera, así que ese contrato queda congelado como está.

**No importa: el constructor ya trae las 4 tarifas correctas**, así que un deploy nuevo no necesita
ningún `setZonePrice`.

### Con qué cuenta se firma

La llave del **validador ESP32** está en texto plano en `firmware/src/config.h` y su dirección
`0x10cBc81e290C803Db2d96A3b6230147B38c2493F` tiene **0.473 CELO** — suficiente para el deploy
(estimado ~0.25 CELO) más las transacciones de la demo.

> Esa cuenta va a quedar como **admin y validador a la vez**. Para una demo en testnet está bien;
> en producción esos dos roles van separados, y una llave en texto plano no despliega nada.

---

## Paso 0 — Guardar la llave en un keystore nuevo (WSL)

Para no dejar la llave privada en el historial del shell, importala una vez a un keystore con una
contraseña **que anotes en algún lado**:

```bash
cast wallet import via-admin --interactive
```

Te va a pedir la llave privada — copiala de `firmware/src/config.h`, la constante `PRIVATE_KEY` del
bloque `#if defined(APP_PROFILE_TESTNET)` — y después una contraseña nueva.

Verificá que quedó bien (te tiene que imprimir `0x10cBc81e…`):

```bash
cast wallet address --account via-admin
```

---

## Paso 1 — Redesplegar (WSL)

Un solo comando. Te muestra qué va a hacer, pide confirmación, y después despliega, asigna el rol y
deja el frontend y el firmware apuntando al contrato nuevo:

```bash
cd "/mnt/c/Users/ASUS/Documents/VIA Network" && bash scripts/redeploy-sepolia.sh --account via-admin --sender 0x10cBc81e290C803Db2d96A3b6230147B38c2493F
```

El script hace:

1. `forge script script/Deploy.s.sol --broadcast --verify` (las 4 tarifas vienen en el constructor)
2. `grantRole(VALIDATOR_ROLE, 0x10cBc81e…)` y verifica que quedó
3. reescribe `NEXT_PUBLIC_OPERATOR_ADDRESS` y `NEXT_PUBLIC_DEPLOY_BLOCK` en `frontend/.env.local`
4. reescribe el `CONTRACT_ADDRESS` del **perfil testnet** en `firmware/src/config.h`
   (el del perfil Anvil no lo toca)

Al final te imprime la dirección nueva y el link a Blockscout. Anotá esa dirección.

> Si la verificación en Blockscout falla (a veces el explorador tarda), agregá `--no-verify`. El
> contrato queda desplegado igual, solo sin código fuente publicado.

Comprobá las tarifas, reemplazando `<NUEVA>`:

```bash
for z in 1 2 3 4; do echo -n "zona $z: "; cast call <NUEVA> "getZonePrice(uint256)(uint256)" $z --rpc-url celo_sepolia; done
```

Esperado: `1500…`, `3000…`, `4000…`, `5000…` (con 18 ceros cada uno).

---

## Paso 2 — Levantar la MiniApp y volver a aprobar (PowerShell)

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

**Tocá "recargar" (+5 pasajes).** El allowance viejo apuntaba al contrato anterior y no sirve; sin
esto el cobro va a revertir por allowance insuficiente.

> El pasajero tiene **4.500 COPm**, y el viaje Chía→Tabio cuesta **4.000**. Alcanza para **una sola**
> corrida. Para repetir la demo hace falta más COPm — swap en [v2-app.mento.org](https://v2-app.mento.org)
> (la v3 casi no tiene liquidez en testnet).

---

## Paso 3 — Simular el recorrido y el tap (PowerShell)

```powershell
cd "C:\Users\ASUS\Documents\VIA Network\firmware\sim"
.\build_sim.ps1 -- --operator <NUEVA> --account via-admin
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
           cast send <NUEVA> \
             "collectFare(address,uint256,uint256)" \
             0x0c3eF153D16a760e1C6a9A2c1223b0058e3332D7 101 3 \
             --rpc-url celo_sepolia --account via-admin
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

**Saldo para un solo viaje.** 4.500 COPm, viaje de 4.000. Ver el aviso del Paso 2.

**El contador de "pasajes restantes" es optimista.** El frontend calcula
`allowance / getZonePrice(1)`, o sea usa siempre la tarifa más barata (1.500). Después de un viaje de
4.000 el contador baja más de lo esperado. No rompe nada — el cobro y el historial muestran el monto
correcto — pero el número de "pasajes" no es exacto con tarifas distintas. Es un cambio chico en
`frontend/app/page.tsx` si querés que lo arregle.

**La tesorería es la cuenta #2 de Anvil** (`0x3C44CdDd…`, llave privada pública). En testnet da
igual, pero antes de mainnet hay que poner la wallet real con `setTreasury()` y arreglar
`TREASURY_ADDRESS` en `.env` (además está duplicado en ese archivo, dos líneas con el mismo valor).

**No corras el ESP32 y `cast send` al mismo tiempo.** Si usás la misma llave desde los dos lados, las
dos transacciones piden el mismo nonce y una queda huérfana.

**El simulador no firma transacciones.** No tiene con qué — la firma la hace Web3E en el ESP32. Por
eso imprime el `cast send` en vez de enviarlo.

---

## Variante: con el ESP32 a mano (sin lector NFC ni GPS)

Si tenés la placa, el env `esp32dev-sim` corre la misma simulación **dentro** del ESP32 y el
dispositivo firma y envía la transacción solo — sin `cast send` manual. El script del Paso 1 ya dejó
`CONTRACT_ADDRESS` apuntando al contrato nuevo:

```powershell
cd "C:\Users\ASUS\Documents\VIA Network\firmware"
pio run -e esp32dev-sim -t upload
pio device monitor
```

En el monitor serial, los mismos comandos: `n` para avanzar, `t1` para tap, `s` para estado.
