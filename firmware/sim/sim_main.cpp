/**
 * @file sim_main.cpp
 * @brief Simulador de escritorio del validador Via Network — corre en el PC, sin ESP32, sin lector
 *        NFC y sin modulo GPS.
 *
 * Enlaza EXACTAMENTE los mismos archivos de logica que el firmware del ESP32 (lib/via_core): el
 * parser NMEA, la deteccion de zona, la tarifa y la maquina de tap-in/tap-out son el mismo codigo,
 * no una reimplementacion. Lo unico distinto son las implementaciones de los dos perifericos
 * (via_card_reader_sim.cpp y via_gps_source_sim.cpp), que se eligen solas por los flags de
 * via_hal_config.h.
 *
 * Dos modos:
 *   sim.exe          -> consola interactiva: uno maneja el bus y dispara los taps a mano.
 *   sim.exe --test   -> prueba de extremo a extremo automatica, con aserciones. Devuelve 0 si pasa.
 *
 * Ver firmware/SIMULATION.md para como compilarlo y que hay que cambiar al volver con el hardware.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "via_card_reader.h"
#include "via_fare.h"
#include "via_gps_source.h"
#include "via_nmea.h"
#include "via_trip.h"
#include "via_zones.h"

namespace {

/**
 * @brief Reloj simulado en ms. Avanza 3 minutos por cada punto del recorrido, que es mas o menos lo
 * que tarda un bus entre puntos, y deja la ventana antirrebote (3 s) bien lejos entre taps normales.
 */
uint32_t g_clockMs = 0;

/** @brief Ultima posicion conocida del bus. */
GpsFix g_lastFix = {};

/** @brief Zona tarifaria asignada ahora (la mas cercana). VIA_ZONE_UNKNOWN si la posicion no sirve. */
uint8_t g_currentZone = VIA_ZONE_UNKNOWN;

/** @brief Distancia en metros al centro de esa zona; -1 si no hay zona asignada. */
double g_lastZoneDistanceM = -1.0;

/** @brief Total cobrado en la corrida, en pesos. */
uint32_t g_totalCop = 0;

/** @brief Ultimo tap procesado, para poder verificarlo desde las pruebas. */
TripEvent g_lastEvent = {};

// ---------------------------------------------------------------------------
//  Datos para emitir el comando `cast send` de cada cobro
// ---------------------------------------------------------------------------
// El simulador NO envia transacciones: no tiene con que firmar (eso lo hace Web3E en el ESP32).
// Lo que hace es imprimir, en cada tap-out, el comando `cast send` exacto que produce ese cobro
// on-chain — para poder pegarlo en la terminal y ver el pasaje aparecer en la MiniApp sin tener
// ningun hardware conectado. Se configuran con --operator / --account / --rpc.

const char* g_operatorAddr = "<OPERATOR_ADDRESS>";
const char* g_accountName = "via-deployer";
const char* g_rpcUrl = "celo_sepolia";
uint32_t g_busId = 101;

/**
 * @brief Imprime el comando `cast send` que ejecuta on-chain el cobro recien calculado.
 * @param ev Evento de tap-out ya resuelto (wallet, tarifa, trayecto y duracion).
 */
void printCastCommand(const TripEvent& ev) {
    printf("\n           --- Para cobrarlo de verdad, pega esto en la terminal (WSL): ---\n");
    printf("           cast send %s \\\n", g_operatorAddr);
    printf("             \"collectFare(address,uint256,uint256,uint256,uint256,uint256)\" \\\n");
    printf("             %s %u %u %u %u %u \\\n",
           ev.wallet,
           static_cast<unsigned>(g_busId),
           static_cast<unsigned>(ev.tariffId),
           static_cast<unsigned>(ev.originZone),
           static_cast<unsigned>(ev.destinationZone),
           static_cast<unsigned>(ev.durationSeconds));
    printf("             --rpc-url %s --account %s\n", g_rpcUrl, g_accountName);
}

// ---------------------------------------------------------------------------
//  Utilidades de presentacion
// ---------------------------------------------------------------------------

/**
 * @brief Lee la posicion del GPS (simulado) y actualiza la zona actual.
 * @param verbose Si imprime el detalle de la lectura.
 */
void pollGps(bool verbose) {
    GpsFix fix;
    if (!viaGpsReadFix(fix)) {
        return;
    }

    double distanceM = -1.0;
    const ZoneRef* zone = viaZoneNearest(fix.pos, &distanceM);
    g_lastFix = fix;
    g_lastZoneDistanceM = distanceM;
    g_currentZone = (zone != nullptr) ? zone->id : VIA_ZONE_UNKNOWN;

    if (!verbose) {
        return;
    }

    printf("  GPS  paso %u/%u  %.4f, %.4f  (%u sat)  ->  ",
           static_cast<unsigned>(viaSimGpsStepIndex() + 1),
           static_cast<unsigned>(viaSimGpsStepCount()),
           fix.pos.lat,
           fix.pos.lon,
           static_cast<unsigned>(fix.satellites));

    if (g_currentZone == VIA_ZONE_UNKNOWN) {
        printf("posicion fuera del corredor — no se puede cobrar\n");
    } else if (distanceM <= VIA_ZONE_GEOFENCE_RADIUS_M) {
        printf("ZONA %u (%s) — en la zona\n",
               static_cast<unsigned>(g_currentZone), viaZoneName(g_currentZone));
    } else {
        printf("ZONA %u (%s) — en ruta, a %.1f km\n",
               static_cast<unsigned>(g_currentZone), viaZoneName(g_currentZone), distanceM / 1000.0);
    }
}

