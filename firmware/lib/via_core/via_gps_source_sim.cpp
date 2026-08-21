/**
 * @file via_gps_source_sim.cpp
 * @brief Implementacion SIMULADA de via_gps_source.h — recorrido NMEA precargado Bogota -> Tabio.
 *
 * Se compila solo cuando VIA_SIMULATED_GPS = 1. La implementacion con el modulo fisico esta en
 * via_gps_source_real.cpp y expone exactamente las mismas funciones.
 */
#include "via_gps_source.h"

#if VIA_SIMULATED_GPS

#include <string.h>

namespace {

/** @brief Un punto del recorrido: las dos sentencias que emitiria el modulo en esa posicion. */
struct RouteStep {
    const char* rmc;   ///< Sentencia $GPRMC (posicion + validez).
    const char* gga;   ///< Sentencia $GPGGA (posicion + calidad de fix + satelites).
    const char* label; ///< Etiqueta legible, solo para los logs del simulador.
};

/**
 * @brief Recorrido de prueba: Portal Norte -> Chia -> Cajica -> Tabio, pasando por las 4 zonas en orden.
 *
 * @dev Sentencias NMEA reales, con checksum XOR correcto (verificado contra el parser). Entre cada
 * par de zonas hay dos puntos intermedios que quedan DELIBERADAMENTE lejos de todo casco urbano
 * (>= 2848 m del centro mas cercano), para que la simulacion ejercite la asignacion por cercania
 * — que es la que permite cobrarle a alguien que sube en plena carretera — y no solo los centros
 * exactos de cada zona.
 *
 * @dev Cada tramo tiene un punto antes y otro despues de su punto medio, asi que el recorrido cruza
 * las tres fronteras tarifarias del corredor: si viaZoneNearest tuviera un bug de desempate, o si
 * alguien volviera a introducir un estado "sin zona" entre municipios, estos puntos lo delatan.
 */
const RouteStep ROUTE[] = {
    // [0] 4.7538, -74.0453 - Zona 1 - Portal Norte
    {"$GPRMC,130000.00,A,0445.2280,N,07402.7180,W,0.0,352.7,140826,,,A*46",
     "$GPGGA,130000.00,0445.2280,N,07402.7180,W,1,09,0.9,2570.0,M,46.9,M,,*45",
     "Zona 1 - Portal Norte"},
    // [1] 4.7906, -74.0500 - en ruta, mas cerca de Portal Norte
    {"$GPRMC,130300.00,A,0447.4360,N,07403.0000,W,32.0,352.7,140826,,,A*70",
     "$GPGGA,130300.00,0447.4360,N,07403.0000,W,1,10,0.9,2570.0,M,46.9,M,,*4A",
     "en ruta Portal Norte -> Chia"},
    // [2] 4.8273, -74.0547 - en ruta, ya mas cerca de Chia
    {"$GPRMC,130600.00,A,0449.6380,N,07403.2820,W,32.0,352.8,140826,,,A*70",
     "$GPGGA,130600.00,0449.6380,N,07403.2820,W,1,09,0.9,2570.0,M,46.9,M,,*4D",
     "en ruta Portal Norte -> Chia"},
    // [3] 4.8588, -74.0587 - Zona 2 - Chia
    {"$GPRMC,130900.00,A,0451.5280,N,07403.5220,W,32.0,30.0,140826,,,A*46",
     "$GPGGA,130900.00,0451.5280,N,07403.5220,W,1,10,0.9,2570.0,M,46.9,M,,*4C",
     "Zona 2 - Chia"},
    // [4] 4.8823, -74.0451 - en ruta, todavia mas cerca de Chia
    {"$GPRMC,131200.00,A,0452.9380,N,07402.7060,W,32.0,29.7,140826,,,A*48",
     "$GPGGA,131200.00,0452.9380,N,07402.7060,W,1,09,0.9,2570.0,M,46.9,M,,*45",
     "en ruta Chia -> Cajica"},
    // [5] 4.8940, -74.0384 - en ruta, ya mas cerca de Cajica (cruzo el punto medio)
    {"$GPRMC,131500.00,A,0453.6400,N,07402.3040,W,32.0,30.0,140826,,,A*47",
     "$GPGGA,131500.00,0453.6400,N,07402.3040,W,1,10,0.9,2570.0,M,46.9,M,,*4D",
     "en ruta Chia -> Cajica"},
    // [6] 4.9175, -74.0248 - Zona 3 - Cajica
    {"$GPRMC,131800.00,A,0455.0500,N,07401.4880,W,32.0,268.6,140826,,,A*72",
     "$GPGGA,131800.00,0455.0500,N,07401.4880,W,1,09,0.9,2570.0,M,46.9,M,,*49",
     "Zona 3 - Cajica"},
    // [7] 4.9168, -74.0542 - en ruta, todavia mas cerca de Cajica
    {"$GPRMC,132100.00,A,0455.0080,N,07403.2520,W,32.0,268.4,140826,,,A*74",
     "$GPGGA,132100.00,0455.0080,N,07403.2520,W,1,10,0.9,2570.0,M,46.9,M,,*45",
     "en ruta Cajica -> Tabio"},
    // [8] 4.9163, -74.0726 - en ruta, ya mas cerca de Tabio
    {"$GPRMC,132400.00,A,0454.9780,N,07404.3560,W,32.0,268.9,140826,,,A*71",
     "$GPGGA,132400.00,0454.9780,N,07404.3560,W,1,09,0.9,2570.0,M,46.9,M,,*45",
     "en ruta Cajica -> Tabio"},
    // [9] 4.9158, -74.0983 - Zona 4 - Tabio
    {"$GPRMC,132700.00,A,0454.9480,N,07405.8980,W,0.0,268.9,140826,,,A*48",
     "$GPGGA,132700.00,0454.9480,N,07405.8980,W,1,10,0.9,2570.0,M,46.9,M,,*45",
     "Zona 4 - Tabio"},
};

const uint16_t ROUTE_LENGTH = sizeof(ROUTE) / sizeof(ROUTE[0]);

/** @brief Punto actual del recorrido. */
uint16_t g_step = 0;

/** @brief true si el punto actual todavia no fue entregado por viaGpsReadFix(). */
bool g_fixPending = true;

} // namespace

