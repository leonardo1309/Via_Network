/**
 * @file via_fare.h
 * @brief Tarifa de un viaje segun el par (zona de tap-in, zona de tap-out).
 *
 * @dev DOS ESPACIOS DE IDS DISTINTOS, no confundirlos:
 *   - id de ZONA   (via_zones.h)  = un LUGAR.   1=Portal Norte, 2=Chia, 3=Cajica, 4=Tabio.
 *   - id de TARIFA (este archivo) = un PRECIO.  Es el `zoneId` que espera
 *     `VIA_Operator.collectFare(user, busId, zoneId)` on-chain.
 *
 * El validador conoce el par origen-destino (lo da el GPS) y de ahi saca un id de tarifa. El precio
 * autoritativo es el que tiene el contrato en `s_zonePrices[tarifaId]`; la tabla de pesos de aqui
 * abajo existe para mostrarle al pasajero cuanto se le va a cobrar ANTES de mandar la transaccion,
 * y para poder verificar la logica en la simulacion sin una cadena corriendo.
 *
 * ATENCION — desincronizacion conocida con el contrato desplegado: hoy `VIA_Operator` solo define
 * `s_zonePrices[1] = 1500e18` y `s_zonePrices[2] = 5200e18`. Las tarifas 3 y 4 de aqui NO existen
 * on-chain todavia, y el precio de la tarifa 2 no coincide (3000 aqui vs 5200 alla). Antes de cobrar
 * de verdad por tramos hay que llamar `setZonePrice()` para las 4 tarifas. Ver firmware/SIMULATION.md.
 */
#ifndef VIA_FARE_H
#define VIA_FARE_H

#include <stdint.h>

/** @brief Id de tarifa reservado para "no se pudo calcular". */
#define VIA_TARIFF_UNKNOWN 0

/**
 * @brief Id de tarifa (el `zoneId` on-chain) para un viaje entre dos zonas.
 * @dev La tarifa se define por cuantas "bandas" cruzo el pasajero, siendo una banda el salto entre
 * dos zonas consecutivas del corredor: tarifa = bandas + 1. Esto asume que VIA_ZONES esta ordenado
 * a lo largo del corredor (ver el @dev de VIA_ZONES). Cuando existan rutas que no sean una linea
 * simple hay que reemplazar esta resta por una matriz origen-destino explicita.
 * @param fromZone Id de la zona donde el pasajero hizo tap-in.
 * @param toZone Id de la zona donde hizo tap-out.
 * @return Id de tarifa (1..4), o VIA_TARIFF_UNKNOWN si alguna zona es invalida.
 */
uint8_t viaFareTariffId(uint8_t fromZone, uint8_t toZone);

/**
 * @brief Precio en pesos colombianos (unidad entera, sin decimales) de un viaje entre dos zonas.
 * @param fromZone Id de la zona de tap-in.
 * @param toZone Id de la zona de tap-out.
 * @return Precio en COP, o 0 si no se pudo calcular.
 */
uint32_t viaFareCop(uint8_t fromZone, uint8_t toZone);

/**
 * @brief Precio en COP de un id de tarifa ya calculado.
 * @param tariffId Id de tarifa (1..4).
 * @return Precio en COP, o 0 si el id no existe.
 */
uint32_t viaTariffCop(uint8_t tariffId);

/**
 * @brief Nombre legible de una tarifa, para la pantalla del validador y los logs.
 * @param tariffId Id de tarifa.
 * @return Etiqueta, p.ej. "2 bandas".
 */
const char* viaTariffName(uint8_t tariffId);

#endif // VIA_FARE_H
