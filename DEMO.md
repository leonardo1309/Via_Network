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
| Admin del contrato | ✅ `0x9875f61e…` — keystore `via-admin` (13.25 CELO) |
| Validador tiene `VALIDATOR_ROLE` | ✅ `0x10cBc81e…` (0.473 CELO) |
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

## Las dos cuentas: admin y validador, separadas

Los dos roles se mantienen en cuentas distintas, que es como está pensado el contrato:

| Rol | Cuenta | Keystore | Para qué |
|---|---|---|---|
| **Admin** (`DEFAULT_ADMIN_ROLE`) | `0x9875f61e…` | `via-admin` | `setZonePrice`, `setTreasury`, `deactivateBus` |
| **Validador** (`VALIDATOR_ROLE`) | `0x10cBc81e…` | `via-validator` (crear) | `collectFare` — cobrar pasajes |

No es burocracia: el validador es una llave que vive **dentro de un bus**, físicamente accesible y
en texto plano en `config.h`. Si esa llave se compromete, el admin la revoca con `deactivateBus()`
y nada más se ve afectado. Si admin y validador fueran la misma cuenta, robar el dispositivo daría
control total del contrato.

---

## Paso 0 — Importar la llave del validador (WSL)

El admin ya lo tenés en `via-admin`. Falta tener la del validador a mano para firmar los cobros —
esa cuenta **ya tiene `VALIDATOR_ROLE`** y 0.473 CELO para su propio gas, así que no hay que
otorgar ningún rol:

```bash
cast wallet import via-validator --interactive
```

Te pide la llave privada: copiala de `firmware/src/config.h`, la constante `PRIVATE_KEY` del bloque
`#if defined(APP_PROFILE_TESTNET)`. Después una contraseña nueva.

Comprobá que quedó bien — te tiene que imprimir `0x10cBc81e290C803Db2d96A3b6230147B38c2493F`:

```bash
cast wallet address --account via-validator
```

---

## Paso 1 — Alinear las tarifas, como admin (WSL)

Un comando. Te muestra las tarifas actuales, pide confirmación, y **solo manda transacción para las
que no coincidan** (la 1 ya está bien, así que son 3):

```bash
cd "/mnt/c/Users/ASUS/Documents/VIA Network" && bash scripts/align-tariffs.sh --account via-admin
```

Te va a pedir la contraseña una vez por transacción. Al final verifica las 4 tarifas y te dice si
quedó algo mal.

> Sin `--grant-validator`: no queremos darle `VALIDATOR_ROLE` al admin. El cobro lo va a firmar
> `via-validator`, que ya tiene el rol.

---

## Paso 2 — Levantar la MiniApp (PowerShell)

**Build de producción, nunca `npm run dev`** — el dev server de Next rompe el re-render de React
dentro del WebView de MiniPay (la UI se congela en el primer estado).

Desde la raíz del repo. El `--prefix frontend` es importante: el `package.json` está en `frontend/`,
no en la raíz (este repo tiene cuatro subproyectos sin build system compartido), y sin eso npm falla
con `ENOENT: no such file or directory, open '...\VIA Network\package.json'`.

```powershell
npm --prefix frontend run build
```

Cuando termine (~90 s, la mayor parte es TypeScript):

```powershell
npm --prefix frontend run start
```

En otra terminal PowerShell, exponelo por HTTPS (MiniPay no acepta `localhost`).

**cloudflared** — sin cuenta ni token, dos comandos:

```powershell
winget install --id Cloudflare.cloudflared
```

```powershell
cloudflared tunnel --url http://localhost:3000
```

Te imprime una URL `https://…trycloudflare.com`. **Dejá esa terminal abierta**: si la cerrás muere el
túnel. Con quick tunnels la URL cambia en cada arranque, así que no sirve guardarla.

> Justo después de instalarlo vas a ver `'cloudflared' no se reconoce como nombre de un cmdlet` —
> `winget` no refresca el PATH de las terminales ya abiertas. Abrí una terminal nueva, o usá la ruta
> completa: `& "C:\Program Files (x86)\cloudflared\cloudflared.exe" tunnel --url http://localhost:3000`

**ngrok** — alternativa, pero requiere registrarse y configurar un authtoken:

```powershell
choco install ngrok
```

(terminal como administrador; después `ngrok config add-authtoken <TOKEN>` con el token de
`dashboard.ngrok.com`, y recién ahí `ngrok http 3000`)

> `npx ngrok http 3000` **no funciona** si el paquete no descargó su binario: falla con
> `"ngrok.exe" no se reconoce como un comando interno o externo`. Instalalo de verdad, no por npx.
>
> Ojo también con la pantalla de advertencia que ngrok gratis muestra en la primera visita: dentro
> de un WebView no se puede saltar con la cabecera habitual. Cloudflare quick tunnels no la tiene.

> Si `start` falla con `EADDRINUSE`, tenés algo más en el puerto 3000 — normalmente un `npm run dev`
> olvidado. Usá otro puerto con `$env:PORT=3001` antes del `start`, y apuntá el túnel ahí.

Abrí la URL HTTPS **dentro de MiniPay**: Settings → About → tocar "Version" 7 veces → Developer
Settings → Load Test Page.

Deberías ver el saldo (4.500 COPm) y los pasajes restantes. **No hace falta volver a recargar**: el
allowance de 13.500 COPm sigue vigente porque el contrato no cambió de dirección.

---

## Paso 3 — Simular el recorrido y el tap (PowerShell)

```powershell
cd "C:\Users\ASUS\Documents\VIA Network\firmware\sim"
.\build_sim.ps1 -- --operator 0x26a2415c371671069AA30a00B292c5432B0885eb --account via-validator
```

Se abre la consola del validador. La secuencia exacta:

| Escribís | Qué pasa |
|---|---|
| `n` | El bus sale de Portal Norte (sigue asignado a esa zona, es la más cercana) |
| `n` | cruza el punto medio → ya se asigna a Chía |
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
             --rpc-url celo_sepolia --account via-validator
```

Lo firma **`via-validator`**, no el admin: `collectFare` es `onlyRole(VALIDATOR_ROLE)`.

> **No existe el estado "en tránsito"**: la zona se asigna por cercanía, así que en cualquier punto
> de la ruta se puede cobrar. Un pasajero que sube entre Chía y Cajicá paga la tarifa de la zona que
> tenga más cerca. El único rechazo por posición es si el GPS no tiene fix o reporta algo fuera del
> corredor (>15 km), que sería un fix corrupto.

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

**No corras el ESP32 y `cast send` al mismo tiempo.** `via-validator` y el ESP32 son **la misma
cuenta** (`0x10cBc81e…`): la llave que importaste sigue estando también en `config.h`, porque el
firmware la necesita ahí. Si los dos firman a la vez piden el mismo nonce y una transacción queda
huérfana — se manifiesta como "no pasó nada", sin ningún error visible.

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
