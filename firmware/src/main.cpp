/**
 * @file main.cpp
 * @brief Firmware del validador fisico de Via Network (ESP32 + PN532 + GPS).
 *
 * Detecta la zona del corredor por GPS, lee tarjetas RFID/Mifare, lleva el estado tap-in/tap-out de
 * cada pasajero y cobra el tramo recorrido llamando a
 * `VIA_Operator.collectFare(address,uint256,uint256)` on-chain.
 *
 * Usa la libreria Web3E unicamente para criptografia offline (codificacion ABI y firma de la
 * transaccion) — el transporte JSON-RPC es un cliente HTTP propio (`rpcCall`), porque los metodos
 * `Web3::Eth*()` de Web3E son inutilizables aqui: fuerzan TLS (Anvil habla HTTP plano) y resuelven el
 * host desde una tabla fija sin entrada para chain 31337 ni para Celo. Ver CLAUDE.md para el detalle.
 *
 * @note La logica de negocio (parseo NMEA, geocercas, tarifa, maquina tap-in/tap-out) NO vive aqui:
 * esta en lib/via_core, que compila igual en el ESP32 y en el PC. El simulador de escritorio
 * (firmware/sim) enlaza esos mismos archivos, asi que lo que se prueba en el PC es este mismo
 * codigo y no una reimplementacion. Ver firmware/SIMULATION.md.
 *
 * @note Llama collectFare() directamente (paga su propio gas en CELO nativo); todavia no firma el
 * mensaje EIP-712 para el flujo de relayer (`collectFareWithSig`) — ver "Known gap" en CLAUDE.md.
 */

// 1. Forzar la definición del byte de Arduino antes de cargar las librerías
#include <Arduino.h>
#define USBCON // Truco opcional para ciertos entornos, pero el de abajo es el vital
typedef uint8_t arduino_byte;
#define byte arduino_byte
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <Web3.h>
#include <KeyID.h>
#include <HTTPClient.h>
#include <string>

#include "config.h"

// --- Nucleo portable, compartido con el simulador de escritorio ---
#include "via_card_reader.h"
#include "via_fare.h"
#include "via_gps_source.h"
#include "via_hal_config.h"
#include "via_pins.h"
#include "via_trip.h"
#include "via_zones.h"

using std::string;

/** @brief Ultima zona conocida del bus (VIA_ZONE_UNKNOWN mientras va en transito). */
static uint8_t g_currentZone = VIA_ZONE_UNKNOWN;

/** @brief Ultima posicion valida recibida del GPS. */
static GpsFix g_lastFix = {};

/**
 * @brief Detecta si un valor de config.h quedo con el placeholder de config.example.h sin rellenar.
 * @param value Cadena a revisar.
 * @return true si contiene "YOUR_" (aun no fue configurada con un valor real).
 */
bool isPlaceholder(const char* value) {
  return strstr(value, "YOUR_") != nullptr;
}

/**
 * @brief Valida que config.h tenga todos los campos requeridos antes de arrancar.
 * @return true si la configuracion es valida; false si falta algo (y ya se imprimio el error por Serial).
 */
bool validateConfig() {
  bool ok = true;

  if (strlen(WIFI_SSID) == 0 || isPlaceholder(WIFI_SSID)) {
    Serial.println("[CONFIG ERROR] WIFI_SSID no configurado.");
    ok = false;
  }

  if (strlen(WIFI_PASS) == 0 || isPlaceholder(WIFI_PASS)) {
    Serial.println("[CONFIG ERROR] WIFI_PASS no configurado.");
    ok = false;
  }

  if (strlen(RPC_HOST) == 0 || isPlaceholder(RPC_HOST)) {
    Serial.println("[CONFIG ERROR] RPC_HOST no configurado.");
    ok = false;
  }

  if (strlen(RPC_PATH) > 0 && isPlaceholder(RPC_PATH)) {
    Serial.println("[CONFIG ERROR] RPC_PATH no configurado.");
    ok = false;
  }

  if (strlen(CONTRACT_ADDRESS) != 42 || strncmp(CONTRACT_ADDRESS, "0x", 2) != 0) {
    Serial.println("[CONFIG ERROR] CONTRACT_ADDRESS invalido (debe ser 0x + 40 hex).");
    ok = false;
  }

  if (strlen(PRIVATE_KEY) != 66 || strncmp(PRIVATE_KEY, "0x", 2) != 0) {
    Serial.println("[CONFIG ERROR] PRIVATE_KEY invalida (debe ser 0x + 64 hex).");
    ok = false;
  }

  if (CHAIN_ID == 0) {
    Serial.println("[CONFIG ERROR] CHAIN_ID no puede ser 0.");
    ok = false;
  }

  return ok;
}

