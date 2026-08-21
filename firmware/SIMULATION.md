# Simulación del validador (GPS + tap) y migración a hardware real

Permite probar el flujo completo del validador —el bus recorriendo el corredor, el pasajero haciendo
tap-in y tap-out, y el cálculo de la tarifa del tramo— **sin ESP32, sin lector NFC/RFID y sin módulo
GPS**.

## Cómo correrlo

Desde `firmware/sim/`:

```bash
powershell -ExecutionPolicy Bypass -File .\build_sim.ps1 -Test
```

Corre la prueba de extremo a extremo automática (85 verificaciones) y devuelve código de salida 0 si
todas pasan. Sin `-Test` abre la consola interactiva:

```bash
powershell -ExecutionPolicy Bypass -File .\build_sim.ps1
```

| Comando | Qué hace |
|---|---|
| `n` / `next` | Avanza el bus al siguiente punto del recorrido (hacia Tabio) |
| `a` / `auto` | Recorre de una todo lo que falta hacia adelante |
| `p` / `prev` | Retrocede el bus un punto (viaje de vuelta, hacia Portal Norte) |
| `b` / `back` | Retrocede de una hasta el inicio del recorrido |
| `t` / `tap` | Dispara un tap (rota entre las 3 tarjetas de prueba) |
| `t1` `t2` `t3` | Dispara un tap de una tarjeta específica |
| `d1` `d2` `d3` | Alterna deuda pendiente de esa tarjeta (ver "Identidad y deuda" más abajo) |
| `s` / `status` | Zona actual, pasajeros a bordo, total cobrado |
| `r` / `reset` | Reinicia recorrido y viajes |
| `q` / `quit` | Salir |

El primer tap de una tarjeta abre el viaje (tap-in); el segundo lo cierra (tap-out) y cobra el tramo.
Un viaje de vuelta (`p`/`b` en vez de `n`/`a`) recorre el mismo arreglo de puntos al revés — no hay
un segundo trayecto cargado, porque tanto la asignación de zona por cercanía (`viaZoneNearest`) como
la tarifa por bandas (`via_fare.cpp`) no dependen de la dirección, solo de la posición. Probado en
`testReverseTrip()`: Tabio → Portal Norte cobra los mismos $5.000 (3 bandas) que Portal Norte → Tabio.

> El script busca `g++` en el PATH y si no lo encuentra usa el `cl.exe` de Visual Studio. **`pio run
> -e native` no sirve**: el platform `native` de PlatformIO invoca `g++` a secas y no sabe usar MSVC,
> que es el único compilador de escritorio instalado en esta máquina.

También se puede correr la simulación **dentro de un ESP32 pelado** (sin periféricos conectados),
útil para probar el cobro on-chain real: `pio run -e esp32dev-sim -t upload`, y luego disparar los
taps con los mismos comandos (`t`, `n`, `r`, `s`) desde `pio device monitor`.

## Zonas del corredor

| Zona | Lugar | Latitud | Longitud |
|---|---|---|---|
| 1 | Portal Norte (Bogotá) | 4.7538 | -74.0453 |
| 2 | Chía | 4.8588 | -74.0587 |
| 3 | Cajicá | 4.9175 | -74.0248 |
| 4 | Tabio (destino final) | 4.9158 | -74.0983 |

**La zona se asigna por cercanía, no por geocerca.** Cualquier punto del corredor pertenece a la
zona cuyo centro tiene más cerca, así que **no existe el estado "en tránsito"**: en toda la ruta hay
una zona tarifaria válida.

Esto es deliberado y corrige un problema de diseño real. Con geocercas estrictas de 2.5 km, un
pasajero que sube entre Chía y Cajicá quedaba sin poder pagar — y el rechazo era invisible para él:
el sistema no le cobraba y se bajaba creyendo que sí. Peor todavía, si su tap-in se rechazaba, el
tap siguiente abría un viaje nuevo en vez de cerrar el anterior, y nadie cobraba nada sin que se
emitiera ningún error.

Quedan dos radios, con propósitos distintos:

| Constante | Valor | Para qué |
|---|---|---|
| `VIA_ZONE_GEOFENCE_RADIUS_M` | 2500 m | Sólo presentación: distinguir "en Chía" de "a 3 km de Chía" |
| `VIA_ZONE_MAX_SNAP_M` | 15000 m | Cordura: más allá se rechaza (fix corrupto, bus fuera de ruta) |

15 km cubre el corredor con margen: el punto de la ruta más alejado de toda zona es la mitad del
tramo Portal Norte→Chía, a ~5.9 km.

