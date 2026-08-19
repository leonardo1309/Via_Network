#include "via_trip.h"

#include <string.h>

#include "via_fare.h"
#include "via_zones.h"

namespace {

/** @brief Un viaje abierto: alguien que hizo tap-in y todavia no hace tap-out. */
struct OpenTrip {
    bool inUse;
    CardUid uid;
    uint8_t originZone;
    /// @dev Momento del tap-in. Sirve para dos cosas: la ventana antirrebote y la duracion del
    /// viaje que se reporta on-chain. Se compara siempre por resta sin signo, asi que el vuelco de
    /// millis() cada ~49.7 dias no rompe el calculo mientras el viaje no dure mas que eso.
    uint32_t boardedAtMs;
};

OpenTrip g_open[VIA_TRIP_MAX_OPEN];

/**
 * @brief Compara dos UIDs por contenido.
 * @param a Primer UID.
 * @param b Segundo UID.
 * @return true si son la misma tarjeta.
 */
bool sameUid(const CardUid& a, const CardUid& b) {
    return a.length == b.length && memcmp(a.bytes, b.bytes, a.length) == 0;
}

/**
 * @brief Busca el viaje abierto de una tarjeta.
 * @param uid Tarjeta.
 * @return Puntero a la entrada, o nullptr si no tiene viaje abierto.
 */
OpenTrip* findOpen(const CardUid& uid) {
    for (size_t i = 0; i < VIA_TRIP_MAX_OPEN; ++i) {
        if (g_open[i].inUse && sameUid(g_open[i].uid, uid)) {
            return &g_open[i];
        }
    }
    return nullptr;
}

/**
 * @brief Toma la primera entrada libre de la tabla.
 * @return Puntero a la entrada libre, o nullptr si la tabla esta llena.
 */
OpenTrip* takeFreeSlot() {
    for (size_t i = 0; i < VIA_TRIP_MAX_OPEN; ++i) {
        if (!g_open[i].inUse) {
            return &g_open[i];
        }
    }
    return nullptr;
}

/**
 * @brief Rellena un TripEvent de rechazo.
 * @param out [out] Evento a rellenar.
 * @param uid Tarjeta involucrada.
 * @param reason Motivo del rechazo.
 * @return Siempre false, para poder hacer `return reject(...)`.
 */
bool reject(TripEvent& out, const CardUid& uid, TripRejectReason reason) {
    out.kind = VIA_TRIP_REJECTED;
    out.reason = reason;
    out.uid = uid;
    out.wallet = nullptr;
    out.originZone = VIA_ZONE_UNKNOWN;
    out.destinationZone = VIA_ZONE_UNKNOWN;
    out.tariffId = VIA_TARIFF_UNKNOWN;
    out.fareCop = 0;
    out.durationSeconds = 0;
    return false;
}

} // namespace

void viaTripReset() {
    memset(g_open, 0, sizeof(g_open));
}