/**
 * @brief Extrae el valor de un campo string de una respuesta JSON-RPC, sin parsear JSON completo.
 * @dev Suficiente para respuestas de nodo Ethereum (`{"result":"0x..."}`) que siempre traen el valor
 * entre comillas; no soporta objetos/arreglos anidados como valor. `searchFrom`/`endPosOut` permiten
 * extraer la misma clave mas de una vez en una respuesta batch (un arreglo de varios objetos JSON-RPC,
 * uno por cada llamada del lote) sin volver a escanear desde el principio ni confundir un valor con
 * una coincidencia parcial de otro.
 * @param json Cuerpo de la respuesta JSON-RPC completa.
 * @param field Nombre del campo a buscar (p.ej. "result").
 * @param searchFrom Posicion desde donde empezar la busqueda (0 para la primera ocurrencia).
 * @param endPosOut [out, opcional] Posicion justo despues del valor extraido.
 * @return El valor entre comillas, o "" si no se encontro.
 */
String extractQuotedJsonField(const String& json, const char* field, int searchFrom = 0, int* endPosOut = nullptr) {
  String key = String("\"") + field + "\":";
  int keyPos = json.indexOf(key, searchFrom);
  if (keyPos < 0) {
    return "";
  }

  int firstQuote = json.indexOf('"', keyPos + key.length());
  if (firstQuote < 0) {
    return "";
  }

  int secondQuote = json.indexOf('"', firstQuote + 1);
  if (secondQuote < 0) {
    return "";
  }

  if (endPosOut != nullptr) {
    *endPosOut = secondQuote + 1;
  }

  return json.substring(firstQuote + 1, secondQuote);
}

// Web3E se usa para ABI + firmado; el RPC se hace por HTTP directo al host configurado.
Web3 web3(CHAIN_ID);

/**
 * @brief Arma la URL base del endpoint JSON-RPC a partir de config.h (RPC_USE_TLS/RPC_HOST/RPC_PORT/RPC_PATH).
 * @return URL completa, p.ej. "http://192.168.2.6:8545".
 */
String getRpcUrl() {
  String url = String(RPC_USE_TLS ? "https://" : "http://") + RPC_HOST + ":" + String(RPC_PORT);

  if (strlen(RPC_PATH) > 0) {
    if (RPC_PATH[0] != '/') {
      url += "/";
    }
    url += RPC_PATH;
  }

  return url;
}

/**
 * @brief Cliente JSON-RPC minimo propio (reemplaza los metodos Eth*() de Web3E, ver nota del archivo).
 * @param method Metodo JSON-RPC, p.ej. "eth_sendRawTransaction".
 * @param params Parametros ya formateados como arreglo JSON, p.ej. "[\"0x...\"]".
 * @param resultOut [out] Campo "result" de la respuesta, si la llamada fue exitosa.
 * @return true si la request HTTP y la respuesta JSON-RPC fueron exitosas (sin campo "error").
 */
