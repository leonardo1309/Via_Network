/**
 * @file via_zones.h
 * @brief Puntos de referencia de las zonas del corredor y deteccion de "en que zona esta el bus".
 *
 * @note "Zona" aqui es un LUGAR (Portal Norte, Chia, Cajica, Tabio), no una tarifa. La tarifa
 * depende del PAR origen-destino y vive en via_fare.h. Es una distincion importante: el
 * `zoneId` que recibe `VIA_Operator.collectFare()` on-chain es un id de TARIFA, no este id de
 * lugar. Ver `viaFareTariffId()`.
 */
#ifndef VIA_ZONES_H
#define VIA_ZONES_H

#include <stddef.h>
#include <stdint.h>

#include "via_geo.h"

/** @brief Id reservado para "no se pudo determinar la zona" (sin fix GPS, o fuera de toda geocerca). */
#define VIA_ZONE_UNKNOWN 0

/**
 * @brief Radio de la geocerca alrededor de cada punto de referencia, en metros.
 * @dev 2.5 km cubre holgadamente el casco urbano de estos municipios sin que dos zonas se toquen:
 * el par de zonas mas cercano del corredor es Chia<->Cajica a 7.53 km, o sea 3 veces este radio.
 * Si se agregan zonas mas juntas hay que bajar este valor (o pasar a poligonos reales).
 */
#define VIA_ZONE_GEOFENCE_RADIUS_M 2500.0

/** @brief Un punto de referencia del corredor: el centro de una zona tarifaria. */
struct ZoneRef {
    uint8_t id;        ///< Id de la zona (1..N). 0 esta reservado para VIA_ZONE_UNKNOWN.
    const char* name;  ///< Nombre legible, para logs y para la pantalla del validador.
    GeoPoint center;   ///< Centro de la geocerca.
};

/**
 * @brief Puntos de referencia del corredor Bogota -> Tabio, ordenados de sur a norte.
 * @dev El ORDEN IMPORTA para la tarifa: via_fare.cpp asume que la distancia tarifaria entre dos
 * zonas es la diferencia de sus ids (zona 2 -> zona 4 = 2 bandas). Si se inserta una zona nueva en
 * la mitad del corredor hay que renumerar, no agregarla al final. Ver via_fare.h.
 */
extern const ZoneRef VIA_ZONES[];

/** @brief Cantidad de entradas en VIA_ZONES. */
extern const size_t VIA_ZONE_COUNT;

/**
 * @brief Devuelve la zona cuyo centro esta a menos de `radiusM` del punto dado.
 * @dev Si el punto cayera dentro de dos geocercas (no deberia con los radios actuales, ver el
 * @dev de VIA_ZONE_GEOFENCE_RADIUS_M) gana la mas cercana, no la primera de la lista.
 * @param p Posicion actual del bus.
 * @param radiusM Radio de la geocerca en metros.
 * @return Puntero a la zona, o nullptr si el bus esta en transito entre zonas.
 */
const ZoneRef* viaZoneAt(const GeoPoint& p, double radiusM = VIA_ZONE_GEOFENCE_RADIUS_M);

/**
 * @brief Igual que viaZoneAt() pero devuelve directamente el id.
 * @param p Posicion actual del bus.
 * @param radiusM Radio de la geocerca en metros.
 * @return Id de la zona, o VIA_ZONE_UNKNOWN si esta en transito.
 */
uint8_t viaZoneIdAt(const GeoPoint& p, double radiusM = VIA_ZONE_GEOFENCE_RADIUS_M);

/**
 * @brief Nombre legible de una zona por id.
 * @param zoneId Id de la zona.
 * @return Nombre, o "desconocida" si el id no existe.
 */
const char* viaZoneName(uint8_t zoneId);

#endif // VIA_ZONES_H
