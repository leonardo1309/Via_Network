#include "via_fare.h"

#include "via_zones.h"

namespace {

/**
 * @brief Precio en COP por id de tarifa. El indice del arreglo ES el id de tarifa.
 * @dev Los valores salen de la tarifa real del corredor medida desde Bogota: Portal Norte -> Chia
 * (1 banda) 3000, -> Cajica (2 bandas) 4000, -> Tabio (3 bandas) 5000, y la "fraccion" (subirse y
 * bajarse dentro de la misma zona) 1500. De ahi la progresion 3000 + 1000 por banda adicional.
 */
const uint32_t TARIFF_COP[] = {
    0,    // [0] VIA_TARIFF_UNKNOWN
    1500, // [1] fraccion (tap-in y tap-out en la misma zona)
    3000, // [2] 1 banda
    4000, // [3] 2 bandas
    5000, // [4] 3 bandas
};

const uint8_t TARIFF_COUNT = sizeof(TARIFF_COP) / sizeof(TARIFF_COP[0]);

const char* TARIFF_NAME[] = {
    "desconocida",
    "fraccion",
    "1 banda",
    "2 bandas",
    "3 bandas",
};

/**
 * @brief Comprueba que un id de zona exista en VIA_ZONES.
 * @param zoneId Id a validar.
 * @return true si la zona existe.
 */
bool isKnownZone(uint8_t zoneId) {
    if (zoneId == VIA_ZONE_UNKNOWN) {
        return false;
    }
    for (size_t i = 0; i < VIA_ZONE_COUNT; ++i) {
        if (VIA_ZONES[i].id == zoneId) {
            return true;
        }
    }
    return false;
}

} // namespace

uint8_t viaFareTariffId(uint8_t fromZone, uint8_t toZone) {
    if (!isKnownZone(fromZone) || !isKnownZone(toZone)) {
        return VIA_TARIFF_UNKNOWN;
    }

    const uint8_t bands = (fromZone > toZone) ? (fromZone - toZone) : (toZone - fromZone);
    const uint8_t tariffId = static_cast<uint8_t>(bands + 1);

    if (tariffId >= TARIFF_COUNT) {
        return VIA_TARIFF_UNKNOWN; // Mas bandas que tarifas definidas.
    }

    return tariffId;
}

uint32_t viaTariffCop(uint8_t tariffId) {
    if (tariffId == VIA_TARIFF_UNKNOWN || tariffId >= TARIFF_COUNT) {
        return 0;
    }
    return TARIFF_COP[tariffId];
}

uint32_t viaFareCop(uint8_t fromZone, uint8_t toZone) {
    return viaTariffCop(viaFareTariffId(fromZone, toZone));
}

const char* viaTariffName(uint8_t tariffId) {
    if (tariffId >= TARIFF_COUNT) {
        return TARIFF_NAME[0];
    }
    return TARIFF_NAME[tariffId];
}