bool viaGpsBegin() {
    viaSimGpsReset();
    return true;
}

bool viaGpsReadFix(GpsFix& out) {
    if (!g_fixPending) {
        return false; // Sin posicion nueva hasta que se avance el recorrido.
    }

    // Se pasan las DOS sentencias por el parser, igual que haria el modulo real: un NEO-6M emite
    // GPGGA y GPRMC una vez por segundo cada una. Primero la GPGGA (de ahi sale el conteo de
    // satelites, que la GPRMC no trae) y despues la GPRMC, que es la que manda para la posicion
    // porque trae la bandera de validez A/V.
    GpsFix gga = {};
    if (viaNmeaParse(ROUTE[g_step].gga, gga)) {
        viaNmeaApplySatelliteMemory(gga);
    }

    if (!viaNmeaParse(ROUTE[g_step].rmc, out)) {
        if (!gga.valid) {
            return false;
        }
        out = gga; // Sin GPRMC utilizable, la GPGGA alcanza para posicionar.
    }

    viaNmeaApplySatelliteMemory(out);
    g_fixPending = false;
    return true;
}

bool viaSimGpsAdvance() {
    if (g_step + 1 >= ROUTE_LENGTH) {
        return false; // Fin del recorrido.
    }

    ++g_step;
    g_fixPending = true;
    return true;
}

bool viaSimGpsRetreat() {
    if (g_step == 0) {
        return false; // Ya esta en el primer punto (Portal Norte).
    }

    --g_step;
    g_fixPending = true;
    return true;
}

void viaSimGpsReset() {
    g_step = 0;
    g_fixPending = true;
}

uint16_t viaSimGpsStepIndex() {
    return g_step;
}

uint16_t viaSimGpsStepCount() {
    return ROUTE_LENGTH;
}

const char* viaSimGpsStepLabel() {
    return ROUTE[g_step].label;
}

#endif // VIA_SIMULATED_GPS