bool rpcCall(const String& method, const String& params, String& resultOut) {
  // client se declara antes que http (y por lo tanto se destruye despues, en orden inverso de
  // declaracion) — http.begin(client, ...) guarda una referencia a client, y el destructor de
  // HTTPClient la usa; si client vive en un scope mas angosto (p.ej. dentro del if de abajo) queda
  // destruido antes que http, y ese destructor termina leyendo memoria de pila ya liberada (crash
  // real confirmado en dispositivo: "Guru Meditation Error (LoadProhibited)" en ~HTTPClient()).
  WiFiClientSecure client;
  HTTPClient http;
  const String payload =
      String("{\"jsonrpc\":\"2.0\",\"method\":\"") + method +
      "\",\"params\":" + params + ",\"id\":1}";

  int status = -1;
  String response;
  const String url = getRpcUrl();

  if (RPC_USE_TLS) {
    client.setInsecure();
    client.setTimeout(15000);

    if (!http.begin(client, url)) {
      Serial.println("[RPC ERROR] No se pudo inicializar la conexion HTTPS.");
      return false;
    }

    http.addHeader("Content-Type", "application/json");
    status = http.POST(payload);
    if (status > 0) {
      response = http.getString();
    }
    http.end();
  } else {
    if (!http.begin(url)) {
      Serial.println("[RPC ERROR] No se pudo inicializar la conexion HTTP.");
      return false;
    }

    http.addHeader("Content-Type", "application/json");
    status = http.POST(payload);
    if (status > 0) {
      response = http.getString();
    }
    http.end();
  }

  if (status <= 0) {
    Serial.printf("[RPC ERROR] POST falló con código %d\n", status);
    return false;
  }

  if (response.indexOf("\"error\"") >= 0 && response.indexOf("\"error\":null") < 0) {
    Serial.print("[RPC ERROR] Respuesta: ");
    Serial.println(response);
    return false;
  }

  resultOut = extractQuotedJsonField(response, "result");
  if (resultOut.length() == 0) {
    Serial.print("[RPC ERROR] No se encontro result en respuesta: ");
    Serial.println(response);
    return false;
  }

  return true;
}

/**
 * @brief Consulta el nonce "pending" y el gas price actual en una sola peticion HTTP (JSON-RPC batch:
 * un arreglo con dos llamadas en vez de dos peticiones separadas).
 * @dev Cada llamada a rpcCall() implica un handshake TLS completo (RPC_USE_TLS=true en testnet) desde
 * el ESP32, que es lento en este hardware — juntar ambas consultas en un solo POST ahorra un
 * handshake completo por cada tap. GAS_PRICE en config.h queda solo como valor de respaldo si la
 * consulta falla — un precio fijo se vuelve obsoleto (confirmado: la red pedia 52.5 Gwei mientras
 * GAS_PRICE tenia 20 Gwei fijo, causando que la transaccion firmada quedara aceptada en el mempool
 * pero nunca minada, sin ningun error explicito — ni el nodo ni collectFare() lo detectaban).
 * @param fromAddress Direccion (con 0x) del validador cuyo nonce se consulta.
 * @param nonceOut [out] Nonce pending, o 0 si la consulta fallo.
 * @param gasPriceOut [out] Gas price de la red + 20% de margen, o GAS_PRICE de respaldo si la consulta fallo.
 * @return true si la peticion HTTP y ambas respuestas del lote fueron exitosas.
 */
bool getNonceAndGasPrice(const String& fromAddress, uint32_t& nonceOut, unsigned long long& gasPriceOut) {
  nonceOut = 0;
  gasPriceOut = GAS_PRICE;

  // client antes que http — ver la nota en rpcCall() sobre el orden de destruccion.
  WiFiClientSecure client;
  HTTPClient http;
  const String payload =
      String("[{\"jsonrpc\":\"2.0\",\"method\":\"eth_getTransactionCount\",\"params\":[\"") +
      fromAddress + "\",\"pending\"],\"id\":1},"
      "{\"jsonrpc\":\"2.0\",\"method\":\"eth_gasPrice\",\"params\":[],\"id\":2}]";

  int status = -1;
  String response;
  const String url = getRpcUrl();

  if (RPC_USE_TLS) {
    client.setInsecure();
    client.setTimeout(15000);

    if (!http.begin(client, url)) {
      Serial.println("[RPC ERROR] No se pudo inicializar la conexion HTTPS para el lote nonce/gasPrice.");
      return false;
    }

    http.addHeader("Content-Type", "application/json");
    status = http.POST(payload);
    if (status > 0) {
      response = http.getString();
    }
    http.end();
  } else {
    if (!http.begin(url)) {
      Serial.println("[RPC ERROR] No se pudo inicializar la conexion HTTP para el lote nonce/gasPrice.");
      return false;
    }

    http.addHeader("Content-Type", "application/json");
    status = http.POST(payload);
    if (status > 0) {
      response = http.getString();
    }
    http.end();
  }

  if (status <= 0) {
    Serial.printf("[RPC ERROR] POST (lote) fallo con codigo %d\n", status);
    return false;
  }

  if (response.indexOf("\"error\"") >= 0) {
    Serial.print("[RPC ERROR] Respuesta del lote: ");
    Serial.println(response);
    return false;
  }

  int posAfterNonce = 0;
  String nonceHex = extractQuotedJsonField(response, "result", 0, &posAfterNonce);
  String gasPriceHex = extractQuotedJsonField(response, "result", posAfterNonce);

  if (nonceHex.length() == 0 || gasPriceHex.length() == 0) {
    Serial.print("[RPC ERROR] Respuesta del lote incompleta: ");
    Serial.println(response);
    return false;
  }

  nonceOut = strtoul(nonceHex.c_str(), nullptr, 16);
  unsigned long long networkGasPrice = strtoull(gasPriceHex.c_str(), nullptr, 16);
  gasPriceOut = networkGasPrice + (networkGasPrice / 5);
  return true;
}

