# Demo de extremo a extremo: tap simulado → cobro on-chain → MiniApp

Recorrido completo del flujo **sin lector NFC, sin módulo GPS y sin ESP32**: el "bus" recorre las 4
zonas simuladas, disparás el tap-in en Chía y el tap-out en Tabio, y el pasaje aparece en VIA Pay
dentro de MiniPay.

> **Terminal:** los comandos `forge`/`cast`/`bash` van en una terminal **WSL**, no en PowerShell.
> En VS Code: `Ctrl+Shift+ñ` → flechita del `+` → **Ubuntu (WSL)**.
> Los comandos del simulador y del frontend van en **PowerShell**.

---

## Hay que redesplegar

El recibo del pasajero ahora lleva **trayecto y duración**, y eso cambió la forma del contrato:

```solidity
event FarePaid(user, amount, busId, zoneId, originZone, destinationZone, durationSeconds, timestamp);
function collectFare(user, busId, zoneId, originZone, destinationZone, durationSeconds);
```

El contrato que estaba vivo (`0x26a2415c…`) tiene la firma vieja de 3 argumentos y emite el evento
sin trayecto. Un contrato desplegado es inmutable: no se le pueden agregar campos a un evento ni
parámetros a una función. **Así que hay que desplegar uno nuevo.**

Lo bueno: el constructor ya trae las 4 tarifas, así que el despliegue nuevo **no necesita ningún
`setZonePrice`**.

Lo que cuesta: el pasajero pierde el allowance (era para la dirección vieja) y hay que rehacer el
build del frontend. Ambas cosas están en los pasos de abajo.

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

El admin ya lo tenés en `via-admin`. Falta tener la del validador a mano para firmar los cobros; el
script del paso 1 le va a otorgar `VALIDATOR_ROLE` en el contrato nuevo. Tiene 0.47 CELO para su
propio gas:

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

## Paso 1 — Redesplegar (WSL)

Un comando. Te muestra qué va a hacer, pide confirmación, y después despliega, otorga el rol y deja
el frontend y el firmware apuntando al contrato nuevo:

```bash
cd "/mnt/c/Users/ASUS/Documents/VIA Network" && bash scripts/redeploy-sepolia.sh --account via-admin --sender 0x9875f61e3f3bd6f66720b381b245b5d86668886e --validator 0x10cBc81e290C803Db2d96A3b6230147B38c2493F
```

El script hace:

1. `forge script script/Deploy.s.sol --broadcast --verify` (las 4 tarifas vienen en el constructor)
2. `grantRole(VALIDATOR_ROLE, 0x10cBc81e…)` — al **validador**, no al admin — y verifica que quedó
3. reescribe `NEXT_PUBLIC_OPERATOR_ADDRESS` y `NEXT_PUBLIC_DEPLOY_BLOCK` en `frontend/.env.local`
4. reescribe el `CONTRACT_ADDRESS` del **perfil testnet** en `firmware/src/config.h`
   (el del perfil Anvil no lo toca)

Anotá la dirección nueva que imprime al final.

> Si la verificación en Blockscout falla (a veces el explorador tarda), agregá `--no-verify`. El
> contrato queda desplegado igual, solo sin código fuente publicado.

> `scripts/align-tariffs.sh` sigue existiendo para alinear las tarifas de un contrato **ya**
> desplegado, pero acá no hace falta: el constructor las trae.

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

**Tocá "recargar"** (por ejemplo `+$20.000`). El allowance viejo apuntaba al contrato anterior y no
sirve para el nuevo; sin esto el cobro revierte por allowance insuficiente.

La recarga se expresa en pesos, no en número de pasajes: con tarifas de $1.500 a $5.000 según el
tramo, un contador de "pasajes" dependería de cuál viaje hagas. Arriba ves **Disponible para
viajar**, que es el menor entre lo que aprobaste y lo que realmente tenés.

---

## Paso 3 — Simular el recorrido y el tap (PowerShell)

En una **tercera** terminal PowerShell (las otras dos siguen ocupadas con `start` y el túnel):

```powershell
cd "C:\Users\ASUS\Documents\VIA Network\firmware\sim"
```

```powershell
.\build_sim.ps1 -- --operator <NUEVA> --account via-validator
```

> **El `--` suelto antes de `--operator` es obligatorio.** Sin él PowerShell no reenvía los
> argumentos al simulador y arranca con los valores por defecto —apuntando al contrato equivocado—
> sin dar ningún aviso.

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
           tramo  Chia -> Tabio  (2 bandas)  ·  18 min
           TARIFA $4000 COP   (tarifa on-chain zoneId=3)

           --- Para cobrarlo de verdad, pega esto en la terminal (WSL): ---
           cast send <NUEVA> \
             "collectFare(address,uint256,uint256,uint256,uint256,uint256)" \
             0x0c3eF153D16a760e1C6a9A2c1223b0058e3332D7 101 3 2 4 1080 \
             --rpc-url celo_sepolia --account via-validator
```

Los tres últimos argumentos son el recibo: zona de origen (2 = Chía), destino (4 = Tabio) y
duración en segundos. Son los que permiten que la MiniApp muestre el trayecto en vez de solo la
tarifa.

Lo firma **`via-validator`**, no el admin: `collectFare` es `onlyRole(VALIDATOR_ROLE)`.

> **No existe el estado "en tránsito"**: la zona se asigna por cercanía, así que en cualquier punto
> de la ruta se puede cobrar. Un pasajero que sube entre Chía y Cajicá paga la tarifa de la zona que
> tenga más cerca. El único rechazo por posición es si el GPS no tiene fix o reporta algo fuera del
> corredor (>15 km), que sería un fix corrupto.

---

## Paso 4 — Ejecutar el cobro y verlo en la MiniApp (WSL)

Pegá el comando que imprimió el simulador. Después:

- **En la MiniApp**: en ~3 segundos (hace polling) aparece el pasaje en el historial, agrupado bajo
  "Hoy":

  ```
  Chia → Tabio                      -$4.000
  08:24 a. m. · 18 min · 2 bandas · Bus 101
  ```
- **En el explorador**: buscá el hash en
  [celo-sepolia.blockscout.com](https://celo-sepolia.blockscout.com) y vas a ver el evento
  `FarePaid` más el `Transfer` de COPm del pasajero a la tesorería.

---

## Cosas que te van a morder (verificadas, no hipotéticas)

**El allowance limita antes que el saldo.** El cobro se topa con el menor de los dos. La MiniApp
muestra "Disponible para viajar" con ese mínimo justamente para que no sorprenda, pero si ves saldo
de sobra y aun así el cobro revierte, casi siempre es el allowance: recargá otra vez.

Para más COPm de testnet, swap en [v2-app.mento.org](https://v2-app.mento.org) (la v3 casi no tiene
liquidez en testnet).

**El historial arranca 500.000 bloques atrás, no desde el deploy.** Forno rechaza consultas de
`eth_getLogs` con rangos grandes, así que la app barre en ventanas de 100.000 bloques y se limita a
unos 4 días de historia (`FARES_LOOKBACK_BLOCKS` en `lib/config.ts`). Viajes más viejos no aparecen.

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