/**
 * @brief Imprime el resultado de un tap de forma legible.
 * @param ev Evento devuelto por viaTripHandleTap().
 */
void printTripEvent(const TripEvent& ev) {
    char hex[VIA_CARD_UID_HEX_LEN];
    viaCardUidToHex(ev.uid, hex, sizeof(hex));

    switch (ev.kind) {
        case VIA_TRIP_TAP_IN:
            printf("  TAP-IN   tarjeta %s  en ZONA %u (%s)\n",
                   hex,
                   static_cast<unsigned>(ev.originZone),
                   viaZoneName(ev.originZone));
            printf("           wallet %s\n", ev.wallet);
            printf("           viaje abierto, la tarifa se calcula al bajar\n");
            break;

        case VIA_TRIP_TAP_OUT:
            printf("  TAP-OUT  tarjeta %s  en ZONA %u (%s)\n",
                   hex,
                   static_cast<unsigned>(ev.destinationZone),
                   viaZoneName(ev.destinationZone));
            printf("           tramo  %s -> %s  (%s)  ·  %u min\n",
                   viaZoneName(ev.originZone),
                   viaZoneName(ev.destinationZone),
                   viaTariffName(ev.tariffId),
                   static_cast<unsigned>(ev.durationSeconds / 60));
            printf("           TARIFA $%u COP   (tarifa on-chain zoneId=%u)\n",
                   static_cast<unsigned>(ev.fareCop),
                   static_cast<unsigned>(ev.tariffId));
            printCastCommand(ev);
            g_totalCop += ev.fareCop;
            break;

        case VIA_TRIP_REJECTED:
            printf("  RECHAZADO  tarjeta %s: %s\n", hex, viaTripReasonText(ev.reason));
            break;
    }
}

/**
 * @brief Consume un tap pendiente del lector (simulado) y lo procesa.
 * @return true si habia un tap que procesar.
 */
bool pollCard() {
    CardUid uid;
    if (!viaReadCardUID(uid)) {
        return false;
    }

    // El simulador de escritorio no habla con ninguna cadena: aqui la "cache" de la tarjeta simulada
    // ES la unica fuente de deuda disponible, manipulada a mano con los comandos d1/d2/d3. En el
    // ESP32 real esto lo resuelve checkPendingDebt() en main.cpp, consultando primero on-chain.
    uint32_t debtCop = 0;
    viaCardReadCachedDebt(uid, debtCop);
    const bool hasPendingDebt = debtCop > 0;

    viaTripHandleTap(uid, g_currentZone, g_clockMs, hasPendingDebt, g_lastEvent);
    printTripEvent(g_lastEvent);
    return true;
}

/**
 * @brief Alterna la deuda simulada de una tarjeta de prueba (comandos d1/d2/d3).
 * @param index Indice de la tarjeta simulada.
 */
void toggleSimDebt(uint8_t index) {
    if (index >= VIA_SIM_CARD_COUNT) {
        printf("  (solo hay %u tarjetas de prueba)\n", static_cast<unsigned>(VIA_SIM_CARD_COUNT));
        return;
    }
    CardUid uid;
    viaSimCardUid(index, uid);
    uint32_t current = 0;
    viaCardReadCachedDebt(uid, current);
    const uint32_t next = (current > 0) ? 0 : 1000;
    viaSimSetCachedDebt(index, next);
    printf("  (tarjeta %u: %s)\n",
           static_cast<unsigned>(index + 1),
           next > 0 ? "ahora tiene un prestamo de $1000 sin pagar" : "deuda saldada");
}

/**
 * @brief Estado actual del bus, para el comando `status`.
 */
void printStatus() {
    printf("\n--- ESTADO ---\n");
    printf("  Paso GPS      : %u/%u (%s)\n",
           static_cast<unsigned>(viaSimGpsStepIndex() + 1),
           static_cast<unsigned>(viaSimGpsStepCount()),
           viaSimGpsStepLabel());
    printf("  Posicion      : %.4f, %.4f\n", g_lastFix.pos.lat, g_lastFix.pos.lon);
    if (g_currentZone == VIA_ZONE_UNKNOWN) {
        printf("  Zona          : sin posicion valida\n");
    } else {
        printf("  Zona          : %u (%s), a %.1f km del centro%s\n",
               static_cast<unsigned>(g_currentZone),
               viaZoneName(g_currentZone),
               g_lastZoneDistanceM / 1000.0,
               g_lastZoneDistanceM <= VIA_ZONE_GEOFENCE_RADIUS_M ? " (en la zona)" : "");
    }
    printf("  Pasajeros a bordo: %u\n", static_cast<unsigned>(viaTripOpenCount()));
    printf("  Reloj simulado: %u s\n", static_cast<unsigned>(g_clockMs / 1000));
    printf("  Cobrado        : $%u COP\n\n", static_cast<unsigned>(g_totalCop));
}