/**
 * @brief Cobra un pasaje llamando a VIA_Operator.collectFare(address,uint256,uint256) directamente.
 * @dev El propio ESP32 firma la transaccion (legacy, EIP-155) y paga su gas en CELO nativo — requiere
 * que su direccion (derivada de PRIVATE_KEY) tenga VALIDATOR_ROLE otorgado en el contrato.
 * @param userAddress Direccion (con 0x) del pasajero a quien se le descuenta el pasaje.
 * @param busId Identificador del bus que realiza el cobro.
 * @param zoneId Id de TARIFA del tramo recorrido (ver viaFareTariffId), no el id de zona geografica.
 * @param originZone Zona del corredor donde el pasajero hizo tap-in.
 * @param destinationZone Zona donde hizo tap-out.
 * @param durationSeconds Duracion del viaje medida por el validador.
 */
void collectFare(const char* userAddress, uint256_t busId, uint256_t zoneId, uint256_t originZone,
                 uint256_t destinationZone, uint256_t durationSeconds) {
    Serial.println("\n==========================================");
    Serial.println("COBRO DE PASAJE - VIA NETWORK");
    Serial.println("==========================================");

    if (WiFi.status() != WL_CONNECTED) {
        Serial.println("[ERROR] Dispositivo sin conexión Wi-Fi.");
        return;
    }

    Contract contract(&web3, CONTRACT_ADDRESS);
    contract.SetPrivateKey(PRIVATE_KEY);

    const string privateKeyHex(PRIVATE_KEY);
    KeyID keyId(&web3, privateKeyHex);
    const string from = keyId.getAddress();

    uint32_t nonce;
    unsigned long long gasPrice;
    getNonceAndGasPrice(String(from.c_str()), nonce, gasPrice);
    Serial.print("[Web3] Nonce: ");
    Serial.print(nonce);
    Serial.print(" — Gas price a usar: ");
    Serial.print((uint32_t)(gasPrice / 1000000000ULL));
    Serial.println(" Gwei");

    Serial.println("[Web3] Firmando transacción...");
    string user(userAddress);
    // Los tres campos nuevos van como uint256 y no como uint8/uint32: en la codificacion ABI ocupan
    // 32 bytes igual (tambien en los datos del evento, asi que no ahorrarian gas), y de esta forma
    // Web3E los codifica con el mismo tipo que ya maneja, sin conversiones a medida.
    string data = contract.SetupContractData("collectFare(address,uint256,uint256,uint256,uint256,uint256)", &user,
                                             &busId, &zoneId, &originZone, &destinationZone, &durationSeconds);

    string to(CONTRACT_ADDRESS);
    uint256_t value = 0;
    string signedTx = contract.SignTransaction(nonce, gasPrice, GAS_LIMIT, &to, &value, &data);

    if (signedTx.rfind("0x", 0) != 0) {
      signedTx = "0x" + signedTx;
    }

    Serial.println("[Web3] Enviando transacción raw al RPC...");
    String tx_hash;
    const String params = String("[\"") + signedTx.c_str() + "\"]";
    bool sent = rpcCall("eth_sendRawTransaction", params, tx_hash);

    if (sent && tx_hash.length() > 0 && tx_hash != "0x0000000000000000000000000000000000000000000000000000000000000000") {
        Serial.print("[ÉXITO] Transacción enviada. Tx Hash: ");
        Serial.println(tx_hash);
        // OJO: que el RPC acepte la transaccion NO garantiza que se mine (ver la nota de GAS_PRICE
        // en CLAUDE.md). Para confirmar de verdad hay que consultar el recibo o el nonce.

        digitalWrite(VIA_PIN_LED, HIGH);
        delay(1000);
        digitalWrite(VIA_PIN_LED, LOW);
    } else {
        Serial.println("[ERROR] La transacción fue rechazada por la EVM o falló el túnel.");
    }

    Serial.println("==========================================");
}