> **Efecto lateral a tener presente:** la tarifa cambia de golpe en el punto medio entre dos zonas.
> Dos pasajeros que suben a 100 m uno del otro, a ambos lados de esa frontera, pueden pagar distinto.
> Es inherente a cualquier sistema por zonas; es el precio de no tener huecos de cobertura.

El recorrido simulado son 10 puntos: los 4 centros de zona más 2 intermedios por tramo, deliberadamente
lejos de todo casco urbano, para que la prueba ejercite la asignación por cercanía y no sólo los
centros exactos.

## Tarifas

La tarifa depende del **par origen-destino**, no de un solo punto. Se mide en "bandas" (saltos entre
zonas consecutivas):

| `zoneId` on-chain | Tramo | Precio |
|---|---|---|
| 1 | Fracción (misma zona) | $1.500 |
| 2 | 1 banda | $3.000 |
| 3 | 2 bandas | $4.000 |
| 4 | 3 bandas | $5.000 |

**Chía (2) → Tabio (4) = 2 bandas = $4.000 COP**, que es lo que verifica la prueba de extremo a
extremo.

El cobro ocurre en el **tap-out**, no en el tap-in: hasta que el pasajero no se baja no se sabe
cuántas bandas recorrió.

---

## Arquitectura: dónde está la frontera hardware/simulación

La lógica de negocio vive en `firmware/lib/via_core/` y **es la misma en el PC y en el ESP32** — el
simulador enlaza esos mismos archivos, no una reimplementación. Cada periférico tiene una interfaz
única con dos implementaciones, y el compilador elige una según los flags de `via_hal_config.h`:

| Interfaz | Implementación simulada | Implementación real |
|---|---|---|
| `viaReadCardUID()` (`via_card_reader.h`) | `via_card_reader_sim.cpp` | `via_card_reader_real.cpp` |
| `viaGpsReadFix()` (`via_gps_source.h`) | `via_gps_source_sim.cpp` | `via_gps_source_real.cpp` |

El código que consume esas funciones (`via_trip.cpp`, `src/main.cpp`, `sim/sim_main.cpp`) **no sabe
ni le importa** de dónde viene el dato: ninguno de esos archivos incluye `<Adafruit_PN532.h>` ni
toca el UART.

Las dos implementaciones del GPS pasan por el **mismo parser NMEA** (`via_nmea.cpp`): la real lee las
sentencias del UART, la simulada las saca de un arreglo. No hay un camino "de mentira" que se salte
el parseo, así que la simulación valida también esa parte.

---

## Migración a hardware real: qué tocar exactamente

### 1. Cambiar el flag de compilación — **cero cambios de código**

`firmware/platformio.ini`. Usar el env `esp32dev-testnet` (real) en vez de `esp32dev-sim`:

```bash
pio run -e esp32dev-testnet -t upload
```

La diferencia entre los dos envs es literalmente una línea (`-DVIA_SIMULATED_HARDWARE=1`). No hay
que tocar `via_trip.cpp` ni `main.cpp`: ya están escritos contra la interfaz.

Si llega un módulo antes que el otro, se pueden mezclar:

```ini
build_flags = -DAPP_PROFILE_TESTNET -DVIA_SIMULATED_GPS=1   ; PN532 real, GPS simulado
build_flags = -DAPP_PROFILE_TESTNET -DVIA_SIMULATED_CARD=1  ; GPS real, tarjetas simuladas
```

### 2. Verificar los pines — `firmware/lib/via_core/via_pins.h`

Único archivo con números de pin. Confirmar contra el cableado real:

| Constante | Valor actual | Para qué |
|---|---|---|
| `VIA_PIN_I2C_SDA` / `VIA_PIN_I2C_SCL` | 21 / 22 | PN532 (ya verificado, es el cableado que ya funcionaba) |
| `VIA_PIN_GPS_RX` / `VIA_PIN_GPS_TX` | 16 / 17 | **Sin verificar** — no había módulo GPS cuando se escribió |
| `VIA_GPS_BAUD` | 9600 | Baudrate de fábrica de los NEO-6M/NEO-8M |

> Ojo con el cruce: el TX del módulo GPS va al **RX** del ESP32 y viceversa.

### 3. Identidad y deuda: qué falta de verdad — `via_card_reader_real.cpp`

