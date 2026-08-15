# Simulación del validador (GPS + tap) y migración a hardware real

Permite probar el flujo completo del validador —el bus recorriendo el corredor, el pasajero haciendo
tap-in y tap-out, y el cálculo de la tarifa del tramo— **sin ESP32, sin lector NFC/RFID y sin módulo
GPS**.

## Cómo correrlo

Desde `firmware/sim/`:

```bash
powershell -ExecutionPolicy Bypass -File .\build_sim.ps1 -Test
```

Corre la prueba de extremo a extremo automática (46 verificaciones) y devuelve código de salida 0 si
todas pasan. Sin `-Test` abre la consola interactiva:

```bash
powershell -ExecutionPolicy Bypass -File .\build_sim.ps1
```

| Comando | Qué hace |
|---|---|
| `n` / `next` | Avanza el bus al siguiente punto del recorrido |
| `t` / `tap` | Dispara un tap (rota entre las 3 tarjetas de prueba) |
| `t1` `t2` `t3` | Dispara un tap de una tarjeta específica |
| `s` / `status` | Zona actual, pasajeros a bordo, total cobrado |
| `a` / `auto` | Recorre de una todo lo que falta |
| `r` / `reset` | Reinicia recorrido y viajes |
| `q` / `quit` | Salir |

El primer tap de una tarjeta abre el viaje (tap-in); el segundo lo cierra (tap-out) y cobra el tramo.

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

### 3. Implementar el mapeo UID → wallet — `via_card_reader_real.cpp`

**Esta es la única función con trabajo real pendiente.** Hoy `viaCardUidToWallet()` en el build real
devuelve `nullptr`, así que el cobro se rechaza con un mensaje claro (`"tarjeta no registrada"`) en
vez de cobrarle a una wallet equivocada.

Es el mismo hueco que ya tenía el firmware anterior, donde la dirección del pasajero era una
constante fija en el `loop()`. Las dos opciones sobre la mesa:

- consulta HTTP a un backend que mantenga el mapeo tarjeta → wallet, o
- un `mapping` on-chain en `VIA_Operator` (uid → address) leído con `eth_call`.

En el build simulado esto ya funciona contra una tabla de 3 tarjetas de prueba
(`via_card_reader_sim.cpp`), que sirve como referencia de la forma que tiene que tener la respuesta.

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
| 3 | `lib/via_core/via_card_reader_real.cpp` | **Implementar `viaCardUidToWallet()`** |
| 4 | `src/VIA_Operator.sol` | Ya listo en el constructor; `setZonePrice()` si el contrato ya estaba desplegado |
| 5 | `lib/via_core/via_zones.cpp` | Ajustar coordenadas con mediciones reales |

Nada de esto toca `via_trip.cpp`, `via_fare.cpp`, `via_nmea.cpp` ni `via_zones.cpp` (salvo los
números del punto 5) — esos son los que la simulación ya dejó probados.

---

## Huecos conocidos

- **`viaCardUidToWallet()` sin implementar en el build real** (punto 3 arriba).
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