/**
 * @brief Consulta si un pasajero ya tiene un prestamo de pasaje sin pagar (VIA_Operator.getDebt),
 * antes de dejarlo subir.
 * @dev Dos niveles, igual que la wallet: primero on-chain (fuente de verdad, un eth_call de
 * lectura — no gasta gas ni requiere firma); si no hay red, cae al respaldo cacheado en la
 * tarjeta. Si NINGUNO de los dos esta disponible (sin red, y sin cache real: el cache DESFire
 * sigue pendiente, ver via_card_reader_real.cpp), asume "sin deuda" en vez de rechazar — negar el
 * abordaje por un dato que no se pudo verificar en ningun lado seria peor que el riesgo, ya
 * aceptado, de un prestamo que se cobra un poco tarde. Nunca se pierde plata de verdad: el monto a
 * cobrar sale siempre de VIA_Operator.getZonePrice, nunca de esta consulta.
 * @param wallet Wallet del pasajero, ya resuelta por viaCardUidToWallet.
 * @param uid Tarjeta fisica, para leer/escribir su cache.
 * @return true si el pasajero tiene deuda pendiente y no deberia poder abordar.
 */
bool checkPendingDebt(const char* wallet, const CardUid& uid) {
    Contract contract(&web3, CONTRACT_ADDRESS);
    string user(wallet);
    string data = contract.SetupContractData("getDebt(address)", &user);
    if (data.rfind("0x", 0) != 0) {
        data = "0x" + data;
    }

    const String params =
        String("[{\"to\":\"") + CONTRACT_ADDRESS + "\",\"data\":\"" + data.c_str() + "\"},\"latest\"]";
    String resultHex;

    if (rpcCall("eth_call", params, resultHex)) {
        bool nonZero = false;
        for (unsigned int i = 2; i < resultHex.length(); ++i) { // i=2 salta el prefijo "0x"
            if (resultHex[i] != '0') {
                nonZero = true;
                break;
            }
        }

        // Cachear en pesos para el respaldo offline. Sin aritmetica de 256 bits: toma los ultimos
        // 16 hex (64 bits) del resultado, que alcanzan de sobra para cualquier deuda real (acotada
        // por la tarifa mas cara del corredor) — esto NO es un parser de uint256 general.
        const int len = resultHex.length();
        const String last16 = resultHex.substring(len > 16 ? len - 16 : 2);
        const uint64_t debtWei = strtoull(last16.c_str(), nullptr, 16);
        const uint32_t debtCop = static_cast<uint32_t>(debtWei / 1000000000000000000ULL);
        viaCardWriteCachedDebt(uid, debtCop);

        return nonZero;
    }

    Serial.println("[DEUDA] Sin red para consultar getDebt(); probando respaldo de la tarjeta.");
    uint32_t cachedDebtCop = 0;
    if (viaCardReadCachedDebt(uid, cachedDebtCop)) {
        return cachedDebtCop > 0;
    }

    return false; // Ni red ni cache: ver nota arriba sobre por que esto no bloquea el abordaje.
}

/**
 * @brief Imprime por Serial el resultado de un tap y, si corresponde, dispara el cobro on-chain.
 * @param ev Evento devuelto por viaTripHandleTap().
 */