/**
 * @brief Ayuda de la consola interactiva.
 */
void printHelp() {
    printf("\n=== COMANDOS ===\n");
    printf("  n  | next        avanzar el bus al siguiente punto del recorrido\n");
    printf("  a  | auto        recorrer de una todo lo que falta del trayecto (hacia Tabio)\n");
    printf("  p  | prev        retroceder el bus un punto (viaje de vuelta, hacia Portal Norte)\n");
    printf("  b  | back        retroceder de una hasta el inicio del recorrido\n");
    printf("  t  | tap         simular un TAP (rota entre las 3 tarjetas de prueba)\n");
    printf("  t1 | t2 | t3     simular un TAP de una tarjeta especifica\n");
    printf("  d1 | d2 | d3     alternar deuda pendiente de esa tarjeta (prestamo sin pagar)\n");
    printf("  s  | status      ver zona actual, pasajeros a bordo y total cobrado\n");
    printf("  r  | reset       reiniciar recorrido y viajes\n");
    printf("  h  | help        esta ayuda\n");
    printf("  q  | quit        salir\n");
    printf("\n  Un mismo TAP abre el viaje la primera vez (tap-in) y lo cierra la segunda\n");
    printf("  (tap-out), cobrando el tramo recorrido entre esas dos zonas. El viaje de\n");
    printf("  vuelta (p/b) usa el mismo recorrido al reves: la tarifa es la misma por la\n");
    printf("  misma cantidad de bandas, sin importar el sentido.\n\n");
}

/**
 * @brief Imprime las zonas y tarjetas disponibles al arrancar.
 */
void printIntro() {
    printf("\n");
    printf("================================================================\n");
    printf("  VIA NETWORK - SIMULADOR DEL VALIDADOR (GPS + TAP)\n");
    printf("================================================================\n");
    printf("  Sin ESP32, sin lector PN532 y sin modulo GPS: la logica es la\n");
    printf("  misma de lib/via_core que corre en el firmware real.\n\n");

    printf("  ZONAS DEL CORREDOR (geocerca de %.0f m):\n", VIA_ZONE_GEOFENCE_RADIUS_M);
    for (size_t i = 0; i < VIA_ZONE_COUNT; ++i) {
        printf("    Zona %u  %-14s  %8.4f, %9.4f\n",
               static_cast<unsigned>(VIA_ZONES[i].id),
               VIA_ZONES[i].name,
               VIA_ZONES[i].center.lat,
               VIA_ZONES[i].center.lon);
    }

    printf("\n  TARJETAS DE PRUEBA:\n");
    for (uint8_t i = 0; i < VIA_SIM_CARD_COUNT; ++i) {
        CardUid uid;
        if (!viaSimCardUid(i, uid)) {
            continue;
        }
        char hex[VIA_CARD_UID_HEX_LEN];
        viaCardUidToHex(uid, hex, sizeof(hex));
        printf("    t%u  UID %s  ->  %s\n", static_cast<unsigned>(i + 1), hex, viaSimCardWallet(i));
    }

    printf("\n  TARIFAS:\n");
    for (uint8_t t = 1; t <= 4; ++t) {
        printf("    zoneId %u  %-10s  $%u COP\n",
               static_cast<unsigned>(t),
               viaTariffName(t),
               static_cast<unsigned>(viaTariffCop(t)));
    }
}

/**
 * @brief Inicializa perifericos (simulados) y estado del viaje.
 */
void bootValidator() {
    viaCardBegin();
    viaGpsBegin();
    viaTripReset();
    g_clockMs = 0;
    g_totalCop = 0;
    g_currentZone = VIA_ZONE_UNKNOWN;
    pollGps(false);
}

/**
 * @brief Avanza el recorrido un punto y actualiza la zona.
 * @return false si ya no queda recorrido.
 */
bool advance() {
    if (!viaSimGpsAdvance()) {
        printf("  (fin del recorrido: el bus ya llego a Tabio)\n");
        return false;
    }
    g_clockMs += 180000; // 3 minutos entre puntos.
    pollGps(true);
    return true;
}

/**
 * @brief Retrocede el recorrido un punto (viaje de vuelta, Tabio -> Portal Norte) y actualiza la
 * zona. El reloj simulado SIGUE avanzando: el bus va en sentido contrario, no el tiempo.
 * @return false si ya no queda recorrido hacia atras.
 */
bool retreat() {
    if (!viaSimGpsRetreat()) {
        printf("  (inicio del recorrido: el bus ya esta en Portal Norte)\n");
        return false;
    }
    g_clockMs += 180000;
    pollGps(true);
    return true;
}

