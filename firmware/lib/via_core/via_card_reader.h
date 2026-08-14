/**
 * @file via_card_reader.h
 * @brief Interfaz UNICA para leer una tarjeta RFID/NFC — la implementa el PN532 real y tambien el
 *        simulador, con exactamente la misma firma.
 *
 * ============================================================================
 *  ESTA ES LA FRONTERA HARDWARE / SIMULACION PARA EL "TAP"
 * ============================================================================
 * Todo el codigo que cobra pasajes (via_trip.cpp, src/main.cpp, sim/sim_main.cpp) llama SOLO a las
 * tres funciones de abajo. Ninguno de esos archivos incluye <Adafruit_PN532.h>, ni sabe si detras
 * hay un chip o un arreglo de UIDs falsos:
 *
 *      viaCardBegin()      -> inicializa el lector (o la simulacion)
 *      viaReadCardUID()    -> devuelve true cuando alguien "acerco la tarjeta"
 *      viaCardUidToHex()   -> formatea el UID para logs/pantalla
 *
 * Hay dos implementaciones de estas funciones, y el compilador elige una sola segun
 * VIA_SIMULATED_CARD (ver via_hal_config.h):
 *
 *      via_card_reader_sim.cpp   VIA_SIMULATED_CARD = 1   UIDs falsos, tap disparado a mano
 *      via_card_reader_real.cpp  VIA_SIMULATED_CARD = 0   PN532 por I2C
 *
 * >>> PARA MIGRAR A HARDWARE REAL: cambiar el flag en platformio.ini. NADA MAS. <<<
 * No hay que tocar via_trip.cpp ni main.cpp: ya estan escritos contra esta interfaz.
 *
 * Lo unico que existe solo en el build simulado son los disparadores manuales del final del
 * archivo (viaSimTriggerTap / viaSimTriggerTapForUid), y estan encerrados en un #if para que si
 * alguien los deja llamados por error en un build real, la compilacion falle de una en vez de
 * pasar silenciosamente.
 */
#ifndef VIA_CARD_READER_H
#define VIA_CARD_READER_H

#include <stddef.h>
#include <stdint.h>

#include "via_hal_config.h"

/** @brief Largo maximo de un UID Mifare/ISO14443A (4, 7 o 10 bytes segun el tipo de tarjeta). */
#define VIA_CARD_UID_MAX_LEN 10

/** @brief Buffer minimo para viaCardUidToHex(): 10 bytes * 2 chars + 9 separadores + '\0'. */
#define VIA_CARD_UID_HEX_LEN 32

/** @brief El identificador unico de una tarjeta, tal como lo entrega el PN532. */
struct CardUid {
    uint8_t bytes[VIA_CARD_UID_MAX_LEN]; ///< Bytes crudos del UID.
    uint8_t length;                      ///< Bytes realmente usados (4 en tarjetas Mifare Classic).
};

/**
 * @brief Inicializa el lector de tarjetas.
 * @dev En el build real arranca el bus I2C y el PN532 (y falla si el chip no responde). En el
 * simulado no hay nada que inicializar y siempre devuelve true.
 * @return true si el lector quedo listo para operar.
 */
bool viaCardBegin();

/**
 * @brief Consulta si hay una tarjeta presente. NO bloquea: se llama en cada vuelta del loop.
 * @dev Real: `nfc.readPassiveTargetID()` con timeout corto. Simulado: devuelve true una sola vez
 * por cada tap disparado a mano con viaSimTriggerTap(), y false el resto del tiempo — misma
 * semantica "un true = un tap" que el hardware.
 * @param out [out] UID leido. Solo tiene contenido valido si la funcion devuelve true.
 * @return true si se leyo una tarjeta en esta llamada.
 */
bool viaReadCardUID(CardUid& out);

/**
 * @brief Formatea un UID como hex separado por dos puntos, p.ej. "04:A2:B3:C1".
 * @param uid UID a formatear.
 * @param buf [out] Buffer destino.
 * @param bufLen Tamano de buf (usar VIA_CARD_UID_HEX_LEN).
 * @return buf, para poder usarlo directo dentro de un printf.
 */
const char* viaCardUidToHex(const CardUid& uid, char* buf, size_t bufLen);

// ============================================================================
//  Disparadores manuales — SOLO existen en el build simulado.
// ============================================================================
#if VIA_SIMULATED_CARD

/** @brief Cantidad de tarjetas falsas disponibles en la simulacion. */
#define VIA_SIM_CARD_COUNT 3

/**
 * @brief Simula "alguien acaba de acercar su tarjeta al validador", rotando entre las tarjetas
 *        falsas disponibles (pasajero 1, 2, 3, 1, 2, ...).
 * @dev Deja un tap "encolado" que la siguiente llamada a viaReadCardUID() va a consumir. Se
 * separa el disparo de la lectura justo para que el codigo consumidor siga con su forma de
 * "pollear en el loop", identica a la del hardware real.
 */
void viaSimTriggerTap();

/**
 * @brief Igual que viaSimTriggerTap() pero eligiendo cual pasajero falso hace el tap.
 * @param cardIndex Indice de la tarjeta simulada, 0..VIA_SIM_CARD_COUNT-1.
 */
void viaSimTriggerTapForUid(uint8_t cardIndex);

/**
 * @brief UID de una de las tarjetas falsas, para poder imprimirlas en la ayuda del simulador.
 * @param cardIndex Indice de la tarjeta, 0..VIA_SIM_CARD_COUNT-1.
 * @param out [out] UID de esa tarjeta.
 * @return true si el indice era valido.
 */
bool viaSimCardUid(uint8_t cardIndex, CardUid& out);

/**
 * @brief Direccion de wallet asociada a una tarjeta simulada.
 * @dev En el hardware real este mapeo UID -> wallet NO va a estar aqui: es una consulta a un
 * backend o a la propia cadena (ver SIMULATION.md). Aqui es una tabla fija solo para poder armar
 * la transaccion en la simulacion.
 * @param cardIndex Indice de la tarjeta.
 * @return Direccion "0x..." del pasajero, o nullptr si el indice es invalido.
 */
const char* viaSimCardWallet(uint8_t cardIndex);

#endif // VIA_SIMULATED_CARD

/**
 * @brief Traduce un UID a la direccion de wallet del pasajero.
 * @dev Existe en ambos builds porque el flujo de cobro siempre la necesita. Hoy resuelve contra la
 * tabla de tarjetas simuladas; con hardware real hay que reemplazar su cuerpo por la consulta al
 * backend/registro on-chain — ver el TODO en via_card_reader_real.cpp.
 * @param uid UID leido de la tarjeta.
 * @return Direccion "0x..." del pasajero, o nullptr si la tarjeta no esta registrada.
 */
const char* viaCardUidToWallet(const CardUid& uid);

#endif // VIA_CARD_READER_H
