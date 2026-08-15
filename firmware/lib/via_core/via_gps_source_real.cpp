/**
 * @file via_gps_source_real.cpp
 * @brief Implementacion REAL de via_gps_source.h — modulo GPS NEO-6M/NEO-8M por UART2.
 *
 * Se compila solo cuando VIA_SIMULATED_GPS = 0. La implementacion simulada esta en
 * via_gps_source_sim.cpp y expone exactamente las mismas funciones.
 *
 * @note Este archivo es el UNICO del proyecto que habla con el UART del GPS.
 */
#include "via_gps_source.h"

#if !VIA_SIMULATED_GPS

#include <Arduino.h>

#include "via_pins.h"

namespace {

HardwareSerial g_gpsSerial(VIA_GPS_UART_NUM);

/** @brief Buffer de la sentencia que se esta armando caracter a caracter. */
char g_line[120];
size_t g_lineLen = 0;

} // namespace

bool viaGpsBegin() {
    g_gpsSerial.begin(VIA_GPS_BAUD, SERIAL_8N1, VIA_PIN_GPS_RX, VIA_PIN_GPS_TX);
    g_lineLen = 0;
    return true;
}

bool viaGpsReadFix(GpsFix& out) {
    // Se drena lo que haya en el buffer del UART sin bloquear. El modulo emite a 9600 baudios de
    // forma continua; si no se vacia en cada vuelta del loop, el buffer se llena y se pierden
    // sentencias completas (lo que se ve como saltos de posicion).
    while (g_gpsSerial.available() > 0) {
        const char c = static_cast<char>(g_gpsSerial.read());

        if (c == '\r') {
            continue;
        }

        if (c == '\n') {
            g_line[g_lineLen] = '\0';
            const size_t len = g_lineLen;
            g_lineLen = 0;

            if (len > 0 && viaNmeaParse(g_line, out)) {
                // El modulo alterna GPGGA (trae satelites) y GPRMC (no los trae): se rellena el
                // conteo con el ultimo conocido para que el consumidor no vea 0 intermitente.
                viaNmeaApplySatelliteMemory(out);
                return true;
            }
            continue;
        }

        if (c == '$') {
            g_lineLen = 0; // Un '$' siempre arranca sentencia nueva: descarta lo que hubiera a medias.
        }

        if (g_lineLen + 1 < sizeof(g_line)) {
            g_line[g_lineLen++] = c;
        } else {
            g_lineLen = 0; // Linea mas larga que el buffer: corrupta, se descarta entera.
        }
    }

    return false;
}

#endif // !VIA_SIMULATED_GPS