// ---------------------------------------------------------------------------
//  Modo 1: consola interactiva
// ---------------------------------------------------------------------------

/**
 * @brief Consola interactiva: el usuario maneja el bus y dispara los taps cuando quiere.
 * @return 0 al salir.
 */
int runInteractive() {
    printIntro();
    printHelp();
    bootValidator();
    printf("Bus en el punto de partida:\n");
    pollGps(true);
    printf("\n");

    char line[64];
    for (;;) {
        printf("via> ");
        fflush(stdout);

        if (fgets(line, sizeof(line), stdin) == nullptr) {
            printf("\n(fin de entrada)\n");
            return 0;
        }

        // Quitar el salto de linea final.
        line[strcspn(line, "\r\n")] = '\0';

        if (strcmp(line, "q") == 0 || strcmp(line, "quit") == 0) {
            printf("Total cobrado en la corrida: $%u COP\n", static_cast<unsigned>(g_totalCop));
            return 0;
        } else if (strcmp(line, "h") == 0 || strcmp(line, "help") == 0) {
            printHelp();
        } else if (strcmp(line, "s") == 0 || strcmp(line, "status") == 0) {
            printStatus();
        } else if (strcmp(line, "n") == 0 || strcmp(line, "next") == 0) {
            advance();
        } else if (strcmp(line, "a") == 0 || strcmp(line, "auto") == 0) {
            while (advance()) {
                // Recorre hasta el final, imprimiendo cada paso.
            }
        } else if (strcmp(line, "p") == 0 || strcmp(line, "prev") == 0) {
            retreat();
        } else if (strcmp(line, "b") == 0 || strcmp(line, "back") == 0) {
            while (retreat()) {
                // Recorre hacia atras hasta el inicio, imprimiendo cada paso.
            }
        } else if (strcmp(line, "r") == 0 || strcmp(line, "reset") == 0) {
            viaSimGpsReset();
            bootValidator();
            printf("  (recorrido y viajes reiniciados)\n");
            pollGps(true);
        } else if (strcmp(line, "t") == 0 || strcmp(line, "tap") == 0) {
            viaSimTriggerTap();
            pollCard();
        } else if (strncmp(line, "t", 1) == 0 && line[1] >= '1' && line[1] <= '9' && line[2] == '\0') {
            const uint8_t index = static_cast<uint8_t>(line[1] - '1');
            if (index >= VIA_SIM_CARD_COUNT) {
                printf("  (solo hay %u tarjetas de prueba)\n", static_cast<unsigned>(VIA_SIM_CARD_COUNT));
            } else {
                viaSimTriggerTapForUid(index);
                pollCard();
            }
        } else if (strncmp(line, "d", 1) == 0 && line[1] >= '1' && line[1] <= '9' && line[2] == '\0') {
            toggleSimDebt(static_cast<uint8_t>(line[1] - '1'));
        } else if (line[0] == '\0') {
            // Enter vacio: no hacer nada.
        } else {
            printf("  comando desconocido: '%s' (escribe 'h' para la ayuda)\n", line);
        }
    }
}

// ---------------------------------------------------------------------------
//  Modo 2: prueba de extremo a extremo automatica
// ---------------------------------------------------------------------------

int g_checks = 0;
int g_failures = 0;

/**
 * @brief Asercion con mensaje.
 * @param condition Condicion que debe ser cierta.
 * @param what Descripcion de lo que se estaba verificando.
 */
void check(bool condition, const char* what) {
    ++g_checks;
    if (condition) {
        printf("    [ok]    %s\n", what);
    } else {
        ++g_failures;
        printf("    [FALLA] %s\n", what);
    }
}

/**
 * @brief Verifica un entero contra el valor esperado.
 * @param actual Valor obtenido.
 * @param expected Valor esperado.
 * @param what Descripcion.
 */
void checkEq(long actual, long expected, const char* what) {
    ++g_checks;
    if (actual == expected) {
        printf("    [ok]    %s (= %ld)\n", what, actual);
    } else {
        ++g_failures;
        printf("    [FALLA] %s: esperaba %ld, obtuvo %ld\n", what, expected, actual);
    }
}

/**
 * @brief Avanza el recorrido hasta que el bus este dentro de la zona pedida.
 * @param zoneId Zona objetivo.
 * @return true si se llego a esa zona.
 */
bool driveUntilZone(uint8_t zoneId) {
    for (int guard = 0; guard < 64; ++guard) {
        if (g_currentZone == zoneId) {
            return true;
        }
        if (!advance()) {
            return false;
        }
    }
    return false;
}

/**
 * @brief Prueba 1: el parser NMEA valida checksum y convierte coordenadas correctamente.
 */