void handleTripEvent(const TripEvent& ev) {
  char hex[VIA_CARD_UID_HEX_LEN];
  viaCardUidToHex(ev.uid, hex, sizeof(hex));

  switch (ev.kind) {
    case VIA_TRIP_TAP_IN:
      Serial.printf("[TAP-IN] Tarjeta %s en zona %u (%s). Viaje abierto.\n",
                    hex, (unsigned)ev.originZone, viaZoneName(ev.originZone));
      digitalWrite(VIA_PIN_LED, HIGH);
      delay(150);
      digitalWrite(VIA_PIN_LED, LOW);
      break;

    case VIA_TRIP_TAP_OUT:
      Serial.printf("[TAP-OUT] Tarjeta %s: %s -> %s (%s) = $%u COP, tarifa %u, %u min\n",
                    hex,
                    viaZoneName(ev.originZone),
                    viaZoneName(ev.destinationZone),
                    viaTariffName(ev.tariffId),
                    (unsigned)ev.fareCop,
                    (unsigned)ev.tariffId,
                    (unsigned)(ev.durationSeconds / 60));
      collectFare(ev.wallet,
                  (uint256_t)BUS_ID,
                  (uint256_t)ev.tariffId,
                  (uint256_t)ev.originZone,
                  (uint256_t)ev.destinationZone,
                  (uint256_t)ev.durationSeconds);
      break;

    case VIA_TRIP_REJECTED:
      Serial.printf("[TAP RECHAZADO] Tarjeta %s: %s\n", hex, viaTripReasonText(ev.reason));
      break;
  }
}

#if VIA_SIMULATED_CARD || VIA_SIMULATED_GPS
/**
 * @brief Consola por Serial para manejar la simulacion desde el monitor de PlatformIO.
 * @dev Solo se compila en los builds simulados. Permite disparar taps y avanzar el recorrido a mano
 * escribiendo comandos en `pio device monitor`, igual que en el simulador de escritorio.
 */
void pollSerialConsole() {
  if (Serial.available() <= 0) {
    return;
  }

  String cmd = Serial.readStringUntil('\n');
  cmd.trim();
  if (cmd.length() == 0) {
    return;
  }

#if VIA_SIMULATED_CARD
  if (cmd == "t" || cmd == "tap") {
    viaSimTriggerTap();
    Serial.println("[SIM] Tap disparado (tarjeta rotativa).");
    return;
  }
  if (cmd.length() == 2 && cmd[0] == 't' && cmd[1] >= '1' && cmd[1] <= '9') {
    const uint8_t index = (uint8_t)(cmd[1] - '1');
    if (index < VIA_SIM_CARD_COUNT) {
      viaSimTriggerTapForUid(index);
      Serial.printf("[SIM] Tap disparado (tarjeta %u).\n", (unsigned)(index + 1));
    } else {
      Serial.printf("[SIM] Solo hay %u tarjetas de prueba.\n", (unsigned)VIA_SIM_CARD_COUNT);
    }
    return;
  }
#endif

#if VIA_SIMULATED_GPS
  if (cmd == "n" || cmd == "next") {
    if (!viaSimGpsAdvance()) {
      Serial.println("[SIM] El recorrido ya termino. Usa 'r' para reiniciarlo.");
    }
    return;
  }
  if (cmd == "r" || cmd == "reset") {
    viaSimGpsReset();
    viaTripReset();
    Serial.println("[SIM] Recorrido y viajes reiniciados.");
    return;
  }
#endif

  if (cmd == "s" || cmd == "status") {
    Serial.printf("[SIM] Zona actual: %u (%s) | pasajeros a bordo: %u\n",
                  (unsigned)g_currentZone,
                  viaZoneName(g_currentZone),
                  (unsigned)viaTripOpenCount());
    return;
  }

  Serial.println("[SIM] Comandos: t / t1..t3 (tap), n (avanzar GPS), r (reiniciar), s (estado)");
}
#endif // VIA_SIMULATED_CARD || VIA_SIMULATED_GPS

/**
 * @brief Arranque del validador: valida config.h, inicializa lector y GPS, y conecta al Wi-Fi.
 * @dev Si la configuracion es invalida o el lector no responde, se queda en un loop infinito
 * parpadeando el LED en vez de continuar — es intencional, no tiene sentido operar sin lector.
 */
