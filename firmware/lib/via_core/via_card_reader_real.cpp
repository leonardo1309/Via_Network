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
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <string.h>

#include "config.h"
#include "via_pins.h"

namespace {

Adafruit_PN532 g_nfc(VIA_PIN_I2C_SDA, VIA_PIN_I2C_SCL);

/** @brief Timeout de lectura del PN532 en ms. Corto: viaReadCardUID() no debe bloquear el loop. */
const uint16_t READ_TIMEOUT_MS = 50;

/**
 * @brief Memoria de la ultima resolucion, para no duplicar el HTTP al backend.
 * @dev main.cpp resuelve la wallet para decidir si consulta deuda, y via_trip.cpp la vuelve a pedir
 * para armar el TripEvent — mismo tap, misma tarjeta. Sin esto, cada tap dispara DOS peticiones al
 * backend en vez de una, justo en la ventana de latencia tap-a-confirmacion que ya costo depurar
 * una vez (ver getNonceAndGasPrice en main.cpp). No tiene expiracion por tiempo: se invalida sola
 * en el siguiente tap de una tarjeta distinta, y dentro de un mismo tap el UID no cambia.
 */
CardUid g_lastResolvedUid = {};
char g_lastResolvedWallet[43] = {0};

bool sameUid(const CardUid& a, const CardUid& b) {
    return a.length == b.length && memcmp(a.bytes, b.bytes, a.length) == 0;
}

/**
 * @brief UID de una tarjeta como hex compacto sin separadores, para la URL del registro.
 * @param uid UID a formatear.
 * @param out [out] Buffer destino (usar al menos VIA_CARD_UID_MAX_LEN*2+1 bytes).
 * @param outLen Tamano de out.
 */
void uidToCompactHex(const CardUid& uid, char* out, size_t outLen) {
    size_t pos = 0;
    for (uint8_t i = 0; i < uid.length && pos + 2 < outLen; ++i) {
        pos += snprintf(out + pos, outLen - pos, "%02X", uid.bytes[i]);
    }
    out[pos] = '\0';
}

/**
 * @brief Consulta al backend de registro que wallet corresponde a un UID.
 * @dev GET a CARD_REGISTRY_URL + hex(uid), respuesta esperada {"wallet":"0x..."}. Mismo cuidado de
 * orden de destruccion que rpcCall() en main.cpp: `client` se declara antes que `http`, en el mismo
 * scope, para que se destruya despues (en orden inverso de declaracion) y no despues de que `http`
 * ya guardo una referencia a el.
 * @param uid Tarjeta a resolver.
 * @param out [out] Buffer para la wallet resuelta.
 * @param outLen Tamano de out.
 * @return true si el backend respondio 200 con una wallet valida.
 */
bool fetchWalletFromRegistry(const CardUid& uid, char* out, size_t outLen) {
    if (WiFi.status() != WL_CONNECTED) {
        return false; // Sin red: ni vale la pena intentar el HTTP.
    }
    if (strstr(CARD_REGISTRY_URL, "YOUR_") != nullptr) {
        return false; // Placeholder sin configurar todavia.
    }

    char uidHex[VIA_CARD_UID_MAX_LEN * 2 + 1];
    uidToCompactHex(uid, uidHex, sizeof(uidHex));
    const String url = String(CARD_REGISTRY_URL) + uidHex;

    WiFiClientSecure client;
    HTTPClient http;
    bool began;
    if (CARD_REGISTRY_USE_TLS) {
        client.setInsecure();
        client.setTimeout(8000);
        began = http.begin(client, url);
    } else {
        began = http.begin(url);
    }
    if (!began) {
        Serial.println("[REGISTRO] No se pudo iniciar la conexion al backend.");
        return false;
    }

    const int status = http.GET();
    if (status != 200) {
        Serial.printf("[REGISTRO] GET %s -> %d\n", url.c_str(), status);
        http.end();
        return false;
    }

    const String body = http.getString();
    http.end();

    const int keyPos = body.indexOf("\"wallet\":\"");
    if (keyPos < 0) {
        return false;
    }
    const int start = keyPos + 10; // largo de "\"wallet\":\""
    const int end = body.indexOf('"', start);
    if (end < 0 || static_cast<size_t>(end - start) >= outLen) {
        return false;
    }
    body.substring(start, end).toCharArray(out, outLen);
    return true;
}

} // namespace

