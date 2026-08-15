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
 * @brief Radio a partir del cual se considera que el bus esta *parado en* la zona, en metros.
 * @dev Ojo: esto NO decide la tarifa (para eso esta viaZoneNearest, que siempre asigna la zona mas
 * cercana). Sirve solo para presentacion: distinguir "en Chia" de "a 3 km de Chia" en la pantalla
 * del validador y en los logs. 2.5 km cubre el casco urbano de estos municipios sin que dos zonas
 * se toquen: el par mas cercano del corredor es Chia<->Cajica a 7.53 km, 3 veces este radio.
 */
#define VIA_ZONE_GEOFENCE_RADIUS_M 2500.0

/**
 * @brief Distancia maxima a la que todavia se acepta asignar una zona, en metros.
 * @dev Es un limite de cordura, no una geocerca. El punto de la ruta mas alejado de toda zona es la
 * mitad del tramo Portal Norte -> Chia, a ~5.9 km, asi que 15 km cubre el corredor entero con
 * margen de sobra. Lo que descarta son posiciones absurdas: un fix corrupto, o el validador
 * encendido fuera de ruta (p.ej. en el taller). En esos casos es preferible rechazar el tap a
 * cobrarle a alguien la tarifa de una zona que esta a 40 km.
 */
#define VIA_ZONE_MAX_SNAP_M 15000.0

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
 * @brief Devuelve la zona tarifaria mas cercana a un punto — no existe el estado "en transito".
 *
 * @dev Este es el cambio de diseno importante frente a la version con geocercas estrictas: un
 * pasajero se sube donde el bus para, no donde nosotros dibujamos un circulo. Si el tap solo
 * funcionara dentro de un radio de 2.5 km, un pasajero que sube en el trayecto entre Chia y Cajica
 * simplemente no podria pagar, y el rechazo seria invisible para el (el sistema no le cobra y el se
 * baja creyendo que si). Asignar siempre la zona mas cercana convierte el corredor en una particion
 * completa: cada punto pertenece a exactamente una zona tarifaria, la que tiene mas cerca.
 *
 * @dev Consecuencia a tener presente: la tarifa cambia de golpe en el punto medio entre dos zonas.
 * Dos pasajeros que suben a 100 m uno del otro, a ambos lados de esa frontera, pueden pagar
 * distinto. Es inherente a cualquier sistema por zonas y es el precio de no tener huecos.
 *
 * @param p Posicion actual del bus.
 * @param distanceMOut [out, opcional] Distancia en metros al centro de la zona devuelta. Sirve para
 * distinguir "parado en Chia" de "a 3 km de Chia" (comparar contra VIA_ZONE_GEOFENCE_RADIUS_M).
 * @param maxM Distancia maxima aceptable; mas alla se considera posicion invalida.
 * @return Puntero a la zona mas cercana, o nullptr si el punto esta absurdamente lejos del corredor.
 */
const ZoneRef* viaZoneNearest(const GeoPoint& p, double* distanceMOut = nullptr,
                              double maxM = VIA_ZONE_MAX_SNAP_M);

/**
 * @brief Igual que viaZoneNearest() pero devuelve directamente el id. Es la que usa el cobro.
 * @param p Posicion actual del bus.
 * @return Id de la zona mas cercana, o VIA_ZONE_UNKNOWN si la posicion esta fuera de todo rango
 * razonable (fix corrupto o validador fuera de ruta).
 */
uint8_t viaZoneIdAt(const GeoPoint& p);

/**
 * @brief Nombre legible de una zona por id.
 * @param zoneId Id de la zona.
 * @return Nombre, o "desconocida" si el id no existe.
 */
const char* viaZoneName(uint8_t zoneId);

#endif // VIA_ZONES_H