void setup(void) {
  Serial.begin(115200);

  pinMode(VIA_PIN_LED, OUTPUT);
  digitalWrite(VIA_PIN_LED, LOW);

  if (!validateConfig()) {
    Serial.println("[CONFIG ERROR] Corrige src/config.h y reinicia.");
    while (1) {
      digitalWrite(VIA_PIN_LED, HIGH);
      delay(500);
      digitalWrite(VIA_PIN_LED, LOW);
      delay(500);
    }
  }

#if VIA_SIMULATED_CARD
  Serial.println("[SIM] Lector de tarjetas SIMULADO (ver via_hal_config.h).");
#endif
#if VIA_SIMULATED_GPS
  Serial.println("[SIM] GPS SIMULADO: recorrido Portal Norte -> Chia -> Cajica -> Tabio.");
#endif

  Serial.println("Inicializando lector de tarjetas...");
  if (!viaCardBegin()) {
    Serial.println("Error crítico: el lector no respondió. Revisa conexiones.");
    while (1) {
      digitalWrite(VIA_PIN_LED, HIGH);
      delay(200);
      digitalWrite(VIA_PIN_LED, LOW);
      delay(200);
    }
  }
  Serial.println("Lector inicializado correctamente.");

  Serial.println("Inicializando GPS...");
  if (!viaGpsBegin()) {
    Serial.println("[ADVERTENCIA] El GPS no arrancó; sin zona no se pueden cobrar tramos.");
  }

  viaTripReset();

  Serial.print("Conectando a Wi-Fi");
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  while (WiFi.status() != WL_CONNECTED) {
    digitalWrite(VIA_PIN_LED, HIGH);
    delay(100);
    digitalWrite(VIA_PIN_LED, LOW);
    delay(100);
    Serial.print(".");
  }
  Serial.println("\n¡Conectado con éxito a la red!");
  Serial.print("Dirección IP del validador: ");
  Serial.println(WiFi.localIP());

  Serial.println("Validador listo. Esperando posición GPS y tarjetas...");

  digitalWrite(VIA_PIN_LED, HIGH);
  delay(1000);
  digitalWrite(VIA_PIN_LED, LOW);
}

/**
 * @brief Bucle principal: actualiza la zona por GPS, escanea tarjetas y procesa tap-in/tap-out.
 * @dev Ni esta funcion ni handleTripEvent() saben si el UID y la posicion vienen del hardware o de
 * la simulacion — esa decision la toma el enlazador segun los flags de via_hal_config.h.
 */
void loop(void) {
  // 1. Actualizar la posicion. No bloquea: si no hay sentencia nueva, sigue de largo.
  // La zona se asigna por cercania (viaZoneNearest), no por geocerca: en cualquier punto de la ruta
  // hay una zona tarifaria valida, para que un pasajero que sube entre municipios pueda pagar.
  GpsFix fix;
  if (viaGpsReadFix(fix)) {
    g_lastFix = fix;
    double distanceM = -1.0;
    const ZoneRef* nearest = viaZoneNearest(fix.pos, &distanceM);
    const uint8_t zone = (nearest != nullptr) ? nearest->id : VIA_ZONE_UNKNOWN;

    if (zone != g_currentZone) {
      if (zone == VIA_ZONE_UNKNOWN) {
        Serial.printf("[GPS] Posición fuera del corredor (%.4f, %.4f): no se puede cobrar.\n",
                      fix.pos.lat, fix.pos.lon);
      } else if (distanceM <= VIA_ZONE_GEOFENCE_RADIUS_M) {
        Serial.printf("[GPS] En zona %u (%s) — %.4f, %.4f\n",
                      (unsigned)zone, viaZoneName(zone), fix.pos.lat, fix.pos.lon);
      } else {
        Serial.printf("[GPS] Zona tarifaria %u (%s), a %.1f km — %.4f, %.4f\n",
                      (unsigned)zone, viaZoneName(zone), distanceM / 1000.0,
                      fix.pos.lat, fix.pos.lon);
      }
      g_currentZone = zone;
    }
  }

#if VIA_SIMULATED_CARD || VIA_SIMULATED_GPS
  // 2. Comandos de simulacion por Serial (solo en builds simulados).
  pollSerialConsole();
#endif

  // 3. Leer tarjeta y procesar el tap.
  CardUid uid;
  if (viaReadCardUID(uid)) {
    // Se resuelve la wallet aqui (no solo dentro de viaTripHandleTap) porque hace falta ANTES,
    // para decidir si consultar deuda. viaCardUidToWallet memoiza la ultima resolucion (ver
    // via_card_reader_real.cpp) para que este y el llamado interno de viaTripHandleTap no dupliquen
    // el HTTP al backend en el mismo tap.
    const char* wallet = viaCardUidToWallet(uid);
    const bool hasPendingDebt = (wallet != nullptr) ? checkPendingDebt(wallet, uid) : false;

    TripEvent ev;
    viaTripHandleTap(uid, g_currentZone, millis(), hasPendingDebt, ev);
    handleTripEvent(ev);
  }
}
