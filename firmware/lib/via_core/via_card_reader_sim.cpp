/**
 * @file via_card_reader_sim.cpp
 * @brief Implementacion SIMULADA de via_card_reader.h — tarjetas falsas, tap disparado a mano.
 *
 * Se compila solo cuando VIA_SIMULATED_CARD = 1. La implementacion con el PN532 fisico esta en
 * via_card_reader_real.cpp y expone exactamente las mismas funciones.
 */
#include "via_card_reader.h"

#if VIA_SIMULATED_CARD

#include <stdio.h>
#include <string.h>

namespace {

/**
 * @brief Las tres tarjetas de prueba. Los UIDs son de 4 bytes como una Mifare Classic real.
 * @dev El primer byte 0x04 es el que usa NXP en tarjetas reales, para que se vean plausibles en
 * los logs; los otros tres son inventados.
 */
struct SimCard {
    CardUid uid;
    const char* wallet;
    const char* label;
};

const SimCard SIM_CARDS[VIA_SIM_CARD_COUNT] = {
    {{{0x04, 0xA2, 0xB3, 0xC1}, 4}, "0x0c3eF153D16a760e1C6a9A2c1223b0058e3332D7", "Pasajero 1"},
    {{{0x04, 0x7D, 0x1E, 0x9F}, 4}, "0x1f2e3d4c5b6a79889a0b1c2D3e4F50617283940a", "Pasajero 2"},
    {{{0x04, 0xC8, 0x55, 0x2B}, 4}, "0xA1b2c3D4E5f60718293A4B5C6D7E8f9001122334", "Pasajero 3"},
};

/** @brief Tap pendiente de ser consumido por viaReadCardUID(). */
bool g_tapPending = false;

/** @brief Indice de la tarjeta del tap pendiente. */
uint8_t g_pendingCard = 0;

/** @brief Siguiente tarjeta en la rotacion automatica de viaSimTriggerTap(). */
uint8_t g_rotatingIndex = 0;

/**
 * @brief Cache mutable por tarjeta simulada (wallet + deuda). SIM_CARDS es `const`: esto vive
 * aparte porque, a diferencia de la wallet "real" de la tarjeta, la cache SI cambia en tiempo de
 * ejecucion (se escribe cada vez que hay una consulta en linea exitosa).
 */
struct SimCardCache {
    bool hasWallet;
    char wallet[43];
    bool hasDebt;
    uint32_t debtCop;
};

SimCardCache g_cache[VIA_SIM_CARD_COUNT];

} // namespace

/**
 * @brief Indice en SIM_CARDS (y en g_cache) de una tarjeta, por UID.
 * @param uid Tarjeta a buscar.
 * @return Indice, o -1 si el UID no es ninguna de las tarjetas de prueba.
 */
int findCardIndex(const CardUid& uid) {
    for (uint8_t i = 0; i < VIA_SIM_CARD_COUNT; ++i) {
        const CardUid& known = SIM_CARDS[i].uid;
        if (known.length == uid.length && memcmp(known.bytes, uid.bytes, uid.length) == 0) {
            return i;
        }
    }
    return -1;
}

bool viaCardBegin() {
    g_tapPending = false;
    g_rotatingIndex = 0;
    memset(g_cache, 0, sizeof(g_cache));
    return true; // No hay chip que inicializar.
}

bool viaReadCardUID(CardUid& out) {
    if (!g_tapPending) {
        return false; // Nadie acerco la tarjeta en esta vuelta del loop.
    }

    g_tapPending = false; // Un disparo = un solo tap, igual que el hardware.
    out = SIM_CARDS[g_pendingCard].uid;
    return true;
}

void viaSimTriggerTap() {
    viaSimTriggerTapForUid(g_rotatingIndex);
    g_rotatingIndex = static_cast<uint8_t>((g_rotatingIndex + 1) % VIA_SIM_CARD_COUNT);
}

void viaSimTriggerTapForUid(uint8_t cardIndex) {
    if (cardIndex >= VIA_SIM_CARD_COUNT) {
        return;
    }
    g_pendingCard = cardIndex;
    g_tapPending = true;
}

bool viaSimCardUid(uint8_t cardIndex, CardUid& out) {
    if (cardIndex >= VIA_SIM_CARD_COUNT) {
        return false;
    }
    out = SIM_CARDS[cardIndex].uid;
    return true;
}

const char* viaSimCardWallet(uint8_t cardIndex) {
    if (cardIndex >= VIA_SIM_CARD_COUNT) {
        return nullptr;
    }
    return SIM_CARDS[cardIndex].wallet;
}

const char* viaCardUidToWallet(const CardUid& uid) {
    const int index = findCardIndex(uid);
    return (index >= 0) ? SIM_CARDS[index].wallet : nullptr;
}

bool viaCardReadCachedWallet(const CardUid& uid, char* out, size_t outLen) {
    const int index = findCardIndex(uid);
    if (index < 0 || !g_cache[index].hasWallet) {
        return false;
    }
    strncpy(out, g_cache[index].wallet, outLen - 1);
    out[outLen - 1] = '\0';
    return true;
}

bool viaCardWriteCachedWallet(const CardUid& uid, const char* wallet) {
    const int index = findCardIndex(uid);
    if (index < 0) {
        return false;
    }
    strncpy(g_cache[index].wallet, wallet, sizeof(g_cache[index].wallet) - 1);
    g_cache[index].wallet[sizeof(g_cache[index].wallet) - 1] = '\0';
    g_cache[index].hasWallet = true;
    return true;
}

bool viaCardReadCachedDebt(const CardUid& uid, uint32_t& debtCopOut) {
    const int index = findCardIndex(uid);
    if (index < 0 || !g_cache[index].hasDebt) {
        return false;
    }
    debtCopOut = g_cache[index].debtCop;
    return true;
}

bool viaCardWriteCachedDebt(const CardUid& uid, uint32_t debtCop) {
    const int index = findCardIndex(uid);
    if (index < 0) {
        return false;
    }
    g_cache[index].debtCop = debtCop;
    g_cache[index].hasDebt = true;
    return true;
}

/**
 * @brief SOLO para pruebas: fuerza el valor de deuda cacheado de una tarjeta simulada, como si
 * hubiera venido de una consulta on-chain real. Le permite al simulador (y a `--test`) ejercitar el
 * rechazo por VIA_TRIP_REASON_DEBT_PENDING sin tener una cadena de verdad detras.
 * @param cardIndex Indice de la tarjeta simulada.
 * @param debtCop Deuda a fijar, en pesos (0 = sin deuda).
 */
void viaSimSetCachedDebt(uint8_t cardIndex, uint32_t debtCop) {
    if (cardIndex >= VIA_SIM_CARD_COUNT) {
        return;
    }
    g_cache[cardIndex].debtCop = debtCop;
    g_cache[cardIndex].hasDebt = true;
}

#endif // VIA_SIMULATED_CARD