Dos cosas dependen de la tarjeta física: **a quién cobrarle** (`viaCardUidToWallet`) y **si ya tiene
un préstamo de pasaje sin pagar** (gate de `hasPendingDebt` en `viaTripHandleTap`, resuelto por
`checkPendingDebt()` en `main.cpp`). Las dos siguen el mismo patrón de dos niveles: la cadena (o un
backend, para la wallet) es siempre la fuente de verdad; la tarjeta es **solo** un respaldo para
cuando no hay cobertura de red.

**Ya implementado**, y es código de bajo riesgo por analogía directa con `rpcCall()`/`collectFare()`,
que ya están probados en hardware real:
- `viaCardUidToWallet()` hace un `GET` a `CARD_REGISTRY_URL` + el UID en hex y espera
  `{"wallet":"0x..."}`. El backend en sí **todavía no existe** (ver `backend/` en la raíz del repo) —
  mientras `CARD_REGISTRY_URL` en `config.h` siga con el placeholder `YOUR_`, esta consulta se salta
  sola y cae directo al respaldo cacheado.
- `checkPendingDebt()` hace un `eth_call` de solo lectura a `VIA_Operator.getDebt(address)` (no gasta
  gas, no requiere firma) para decidir si rechazar el tap-in. Sin red, cae al mismo respaldo.
- Las dos llamadas comparten una memoria de "último UID resuelto" (`g_lastResolvedUid` en este mismo
  archivo) para que un mismo tap no dispare el HTTP dos veces — una la pide `main.cpp` para decidir
  si consulta deuda, la otra la vuelve a pedir `via_trip.cpp` para armar el recibo.

**Deliberadamente SIN implementar** — y no por falta de tiempo:
`viaCardReadCachedWallet/WriteCachedWallet/ReadCachedDebt/WriteCachedDebt` (las cuatro funciones de
cache en tarjeta) están declaradas en `via_card_reader.h` pero su cuerpo en el build real siempre
devuelve `false`. Requieren **MIFARE DESFire**, no Classic: Classic cifra con Crypto1, roto hace más
de una década (con un Proxmark3, o hasta algunas apps de celular, la llave de un sector se recupera
en segundos). Escribir el intercambio de autenticación AES + lectura/escritura de archivo "a ciegas",
sin una tarjeta DESFire real para probar contra ella, arriesga producir código que compila pero está
mal — o peor, que "funciona" en apariencia sin proteger nada. Mejor un `TODO` explícito que un bug
silencioso.

Importante para calibrar el riesgo real de dejarlo así: la cache **nunca decide cuánto se cobra**
(eso sale siempre de `VIA_Operator.getZonePrice`) y **nunca es la fuente de verdad** — el peor caso
de un valor cacheado desactualizado o alterado es una decisión de abordaje de más o de menos, en una
zona sin señal, que se autocorrige en el siguiente tap con cobertura. Por eso el sistema funciona
igual de bien HOY sin esta cache que como funcionará el día que se implemente — el hueco real y
serio (alguien clonando el UID de otra persona para que el cobro le caiga a la víctima) está en el
mapeo wallet↔tarjeta, no en el valor cacheado, y por eso DESFire importa más para identidad que para
la deuda: la autenticación real es lo que evita clonar la tarjeta en sí, mucho más que lo que evita
falsificar un número cacheado.

Sin tarjetas DESFire ni backend, el firmware sigue funcionando exactamente igual que hoy: sin
cobertura, `viaCardUidToWallet` devuelve `nullptr` (se rechaza con `"tarjeta no registrada"`) y
`checkPendingDebt` asume "sin deuda" (deja subir, sin negar un servicio por un dato que no se pudo
verificar en ningún lado — nunca se pierde plata real, en el peor caso un préstamo se cobra tarde).

En el build simulado, las cuatro funciones de cache SÍ están implementadas (en memoria, por tarjeta
de prueba) — es lo que permite probar el rechazo por deuda con los comandos `d1`/`d2`/`d3` sin
esperar a tener hardware DESFire. Ver `via_card_reader_sim.cpp`.

### 4. Tarifas on-chain — `src/VIA_Operator.sol`

> **El contrato cambió de forma.** `collectFare` toma ahora 6 argumentos y `FarePaid` emite el
> trayecto y la duración, para que la MiniApp muestre "Chía → Tabio · 18 min" en vez de sólo la
> tarifa. Cualquier contrato desplegado con la firma vieja de 3 argumentos es incompatible con este
> firmware — hay que redesplegar (`scripts/redeploy-sepolia.sh`).
>
> La duración sale del propio validador (`TripEvent::durationSeconds`, calculada como
> `nowMs - boardedAtMs`). Es el único momento en que ese dato puede registrarse: el tap-in no genera
> ninguna transacción, así que si no viaja en el cobro se pierde.