bool viaTripHandleTap(const CardUid& uid, uint8_t currentZone, uint32_t nowMs, bool hasPendingDebt, TripEvent& out) {
    // Sin zona no se puede ni abrir ni cerrar un viaje: el origen y el destino SON la tarifa.
    // Con la asignacion por cercania (ver viaZoneNearest) esto ya no ocurre por ir "en transito"
    // entre zonas — solo si el GPS no tiene fix o reporta una posicion fuera del corredor.
    if (currentZone == VIA_ZONE_UNKNOWN) {
        return reject(out, uid, VIA_TRIP_REASON_NO_ZONE);
    }

    const char* wallet = viaCardUidToWallet(uid);
    if (wallet == nullptr) {
        return reject(out, uid, VIA_TRIP_REASON_UNKNOWN_CARD);
    }

    OpenTrip* trip = findOpen(uid);

    if (trip != nullptr) {
        // La tarjeta ya tenia viaje abierto -> esto es un tap-out... salvo que sea un rebote del
        // lector. Se compara contra el ultimo tap de ESA tarjeta, no contra un delay global.
        const uint32_t elapsedMs = nowMs - trip->boardedAtMs;
        if (elapsedMs < VIA_TRIP_DEBOUNCE_MS) {
            return reject(out, uid, VIA_TRIP_REASON_DEBOUNCE);
        }

        const uint8_t originZone = trip->originZone;
        const uint8_t tariffId = viaFareTariffId(originZone, currentZone);
        if (tariffId == VIA_TARIFF_UNKNOWN) {
            return reject(out, uid, VIA_TRIP_REASON_NO_TARIFF);
        }

        trip->inUse = false; // Se cierra el viaje.

        out.kind = VIA_TRIP_TAP_OUT;
        out.reason = VIA_TRIP_REASON_NONE;
        out.uid = uid;
        out.wallet = wallet;
        out.originZone = originZone;
        out.destinationZone = currentZone;
        out.tariffId = tariffId;
        out.fareCop = viaTariffCop(tariffId);
        // Esta es la unica oportunidad de registrar cuanto duro el viaje: el tap-in no genera
        // ninguna transaccion, asi que si no viaja en el cobro el dato se pierde.
        out.durationSeconds = elapsedMs / 1000;
        return true;
    }

    // Tarjeta sin viaje abierto -> tap-in. Se rechaza si ya tiene un prestamo sin pagar: mejor
    // frenarlo aqui, antes de que se suba, que dejarlo abordar y descubrir en el tap-out que no
    // hay forma de cobrarle (ya se bajo del bus para entonces).
    if (hasPendingDebt) {
        return reject(out, uid, VIA_TRIP_REASON_DEBT_PENDING);
    }

    OpenTrip* slot = takeFreeSlot();
    if (slot == nullptr) {
        return reject(out, uid, VIA_TRIP_REASON_TOO_MANY_OPEN);
    }

    slot->inUse = true;
    slot->uid = uid;
    slot->originZone = currentZone;
    slot->boardedAtMs = nowMs;

    out.kind = VIA_TRIP_TAP_IN;
    out.reason = VIA_TRIP_REASON_NONE;
    out.uid = uid;
    out.wallet = wallet;
    out.originZone = currentZone;
    out.destinationZone = VIA_ZONE_UNKNOWN;
    out.tariffId = VIA_TARIFF_UNKNOWN;
    out.fareCop = 0;
    out.durationSeconds = 0;
    return true;
}

size_t viaTripOpenCount() {
    size_t count = 0;
    for (size_t i = 0; i < VIA_TRIP_MAX_OPEN; ++i) {
        if (g_open[i].inUse) {
            ++count;
        }
    }
    return count;
}

uint8_t viaTripOriginZone(const CardUid& uid) {
    const OpenTrip* trip = findOpen(uid);
    return trip != nullptr ? trip->originZone : VIA_ZONE_UNKNOWN;
}

const char* viaTripReasonText(TripRejectReason reason) {
    switch (reason) {
        case VIA_TRIP_REASON_NONE:
            return "sin error";
        case VIA_TRIP_REASON_NO_ZONE:
            return "sin posicion GPS valida (sin fix, o el bus esta fuera del corredor)";
        case VIA_TRIP_REASON_UNKNOWN_CARD:
            return "tarjeta no registrada";
        case VIA_TRIP_REASON_DEBOUNCE:
            return "tap repetido demasiado rapido (antirrebote)";
        case VIA_TRIP_REASON_TOO_MANY_OPEN:
            return "demasiados viajes abiertos";
        case VIA_TRIP_REASON_NO_TARIFF:
            return "no hay tarifa definida para ese tramo";
        case VIA_TRIP_REASON_DEBT_PENDING:
            return "tiene un prestamo de pasaje sin pagar (recargue para volver a viajar)";
    }
    return "desconocido";
}
