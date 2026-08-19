/**
 * @file via_trip.h
 * @brief Maquina de estados tap-in / tap-out y calculo de la tarifa del tramo recorrido.
 *
 * @dev Este archivo NO incluye via_card_reader_sim.cpp ni nada especifico de hardware: recibe un
 * UID y una zona ya resueltos, y no tiene forma de saber si vinieron del PN532 o del simulador.
 * Esa es justamente la propiedad que hace que la prueba simulada valide el codigo de produccion.
 *
 * @dev El cobro ocurre en el TAP-OUT, no en el tap-in: hasta que el pasajero no se baja no se sabe
 * cuantas bandas recorrio. El tap-in solo abre el viaje y anota la zona de origen. (Esto responde
 * una de las preguntas abiertas del README — "when does fare get paid?" — para el modelo por
 * distancia; si en el piloto se prefiere cobro plano al subir, el cambio es local a este archivo.)
 */
#ifndef VIA_TRIP_H
#define VIA_TRIP_H

#include <stddef.h>
#include <stdint.h>

#include "via_card_reader.h"

/** @brief Maximo de viajes abiertos simultaneos (pasajeros a bordo sin haber hecho tap-out). */
#define VIA_TRIP_MAX_OPEN 32

/**
 * @brief Ventana antirrebote por tarjeta, en milisegundos.
 * @dev Un PN532 real reporta la MISMA tarjeta varias veces por segundo mientras siga apoyada en el
 * lector. Sin esta ventana, un pasajero que deja la tarjeta puesta dos segundos genera un tap-in y
 * un tap-out inmediato (o peor, varios cobros). 3 s es el mismo valor que ya usaba el delay() del
 * loop original, pero ahora es por tarjeta y no bloquea el resto del firmware.
 */
#define VIA_TRIP_DEBOUNCE_MS 3000

/** @brief Que fue lo que paso al procesar un tap. */
enum TripEventKind {
    VIA_TRIP_TAP_IN,   ///< Se abrio un viaje: el pasajero se subio.
    VIA_TRIP_TAP_OUT,  ///< Se cerro un viaje: hay tarifa que cobrar.
    VIA_TRIP_REJECTED, ///< No se pudo procesar; ver TripEvent::reason.
};

/** @brief Por que se rechazo un tap. */
enum TripRejectReason {
    VIA_TRIP_REASON_NONE = 0,
    VIA_TRIP_REASON_NO_ZONE,       ///< Sin fix GPS, o posicion absurdamente lejos del corredor.
    VIA_TRIP_REASON_UNKNOWN_CARD,  ///< El UID no esta asociado a ninguna wallet.
    VIA_TRIP_REASON_DEBOUNCE,      ///< La misma tarjeta volvio a tapear dentro de la ventana.
    VIA_TRIP_REASON_TOO_MANY_OPEN, ///< Se lleno la tabla de viajes abiertos.
    VIA_TRIP_REASON_NO_TARIFF,     ///< El par origen-destino no tiene tarifa definida.
    VIA_TRIP_REASON_DEBT_PENDING,  ///< El pasajero ya tiene un prestamo de pasaje sin pagar.
};

/** @brief Resultado de procesar un tap. */
struct TripEvent {
    TripEventKind kind;
    TripRejectReason reason;
    CardUid uid;
    const char* wallet;       ///< Wallet del pasajero, o nullptr si la tarjeta es desconocida.
    uint8_t originZone;       ///< Zona del tap-in.
    uint8_t destinationZone;  ///< Zona del tap-out (0 mientras el viaje siga abierto).
    uint8_t tariffId;         ///< Id de tarifa a cobrar on-chain (solo en VIA_TRIP_TAP_OUT).
    uint32_t fareCop;         ///< Tarifa en pesos (solo en VIA_TRIP_TAP_OUT).
    uint32_t durationSeconds; ///< Duracion del viaje (solo en VIA_TRIP_TAP_OUT).
};

/**
 * @brief Vacia la tabla de viajes abiertos. Llamar al arrancar el validador.
 */
void viaTripReset();

/**
 * @brief Procesa un tap: abre un viaje si la tarjeta no tenia uno, o lo cierra y calcula la tarifa.
 * @dev `nowMs` se recibe como parametro en vez de llamar a millis() adentro para que la logica sea
 * pura y se pueda probar con tiempos deterministas desde el simulador.
 * @dev `hasPendingDebt` ya viene resuelto por quien llama (main.cpp/sim_main.cpp): este archivo
 * sigue sin saber si ese dato vino de una consulta on-chain, de una cache en la tarjeta o de un
 * disparador manual del simulador — la misma frontera que ya separa el UID y la zona del hardware
 * que los produce. Solo se evalua al ABRIR un viaje (tap-in): bloquear un tap-OUT dejaria al
 * pasajero literalmente varado adentro del bus, sin forma de bajarse.
 * @param uid UID leido (venga del PN532 o de la simulacion, da igual).
 * @param currentZone Zona tarifaria asignada al bus ahora — la mas cercana, ver viaZoneNearest.
 * VIA_ZONE_UNKNOWN solo si no hay fix GPS o la posicion cae fuera del corredor.
 * @param nowMs Marca de tiempo actual en ms.
 * @param hasPendingDebt true si el pasajero ya tiene un prestamo de pasaje sin pagar (ver
 * VIA_Operator.getDebt). Un tap-in con esto en true se rechaza; no afecta un tap-out.
 * @param out [out] Que paso con este tap.
 * @return true si el tap produjo un evento util (tap-in o tap-out); false si fue rechazado.
 */
bool viaTripHandleTap(const CardUid& uid, uint8_t currentZone, uint32_t nowMs, bool hasPendingDebt, TripEvent& out);

/**
 * @brief Cuantos pasajeros tienen un viaje abierto (estan a bordo).
 * @return Cantidad de viajes abiertos.
 */
size_t viaTripOpenCount();

/**
 * @brief Zona de tap-in del viaje abierto de una tarjeta.
 * @param uid Tarjeta a consultar.
 * @return Zona de origen, o VIA_ZONE_UNKNOWN si esa tarjeta no tiene viaje abierto.
 */
uint8_t viaTripOriginZone(const CardUid& uid);

/**
 * @brief Texto legible del motivo de rechazo, para logs y pantalla.
 * @param reason Motivo.
 * @return Descripcion en espanol.
 */
const char* viaTripReasonText(TripRejectReason reason);

#endif // VIA_TRIP_H