El constructor ya define las 4 tarifas que espera el firmware, y
`test_ZonePrices_MatchFirmwareFareTable` las bloquea contra la tabla de `via_fare.cpp` para que no
vuelvan a separarse:

```solidity
s_zonePrices[1] = 1500e18; // fraccion
s_zonePrices[2] = 3000e18; // 1 banda
s_zonePrices[3] = 4000e18; // 2 bandas  (Chia -> Tabio)
s_zonePrices[4] = 5000e18; // 3 bandas
```

> **Un contrato ya desplegado no se actualiza solo.** El operador que esté vivo en Celo Sepolia
> sigue con los precios que tenía al desplegarse; para alinearlo sin redesplegar hay que llamar
> `setZonePrice()` una vez por tarifa. Ver [`DEMO.md`](../DEMO.md) en la raíz del repo.

### 5. Ajustar los puntos de referencia con GPS real

Las coordenadas de `via_zones.cpp` son puntos de referencia aproximados. Con el módulo conectado,
conviene recorrer la ruta una vez, anotar las posiciones reales donde para el bus, y ajustar tanto
los centros como `VIA_ZONE_GEOFENCE_RADIUS_M`.

> `VIA_ZONES` está ordenado a lo largo del corredor y `via_fare.cpp` calcula las bandas restando ids.
> Si se inserta una zona nueva **en la mitad** del corredor hay que renumerar, no agregarla al final.

### Resumen

| # | Archivo | Trabajo |
|---|---|---|
| 1 | `firmware/platformio.ini` | Cambiar de env (1 línea) |
| 2 | `lib/via_core/via_pins.h` | Verificar pines del GPS |
| 3a | `backend/` | Construir el endpoint de registro que `CARD_REGISTRY_URL` espera (`GET /cards/<uid>` → `{"wallet":"0x..."}`) |
| 3b | `lib/via_core/via_card_reader_real.cpp` | **Implementar las 4 funciones de cache DESFire** (auth AES + lectura/escritura de archivo) — requiere tarjetas DESFire reales para validar |
| 4 | `src/VIA_Operator.sol` | Ya listo en el constructor; `setZonePrice()` si el contrato ya estaba desplegado |
| 5 | `lib/via_core/via_zones.cpp` | Ajustar coordenadas con mediciones reales |

Nada de esto toca `via_trip.cpp`, `via_fare.cpp`, `via_nmea.cpp` ni `via_zones.cpp` (salvo los
números del punto 5) — esos son los que la simulación ya dejó probados.

---

## Huecos conocidos

- **El backend de registro tarjeta → wallet no existe todavía** (`backend/`, punto 3a arriba). Sin
  el, `viaCardUidToWallet()` en el build real cae directo al respaldo cacheado — que tampoco existe
  todavía (punto siguiente), así que hoy toda tarjeta se rechaza por `"tarjeta no registrada"` salvo
  que el backend esté configurado y corriendo.
- **La cache en tarjeta (wallet y deuda) requiere DESFire y está sin implementar a propósito**
  (punto 3b arriba) — ver la explicación completa en la sección "Identidad y deuda" más arriba sobre
  por qué no se escribió sin hardware real para validarla, y por qué el riesgo de dejarlo así por
  ahora es acotado.
- **Pines del GPS sin verificar** contra hardware (punto 2 arriba).
- **El simulador de escritorio no envía transacciones** (no tiene con qué firmar). En cada tap-out
  imprime el `cast send` exacto que produce ese cobro on-chain, para pegarlo en la terminal. Para
  que el ESP32 firme y envíe solo, usar el env `esp32dev-sim`.
- **El cobro sigue siendo directo** (`collectFare`, el validador paga su propio gas en CELO nativo),
  no vía el relayer (`collectFareWithSig`). Sin cambios respecto de antes.
- **Un solo validador por bus.** El modelo tap-in/tap-out asume que el mismo dispositivo ve las dos
  puntas del viaje, que es una de las preguntas abiertas del README ("would it need 2 validators per
  bus?"). Si terminan siendo dos dispositivos, el estado de viajes abiertos (`via_trip.cpp`, hoy en
  RAM) tiene que salir del validador a un backend o a la cadena.
- **El estado de viajes abiertos se pierde si el ESP32 se reinicia**: quien haya hecho tap-in y no
  tap-out queda sin cobrar. Con `VIA_TRIP_MAX_OPEN = 32` pasajeros en RAM, un reinicio a mitad de
  ruta borra la tabla entera.