void testNmeaParser() {
    printf("\n[1] Parser NMEA\n");

    GpsFix fix;

    // Chia, con checksum correcto.
    const bool okRmc = viaNmeaParse("$GPRMC,130900.00,A,0451.5280,N,07403.5220,W,32.0,30.0,140826,,,A*46", fix);
    check(okRmc, "acepta un GPRMC valido");
    if (okRmc) {
        // 4 + 51.5280/60 = 4.85880 ; -(74 + 3.5220/60) = -74.05870
        check(fix.pos.lat > 4.8587 && fix.pos.lat < 4.8589, "latitud de Chia convertida a grados decimales");
        check(fix.pos.lon > -74.0588 && fix.pos.lon < -74.0586, "longitud de Chia convertida (negativa, hemisferio W)");
    }

    // Misma sentencia con un digito cambiado: el checksum ya no cuadra.
    check(!viaNmeaParse("$GPRMC,130900.00,A,0451.5281,N,07403.5220,W,32.0,30.0,140826,,,A*46", fix),
          "rechaza una sentencia con checksum invalido");

    // 'V' = void: el modulo aun no tiene fix.
    check(!viaNmeaParse("$GPRMC,130900.00,V,0451.5280,N,07403.5220,W,32.0,30.0,140826,,,A*41", fix),
          "rechaza un GPRMC sin fix (bandera V)");

    const bool okGga = viaNmeaParse("$GPGGA,130900.00,0451.5280,N,07403.5220,W,1,10,0.9,2570.0,M,46.9,M,,*4C", fix);
    check(okGga, "acepta un GPGGA valido");
    if (okGga) {
        checkEq(fix.satellites, 10, "satelites leidos del GPGGA");
    }

    check(!viaNmeaParse("$GPGSV,3,1,11,01,05,123,20*7F", fix), "ignora sentencias que no son RMC/GGA");
}

/**
 * @brief Prueba 2: cada punto del corredor recibe la zona mas cercana; no hay huecos.
 */
void testZoneDetection() {
    printf("\n[2] Asignacion de zona por cercania\n");

    checkEq(static_cast<long>(VIA_ZONE_COUNT), 4, "hay 4 zonas de referencia");

    // El centro exacto de cada zona debe caer en su propia zona.
    for (size_t i = 0; i < VIA_ZONE_COUNT; ++i) {
        char msg[80];
        snprintf(msg, sizeof(msg), "el centro de la zona %u (%s) se asigna a esa zona",
                 static_cast<unsigned>(VIA_ZONES[i].id), VIA_ZONES[i].name);
        check(viaZoneIdAt(VIA_ZONES[i].center) == VIA_ZONES[i].id, msg);
    }

    // Lo importante del cambio de diseno: un punto lejos de toda geocerca YA NO queda sin zona.
    // El pasajero que sube ahi tiene que poder pagar.
    const GeoPoint betweenChiaCajica = {4.8823, -74.0451};
    double d = -1.0;
    const ZoneRef* z = viaZoneNearest(betweenChiaCajica, &d);
    check(z != nullptr, "un punto intermedio Chia-Cajica SI recibe zona (antes quedaba sin cobrar)");
    check(d > VIA_ZONE_GEOFENCE_RADIUS_M, "y esta fuera de la geocerca, o sea que no es un caso trivial");
    checkEq(viaZoneIdAt(betweenChiaCajica), 2, "se le asigna Chia, que es la mas cercana");

    // Del otro lado del punto medio, la mas cercana ya es Cajica.
    const GeoPoint closerToCajica = {4.8940, -74.0384};
    checkEq(viaZoneIdAt(closerToCajica), 3, "un poco mas adelante, la mas cercana es Cajica");

    // Ningun punto del recorrido simulado puede quedarse sin zona: si alguno quedara sin asignar,
    // un pasajero que suba ahi no podria pagar. Se recorre la ruta entera comprobandolo.
    viaGpsBegin();
    bool allAssigned = true;
    uint16_t assignedSteps = 0;
    do {
        GpsFix fix;
        if (viaGpsReadFix(fix)) {
            ++assignedSteps;
            if (viaZoneIdAt(fix.pos) == VIA_ZONE_UNKNOWN) {
                allAssigned = false;
                printf("      (paso %u sin zona: %.4f, %.4f)\n",
                       static_cast<unsigned>(viaSimGpsStepIndex() + 1), fix.pos.lat, fix.pos.lon);
            }
        }
    } while (viaSimGpsAdvance());

    checkEq(assignedSteps, viaSimGpsStepCount(), "se evaluaron todos los puntos del recorrido");
    check(allAssigned, "ningun punto del recorrido queda sin zona (no hay huecos de cobertura)");
    viaSimGpsReset();

    // Un punto absurdamente lejos si debe rechazarse: es un fix corrupto, no un pasajero.
    const GeoPoint farAway = {4.6100, -74.0800}; // sur de Bogota, a ~19 km de Portal Norte
    check(viaZoneIdAt(farAway) == VIA_ZONE_UNKNOWN,
          "un punto fuera del corredor (>15 km) se rechaza por cordura");
}

/**
 * @brief Prueba 3: la tarifa por tramo, incluido el caso Chia -> Tabio.
 */
