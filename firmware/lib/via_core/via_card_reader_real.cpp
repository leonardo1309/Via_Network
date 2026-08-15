/**
 * @file via_card_reader_real.cpp
 * @brief Implementacion REAL de via_card_reader.h — lector PN532 por I2C.
 *
 * Se compila solo cuando VIA_SIMULATED_CARD = 0. La implementacion simulada esta en
 * via_card_reader_sim.cpp y expone exactamente las mismas funciones.
 *
 * @note Este archivo es el UNICO del proyecto que habla con el PN532. Si el lector cambia (a un
 * RC522, o al GM65 para QR que aparece en las notas del README), se reescribe solo este archivo.
 */
#include "via_card_reader.h"

#if !VIA_SIMULATED_CARD

#include <Adafruit_PN532.h>
#include <Wire.h>

#include "via_pins.h"

namespace {

Adafruit_PN532 g_nfc(VIA_PIN_I2C_SDA, VIA_PIN_I2C_SCL);

/** @brief Timeout de lectura del PN532 en ms. Corto: viaReadCardUID() no debe bloquear el loop. */
const uint16_t READ_TIMEOUT_MS = 50;

} // namespace

bool viaCardBegin() {
    Wire.begin(VIA_PIN_I2C_SDA, VIA_PIN_I2C_SCL);

    g_nfc.begin();
    const uint32_t version = g_nfc.getFirmwareVersion();
    if (version == 0) {
        return false; // El chip no respondio: cableado o direccion I2C mal.
    }

    g_nfc.SAMConfig();
    return true;
}

bool viaReadCardUID(CardUid& out) {
    uint8_t uid[VIA_CARD_UID_MAX_LEN] = {0};
    uint8_t uidLength = 0;

    // El ultimo parametro es el timeout: sin el, readPassiveTargetID() bloquea indefinidamente y
    // el loop no podria seguir leyendo el GPS ni la consola mientras no haya tarjeta.
    const bool found = g_nfc.readPassiveTargetID(PN532_MIFARE_ISO14443A, uid, &uidLength, READ_TIMEOUT_MS);
    if (!found || uidLength == 0 || uidLength > VIA_CARD_UID_MAX_LEN) {
        return false;
    }

    memcpy(out.bytes, uid, uidLength);
    out.length = uidLength;
    return true;
}

const char* viaCardUidToWallet(const CardUid& uid) {
    // TODO(hardware): resolver el UID contra el registro real de pasajeros.
    // Hoy no existe ese registro — es el mismo hueco que ya tenia src/main.cpp, donde la direccion
    // del pasajero era una constante fija. Las dos opciones sobre la mesa:
    //   a) consulta HTTP a un backend que mantenga el mapeo tarjeta -> wallet, o
    //   b) un mapping on-chain en VIA_Operator (uid -> address) leido con eth_call.
    // Mientras tanto este build real devuelve nullptr y el cobro se rechaza con un mensaje claro,
    // en vez de cobrarle a una wallet equivocada.
    (void)uid;
    return nullptr;
}

#endif // !VIA_SIMULATED_CARD
