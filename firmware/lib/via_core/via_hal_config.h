/**
 * @file via_hal_config.h
 * @brief Interruptor central "hardware real vs simulado" para los perifericos del validador.
 *
 * ============================================================================
 *  LEER ESTO PRIMERO AL VOLVER CON EL HARDWARE
 * ============================================================================
 * Los dos perifericos del validador (lector NFC/RFID y modulo GPS) estan detras de una interfaz
 * unica cada uno:
 *
 *   - `viaReadCardUID()`  (via_card_reader.h)
 *   - `viaGpsReadFix()`   (via_gps_source.h)
 *
 * El codigo que las consume (via_trip.cpp, src/main.cpp, sim/sim_main.cpp) **no sabe ni le importa**
 * si el dato viene del chip fisico o de la simulacion: la firma es identica en ambos casos. Lo unico
 * que cambia es cual archivo .cpp implementa esa firma, y eso lo decide este flag en tiempo de
 * compilacion.
 *
 * Para pasar a hardware real NO se toca ni una linea de logica: se cambia el flag en
 * firmware/platformio.ini (env `esp32dev-testnet` / `esp32dev-local`) y listo.
 *
 *   VIA_SIMULATED_HARDWARE = 1  -> via_card_reader_sim.cpp  + via_gps_source_sim.cpp
 *   VIA_SIMULATED_HARDWARE = 0  -> via_card_reader_real.cpp + via_gps_source_real.cpp
 *
 * Tambien se puede mezclar (util cuando llega un modulo antes que el otro): definir solo
 * `VIA_SIMULATED_GPS=1` deja el PN532 real leyendo tarjetas de verdad mientras el GPS sigue
 * simulado, o al reves con `VIA_SIMULATED_CARD=1`.
 */
#ifndef VIA_HAL_CONFIG_H
#define VIA_HAL_CONFIG_H

// El simulador nativo (sim/sim_main.cpp) no tiene Arduino ni perifericos: siempre simula todo.
#if defined(VIA_NATIVE_BUILD)
#undef VIA_SIMULATED_HARDWARE
#define VIA_SIMULATED_HARDWARE 1
#endif

// VIA_SIMULATED_HARDWARE es el interruptor grueso: enciende ambos perifericos simulados a la vez.
// Cada periferico se puede forzar individualmente definiendo su flag propio antes que este.
#if defined(VIA_SIMULATED_HARDWARE) && VIA_SIMULATED_HARDWARE
#ifndef VIA_SIMULATED_CARD
#define VIA_SIMULATED_CARD 1
#endif
#ifndef VIA_SIMULATED_GPS
#define VIA_SIMULATED_GPS 1
#endif
#endif

// Por defecto (sin ningun flag) se asume hardware real: un build de produccion no deberia
// necesitar recordar apagar la simulacion.
#ifndef VIA_SIMULATED_CARD
#define VIA_SIMULATED_CARD 0
#endif
#ifndef VIA_SIMULATED_GPS
#define VIA_SIMULATED_GPS 0
#endif

#endif // VIA_HAL_CONFIG_H