bool viaCardBegin() {
    g_lastResolvedUid.length = 0;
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
    // 0. Mismo tap que la ultima llamada (ver g_lastResolvedUid arriba): no repetir el HTTP.
    if (sameUid(uid, g_lastResolvedUid) && g_lastResolvedWallet[0] != '\0') {
        return g_lastResolvedWallet;
    }

    // 1. La cadena/backend es la fuente de verdad: si hay red, consultarla siempre, y refrescar la
    // cache de la tarjeta con lo que responda (asi la proxima vez sin cobertura tiene algo mejor
    // que lo que tenia antes).
    if (fetchWalletFromRegistry(uid, g_lastResolvedWallet, sizeof(g_lastResolvedWallet))) {
        viaCardWriteCachedWallet(uid, g_lastResolvedWallet);
        g_lastResolvedUid = uid;
        return g_lastResolvedWallet;
    }

    // 2. Sin red o el backend no conoce esta tarjeta: caer al respaldo cacheado en la tarjeta.
    if (viaCardReadCachedWallet(uid, g_lastResolvedWallet, sizeof(g_lastResolvedWallet))) {
        g_lastResolvedUid = uid;
        return g_lastResolvedWallet;
    }

    g_lastResolvedWallet[0] = '\0';
    return nullptr; // Tarjeta desconocida y sin cache: se rechaza en vez de cobrarle a quien no es.
}

// ============================================================================
//  Cache en la tarjeta — PENDIENTE de hardware real (DESFire).
// ============================================================================
// Las cuatro funciones de abajo estan sin implementar A PROPOSITO, no por descuido. El validador
// necesita tarjetas MIFARE DESFire (AES/3DES real) en vez de Classic: Classic cifra con Crypto1,
// roto hace mas de una decada -- con un Proxmark3 o hasta algunas apps de celular, la llave de un
// sector se recupera en segundos. Con DESFire, escribir el intercambio de autenticacion+lectura de
// archivo "a ciegas" (sin una tarjeta real para probar contra ella) arriesga producir codigo que
// compila pero esta mal, o peor, que "funciona" en apariencia sin proteger nada -- exactamente el
// tipo de bug que no se nota hasta que alguien ya lo exploto. Mejor dejarlo bloqueado con un TODO
// claro que fingir que esta resuelto. Ver firmware/SIMULATION.md para el detalle de las dos rutas
// de libreria posibles y que hay que traer (una tarjeta DESFire real) para poder escribir esto de
// verdad.
//
// Mientras tanto, el sistema sigue funcionando: sin cache, un tap sin cobertura de red simplemente
// no tiene respaldo offline (viaCardUidToWallet devuelve nullptr, viaCheckPendingDebt en main.cpp
// asume "sin deuda" — ver el comentario ahi sobre esa decision). No es lo ideal, pero es el mismo
// comportamiento de HOY (sin ninguna cache) — este archivo no empeora nada, solo deja preparada la
// interfaz para cuando haya hardware DESFire con que implementarla.

bool viaCardReadCachedWallet(const CardUid& uid, char* out, size_t outLen) {
    // TODO(hardware, DESFire): autenticar el sector/archivo con la llave AES del validador y leer
    // la wallet cacheada. Requiere una tarjeta DESFire real para validar la implementacion.
    (void)uid;
    (void)out;
    (void)outLen;
    return false;
}

bool viaCardWriteCachedWallet(const CardUid& uid, const char* wallet) {
    // TODO(hardware, DESFire): autenticar y escribir la wallet en el archivo de datos de la
    // tarjeta. Requiere una tarjeta DESFire real para validar la implementacion.
    (void)uid;
    (void)wallet;
    return false;
}

bool viaCardReadCachedDebt(const CardUid& uid, uint32_t& debtCopOut) {
    // TODO(hardware, DESFire): mismo mecanismo que viaCardReadCachedWallet, otro archivo/offset.
    (void)uid;
    (void)debtCopOut;
    return false;
}

bool viaCardWriteCachedDebt(const CardUid& uid, uint32_t debtCop) {
    // TODO(hardware, DESFire): mismo mecanismo que viaCardWriteCachedWallet, otro archivo/offset.
    (void)uid;
    (void)debtCop;
    return false;
}

#endif // !VIA_SIMULATED_CARD
