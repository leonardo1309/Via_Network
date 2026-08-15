/**
 * @file via_nmea.h
 * @brief Parser de sentencias NMEA 0183 (GPRMC / GPGGA). Codigo portable (sin Arduino).
 *
 * @dev Este parser es COMPARTIDO por la fuente real y la simulada: el modulo GPS fisico escupe
 * estas mismas cadenas por UART, y el simulador las entrega desde un arreglo en memoria. O sea que
 * la simulacion ejercita exactamente el mismo camino de parseo que el hardware — si el parser tiene
 * un bug, la simulacion lo va a mostrar igual que el modulo real.
 */
#ifndef VIA_NMEA_H
#define VIA_NMEA_H

#include <stdint.h>

#include "via_geo.h"

/** @brief Un "fix" (lectura de posicion) del GPS. */
struct GpsFix {
    bool valid;          ///< true si la sentencia traia posicion utilizable.
    GeoPoint pos;        ///< Posicion en grados decimales.
    uint8_t satellites;  ///< Satelites usados (solo lo reporta GPGGA; 0 si venia de GPRMC).
    char utc[11];        ///< Hora UTC "hhmmss.ss" tal como la reporta el modulo.
};

/**
 * @brief Parsea una sentencia NMEA y extrae la posicion.
 * @dev Soporta GPRMC (posicion + bandera de validez A/V) y GPGGA (posicion + calidad de fix +
 * satelites), que son las dos que emite un NEO-6M/NEO-8M por defecto. Valida el checksum XOR
 * (`*HH` al final) y descarta la sentencia si no cuadra — un UART a 9600 baudios en un bus en
 * movimiento SI entrega lineas corruptas, y una sentencia mal leida se traduciria en un salto de
 * posicion y por lo tanto en una zona equivocada.
 * @param sentence Sentencia completa, con el '$' inicial y sin el CR/LF final.
 * @param out [out] Fix extraido. Solo es valido si la funcion devuelve true.
 * @return true si la sentencia era valida, con checksum correcto y con posicion utilizable.
 */
bool viaNmeaParse(const char* sentence, GpsFix& out);

/**
 * @brief Completa el conteo de satelites de un fix usando el ultimo valor conocido.
 * @dev Hace falta porque el conteo de satelites solo viaja en GPGGA, no en GPRMC: un fix sacado de
 * un GPRMC siempre traeria `satellites = 0`, que se lee como "sin cobertura" cuando en realidad es
 * "esa sentencia no lo dice". Un modulo real alterna ambas sentencias, asi que se recuerda el
 * ultimo GPGGA visto y se rellena. Igual que hacen las librerias GPS de Arduino (TinyGPS++), que
 * mantienen estado entre sentencias en vez de tratarlas como eventos aislados.
 * @param fix [in,out] Fix recien parseado. Si trae satelites se guarda el valor; si no, se rellena.
 */
void viaNmeaApplySatelliteMemory(GpsFix& fix);

/**
 * @brief Convierte una coordenada NMEA "ddmm.mmmm" + hemisferio a grados decimales.
 * @param field Campo de la coordenada, p.ej. "0445.2280".
 * @param hemisphere 'N', 'S', 'E' o 'W'.
 * @param out [out] Valor en grados decimales, negativo para S/W.
 * @return true si el campo se pudo convertir.
 */
bool viaNmeaCoordToDegrees(const char* field, char hemisphere, double& out);

#endif // VIA_NMEA_H