void testFareTable() {
    printf("\n[3] Tabla de tarifas por tramo\n");

    checkEq(viaFareCop(1, 1), 1500, "misma zona (fraccion)");
    checkEq(viaFareCop(1, 2), 3000, "Portal Norte -> Chia (1 banda)");
    checkEq(viaFareCop(1, 3), 4000, "Portal Norte -> Cajica (2 bandas)");
    checkEq(viaFareCop(1, 4), 5000, "Portal Norte -> Tabio (3 bandas)");
    checkEq(viaFareCop(2, 4), 4000, "Chia -> Tabio (2 bandas)  <-- el tramo de esta prueba");
    checkEq(viaFareCop(4, 2), 4000, "Tabio -> Chia: misma tarifa en sentido contrario");
    checkEq(viaFareCop(2, VIA_ZONE_UNKNOWN), 0, "zona desconocida no produce tarifa");
}

/**
 * @brief Prueba 4 (la principal): recorrido completo con tap-in en Chia y tap-out en Tabio.
 */
void testEndToEndTrip() {
    printf("\n[4] EXTREMO A EXTREMO: el bus recorre las 4 zonas, tap-in en Chia y tap-out en Tabio\n\n");

    bootValidator();
    printf("  Punto de partida:\n");
    pollGps(true);

    // --- Tramo 1: Portal Norte -> Chia ---
    checkEq(g_currentZone, 1, "el bus arranca en la zona 1 (Portal Norte)");

    printf("\n  ...el bus avanza hacia Chia...\n");
    check(advance(), "avanza al primer punto intermedio");
    checkEq(g_currentZone, 1, "a mitad de camino sigue asignado a Portal Norte, la mas cercana");
    check(g_lastZoneDistanceM > VIA_ZONE_GEOFENCE_RADIUS_M,
          "y esta fuera de la geocerca, o sea que se resolvio por cercania");

    // El cambio de diseno: un pasajero que sube entre zonas SI puede pagar.
    printf("\n  Un pasajero sube a mitad de camino, lejos de todo casco urbano:\n");
    viaSimTriggerTapForUid(1);
    check(pollCard(), "el tap se acepta (antes se rechazaba por 'en transito')");
    checkEq(static_cast<long>(viaTripOpenCount()), 1, "abrio viaje desde la zona mas cercana");

    CardUid card1;
    viaSimCardUid(1, card1);
    checkEq(viaTripOriginZone(card1), 1, "su origen es Portal Norte");

    check(driveUntilZone(2), "el bus llega a la zona 2 (Chia)");
    checkEq(g_currentZone, 2, "zona actual = 2 (Chia)");

    // --- TAP-IN en Chia ---
    printf("\n  >>> TAP-IN manual del pasajero 1 en Chia <<<\n");
    viaSimTriggerTapForUid(0);
    check(pollCard(), "el lector entrega el tap disparado a mano");
    checkEq(static_cast<long>(viaTripOpenCount()), 2, "quedan 2 viajes abiertos (el de mitad de ruta y este)");

    CardUid card0;
    viaSimCardUid(0, card0);
    checkEq(viaTripOriginZone(card0), 2, "la zona de origen guardada es Chia");

    // --- El bus sigue: Cajica ---
    printf("\n  ...el bus sigue hacia Cajica...\n");
    check(driveUntilZone(3), "el bus pasa por la zona 3 (Cajica)");
    checkEq(g_currentZone, 3, "zona actual = 3 (Cajica)");
    checkEq(static_cast<long>(viaTripOpenCount()), 2, "los viajes siguen abiertos al pasar por Cajica");

    // --- Tramo final: Tabio ---
    printf("\n  ...el bus sigue hacia Tabio...\n");
    check(driveUntilZone(4), "el bus llega a la zona 4 (Tabio)");
    checkEq(g_currentZone, 4, "zona actual = 4 (Tabio)");

    // --- TAP-OUT en Tabio ---
    printf("\n  >>> TAP-OUT manual del pasajero 1 en Tabio <<<\n");
    uint32_t beforeCop = g_totalCop;
    viaSimTriggerTapForUid(0);
    check(pollCard(), "el lector entrega el tap-out");

    printf("\n  VERIFICACION DE LA TARIFA DEL TRAMO CHIA -> TABIO:\n");
    checkEq(g_totalCop - beforeCop, 4000, "se cobro $4000 COP por el tramo Chia -> Tabio (2 bandas)");
    checkEq(viaFareTariffId(2, 4), 3, "el tramo mapea al zoneId 3 on-chain");

    // El recibo tiene que llevar el trayecto y la duracion, que es lo que muestra la MiniApp.
    checkEq(g_lastEvent.originZone, 2, "el recibo reporta origen Chia");
    checkEq(g_lastEvent.destinationZone, 4, "el recibo reporta destino Tabio");
    // Subio en el paso 3 (reloj 360 s: con asignacion por cercania el bus ya cuenta como Chia antes
    // de llegar al casco urbano) y bajo en el paso 9 (1440 s): 1080 s = 18 min.
    checkEq(g_lastEvent.durationSeconds, 1080, "el recibo reporta 1080 s (18 min) de viaje");

    // --- TAP-OUT del que subio a mitad de ruta ---
    printf("\n  >>> TAP-OUT del pasajero que subio a mitad de ruta <<<\n");
    beforeCop = g_totalCop;
    viaSimTriggerTapForUid(1);
    check(pollCard(), "el lector entrega su tap-out");
    checkEq(static_cast<long>(viaTripOpenCount()), 0, "no queda nadie a bordo");

    printf("\n  VERIFICACION DEL QUE SUBIO ENTRE ZONAS:\n");
    checkEq(g_totalCop - beforeCop, 5000,
            "se cobro $5000 por Portal Norte -> Tabio (3 bandas), pese a haber subido en la ruta");
    checkEq(g_lastEvent.originZone, 1, "su recibo reporta origen Portal Norte");
    checkEq(g_lastEvent.destinationZone, 4, "su recibo reporta destino Tabio");
    // Subio en el paso 2 (reloj 180 s), o sea 6 minutos antes que el otro pasajero.
    checkEq(g_lastEvent.durationSeconds, 1260, "su viaje duro 1260 s, mas que el del otro pasajero");
}

