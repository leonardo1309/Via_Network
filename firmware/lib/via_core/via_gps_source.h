/**
 * @file via_gps_source.h
 * @brief Interfaz UNICA para obtener la posicion del bus — la implementa el modulo GPS real y
 *        tambien el simulador, con exactamente la misma firma.
 *
 * ============================================================================
 *  ESTA ES LA FRONTERA HARDWARE / SIMULACION PARA EL GPS
 * ============================================================================
 * Mismo patron que via_card_reader.h. El codigo consumidor llama solo a:
 *
 *      viaGpsBegin()     -> inicializa el UART (o la simulacion)
 *      viaGpsReadFix()   -> devuelve true cuando hay una posicion nueva
 *
 * Dos implementaciones, elegidas por VIA_SIMULATED_GPS (ver via_hal_config.h):
 *
 *      via_gps_source_sim.cpp   VIA_SIMULATED_GPS = 1   recorrido NMEA precargado
 *      via_gps_source_real.cpp  VIA_SIMULATED_GPS = 0   NEO-6M/8M por UART2
 *
 * >>> PARA MIGRAR A HARDWARE REAL: cambiar el flag en platformio.ini. NADA MAS. <<<
 *
 * @dev Las dos implementaciones entregan la posicion pasando por el MISMO parser (via_nmea.h):
 * la real lee las sentencias del UART, la simulada las saca de un arreglo. No hay un camino
 * "de mentira" que se salte el parseo, asi que la simulacion valida tambien esa parte.
 */
#ifndef VIA_GPS_SOURCE_H
#define VIA_GPS_SOURCE_H

#include <stdint.h>

#include "via_hal_config.h"
#include "via_nmea.h"

/**
 * @brief Inicializa la fuente de posicion.
 * @return true si quedo lista.
 */
bool viaGpsBegin();

/**
 * @brief Entrega la posicion mas reciente, si hay una nueva. NO bloquea.
 * @param out [out] Fix leido. Solo valido si la funcion devuelve true.
 * @return true si habia una posicion nueva desde la ultima llamada.
 */
bool viaGpsReadFix(GpsFix& out);

// ============================================================================
//  Control del recorrido — SOLO existe en el build simulado.
// ============================================================================
#if VIA_SIMULATED_GPS

/**
 * @brief Avanza el bus simulado al siguiente punto del recorrido.
 * @dev Separado de viaGpsReadFix() a proposito: permite manejar el recorrido paso a paso desde la
 * consola y disparar el tap justo en la zona que uno quiera.
 * @return false si el recorrido ya llego al final.
 */
bool viaSimGpsAdvance();

/**
 * @brief Retrocede el bus simulado al punto anterior del recorrido (viaje de vuelta, Tabio ->
 * Portal Norte). Recorre el mismo arreglo ROUTE que viaSimGpsAdvance(), en sentido contrario — no
 * hay un segundo recorrido cargado, porque la zona mas cercana (viaZoneNearest) y la tarifa por
 * bandas (via_fare.cpp) no dependen de la direccion, solo de la posicion.
 * @return false si el recorrido ya esta en el primer punto (Portal Norte).
 */
bool viaSimGpsRetreat();

/**
 * @brief Reinicia el recorrido simulado al punto de partida.
 */
void viaSimGpsReset();

/**
 * @brief Indice del punto actual dentro del recorrido.
 * @return Indice base 0.
 */
uint16_t viaSimGpsStepIndex();

/**
 * @brief Cantidad total de puntos del recorrido simulado.
 * @return Numero de posiciones (no de sentencias NMEA: cada punto emite GPRMC + GPGGA).
 */
uint16_t viaSimGpsStepCount();

/**
 * @brief Etiqueta legible del punto actual, p.ej. "Zona 2 - Chia".
 * @return Etiqueta del punto actual.
 */
const char* viaSimGpsStepLabel();

#endif // VIA_SIMULATED_GPS

#endif // VIA_GPS_SOURCE_H