/**
 * @brief Prueba 5: antirrebote y varios pasajeros a la vez.
 */
void testDebounceAndMultiplePassengers() {
    printf("\n[5] Antirrebote y varios pasajeros simultaneos\n\n");

    bootValidator();
    check(driveUntilZone(2), "el bus llega a Chia");

    // Tres pasajeros suben en Chia.
    for (uint8_t i = 0; i < VIA_SIM_CARD_COUNT; ++i) {
        viaSimTriggerTapForUid(i);
        pollCard();
    }
    checkEq(static_cast<long>(viaTripOpenCount()), 3, "3 viajes abiertos tras 3 tap-in");

    // El pasajero 1 deja la tarjeta apoyada: el lector la reporta otra vez de inmediato.
    printf("\n  El pasajero 1 deja la tarjeta apoyada (mismo tap, sin avanzar el reloj):\n");
    viaSimTriggerTapForUid(0);
    pollCard();
    checkEq(static_cast<long>(viaTripOpenCount()), 3, "el rebote NO cierra el viaje");

    // Ahora si, mas adelante en el recorrido, bajan.
    printf("\n  ...el bus llega a Cajica y bajan los 3...\n");
    check(driveUntilZone(3), "el bus llega a Cajica");
    const uint32_t before = g_totalCop;
    for (uint8_t i = 0; i < VIA_SIM_CARD_COUNT; ++i) {
        viaSimTriggerTapForUid(i);
        pollCard();
    }
    checkEq(static_cast<long>(viaTripOpenCount()), 0, "los 3 viajes quedaron cerrados");
    checkEq(g_totalCop - before, 3 * 3000, "3 pasajeros x $3000 (Chia -> Cajica, 1 banda)");
}

/**
 * @brief Prueba 6: una deuda pendiente ("prestamo de un pasaje" sin pagar) bloquea el tap-in, pero
 * nunca un tap-out — y desaparece el rechazo en cuanto la deuda se salda.
 */
void testPendingDebtBlocksBoarding() {
    printf("\n[6] Deuda pendiente bloquea el tap-in, no el tap-out\n\n");

    bootValidator();
    check(driveUntilZone(2), "el bus llega a Chia");

    // Sin deuda: tap-in y tap-out normales, para dejar la tarjeta libre de nuevo.
    viaSimTriggerTapForUid(2);
    check(pollCard(), "sin deuda, el tap-in se acepta");
    checkEq(g_lastEvent.kind, VIA_TRIP_TAP_IN, "abrio el viaje");

    check(driveUntilZone(3), "el bus llega a Cajica");
    viaSimTriggerTapForUid(2);
    check(pollCard(), "tap-out normal");
    checkEq(g_lastEvent.kind, VIA_TRIP_TAP_OUT, "cerro el viaje");

    // Con deuda pendiente, el tap-in se rechaza — no se sube.
    printf("\n  Se le carga una deuda pendiente a la tarjeta 3:\n");
    viaSimSetCachedDebt(2, 1000);
    viaSimTriggerTapForUid(2);
    check(pollCard(), "el lector entrega el tap (el rechazo lo decide via_trip, no el lector)");
    checkEq(g_lastEvent.kind, VIA_TRIP_REJECTED, "el tap-in se rechaza con deuda pendiente");
    checkEq(g_lastEvent.reason, VIA_TRIP_REASON_DEBT_PENDING, "el motivo es deuda pendiente");
    checkEq(static_cast<long>(viaTripOpenCount()), 0, "no se abrio ningun viaje");

    // Al saldarla (equivalente a una recarga), el tap-in vuelve a funcionar.
    printf("\n  Se salda la deuda (equivalente a una recarga):\n");
    viaSimSetCachedDebt(2, 0);
    viaSimTriggerTapForUid(2);
    check(pollCard(), "tras saldar la deuda, el tap se acepta de nuevo");
    checkEq(g_lastEvent.kind, VIA_TRIP_TAP_IN, "abrio el viaje normalmente");
}

/**
 * @brief Prueba 7: viaje de vuelta completo, Tabio -> Portal Norte. viaZoneNearest() no depende de
 * la direccion del bus, asi que retroceder el mismo recorrido tiene que cobrar exactamente lo mismo
 * que la ida por la misma cantidad de bandas — esto ya lo probaba testFareTable() a nivel de tabla,
 * esta prueba lo ejercita a traves del flujo completo (GPS + tap-in/tap-out), no solo la funcion de
 * precio sola.
 */
void testReverseTrip() {
    printf("\n[7] VIAJE DE VUELTA: Tabio -> Portal Norte (misma tarifa que a la ida)\n\n");

    bootValidator();
    while (advance()) {
        // Recorre hasta el final (Tabio).
    }
    checkEq(g_currentZone, 4, "el bus llego al final del recorrido (Tabio)");

    printf("\n  >>> TAP-IN en Tabio (arranca el viaje de vuelta) <<<\n");
    viaSimTriggerTapForUid(0);
    check(pollCard(), "el lector entrega el tap-in de vuelta");
    checkEq(g_lastEvent.kind, VIA_TRIP_TAP_IN, "abrio el viaje en Tabio");
    checkEq(g_lastEvent.originZone, 4, "el origen del viaje de vuelta es Tabio");

    printf("\n  ...el bus retrocede hacia Portal Norte...\n");
    const uint32_t beforeCop = g_totalCop;
    while (retreat()) {
        // Recorre hacia atras hasta el inicio (Portal Norte).
    }
    checkEq(g_currentZone, 1, "el bus retrocedio hasta el inicio del recorrido (Portal Norte)");

    printf("\n  >>> TAP-OUT en Portal Norte <<<\n");
    viaSimTriggerTapForUid(0);
    check(pollCard(), "el lector entrega el tap-out de vuelta");
    checkEq(g_lastEvent.kind, VIA_TRIP_TAP_OUT, "cerro el viaje en Portal Norte");
    checkEq(g_lastEvent.originZone, 4, "el recibo reporta origen Tabio");
    checkEq(g_lastEvent.destinationZone, 1, "el recibo reporta destino Portal Norte");

    checkEq(g_totalCop - beforeCop, 5000,
            "se cobro $5000 (3 bandas) -- la MISMA tarifa que Portal Norte -> Tabio de ida");
    checkEq(viaFareTariffId(4, 1), 4, "el tramo de vuelta mapea al mismo zoneId 4 on-chain");
}

/**
 * @brief Corre todas las pruebas.
 * @return 0 si todas pasan, 1 si alguna falla.
 */
int runTests() {
    printf("\n");
    printf("================================================================\n");
    printf("  VIA NETWORK - PRUEBA DE EXTREMO A EXTREMO (GPS + TAP simulados)\n");
    printf("================================================================\n");

    testNmeaParser();
    testZoneDetection();
    testFareTable();
    testEndToEndTrip();
    testDebounceAndMultiplePassengers();
    testPendingDebtBlocksBoarding();
    testReverseTrip();

    printf("\n================================================================\n");
    if (g_failures == 0) {
        printf("  RESULTADO: %d/%d verificaciones OK\n", g_checks, g_checks);
    } else {
        printf("  RESULTADO: %d FALLAS de %d verificaciones\n", g_failures, g_checks);
    }
    printf("================================================================\n\n");

    return g_failures == 0 ? 0 : 1;
}

} // namespace

/**
 * @brief Ayuda de linea de comandos.
 */
void printUsage() {
    printf("\nUso: via_sim.exe [opciones]\n\n");
    printf("  --test                Corre la prueba de extremo a extremo y sale (0 = todo OK).\n");
    printf("  --operator <0x...>    Direccion del VIA_Operator desplegado, para el comando cast.\n");
    printf("  --account <nombre>    Keystore de Foundry que firma el cobro (def: via-deployer).\n");
    printf("  --rpc <url|alias>     RPC o alias de foundry.toml (def: celo_sepolia).\n");
    printf("  --bus <id>            Id del bus que reporta el cobro (def: 101).\n");
    printf("  --help                Esta ayuda.\n\n");
}

int main(int argc, char** argv) {
    bool wantTests = false;

    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        const bool hasNext = (i + 1) < argc;

        if (strcmp(arg, "--test") == 0) {
            wantTests = true;
        } else if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            printUsage();
            return 0;
        } else if (strcmp(arg, "--operator") == 0 && hasNext) {
            g_operatorAddr = argv[++i];
        } else if (strcmp(arg, "--account") == 0 && hasNext) {
            g_accountName = argv[++i];
        } else if (strcmp(arg, "--rpc") == 0 && hasNext) {
            g_rpcUrl = argv[++i];
        } else if (strcmp(arg, "--bus") == 0 && hasNext) {
            g_busId = static_cast<uint32_t>(atoi(argv[++i]));
        } else {
            printf("Argumento no reconocido: %s\n", arg);
            printUsage();
            return 2;
        }
    }

    if (wantTests) {
        return runTests();
    }
    return runInteractive();
}
