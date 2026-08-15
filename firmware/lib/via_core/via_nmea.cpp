#include "via_nmea.h"

#include <stdlib.h>
#include <string.h>

namespace {

/** @brief Cantidad maxima de campos que se indexan de una sentencia (GPGGA usa 15). */
const int MAX_FIELDS = 20;

/**
 * @brief Valida el checksum `*HH` y devuelve el largo del cuerpo (entre '$' y '*').
 * @param sentence Sentencia completa.
 * @param bodyLenOut [out] Largo del cuerpo si el checksum es correcto.
 * @return true si la sentencia tiene forma valida y el XOR cuadra.
 */
bool validateChecksum(const char* sentence, size_t& bodyLenOut) {
    if (sentence == nullptr || sentence[0] != '$') {
        return false;
    }

    const char* star = strchr(sentence, '*');
    if (star == nullptr || strlen(star) < 3) {
        return false; // Falta el '*HH'.
    }

    uint8_t computed = 0;
    for (const char* p = sentence + 1; p < star; ++p) {
        computed ^= static_cast<uint8_t>(*p);
    }

    char expectedHex[3] = {star[1], star[2], '\0'};
    char* end = nullptr;
    const unsigned long expected = strtoul(expectedHex, &end, 16);
    if (end != expectedHex + 2) {
        return false; // Los dos caracteres despues del '*' no eran hex.
    }

    if (computed != static_cast<uint8_t>(expected)) {
        return false;
    }

    bodyLenOut = static_cast<size_t>(star - (sentence + 1));
    return true;
}

/**
 * @brief Parte el cuerpo de la sentencia en campos separados por coma.
 * @param body Cuerpo mutable (se le escriben '\0' en cada coma).
 * @param fields [out] Punteros al inicio de cada campo.
 * @return Cantidad de campos encontrados.
 */
int splitFields(char* body, const char* fields[MAX_FIELDS]) {
    int count = 0;
    fields[count++] = body;

    for (char* p = body; *p != '\0' && count < MAX_FIELDS; ++p) {
        if (*p == ',') {
            *p = '\0';
            fields[count++] = p + 1;
        }
    }

    return count;
}

/** @brief Ultimo conteo de satelites visto en un GPGGA. Ver viaNmeaApplySatelliteMemory(). */
uint8_t g_lastSatellites = 0;

} // namespace

void viaNmeaApplySatelliteMemory(GpsFix& fix) {
    if (fix.satellites > 0) {
        g_lastSatellites = fix.satellites;
    } else {
        fix.satellites = g_lastSatellites;
    }
}

bool viaNmeaCoordToDegrees(const char* field, char hemisphere, double& out) {
    if (field == nullptr || *field == '\0') {
        return false;
    }

    const char* dot = strchr(field, '.');
    if (dot == nullptr || dot - field < 3) {
        return false; // Se esperan al menos "dmm." — sin eso no hay grados que separar.
    }

    // El formato NMEA es ddmm.mmmm / dddmm.mmmm: los minutos son SIEMPRE los dos digitos justo
    // antes del punto, y todo lo que este a la izquierda son los grados (2 digitos para latitud,
    // 3 para longitud). Por eso se corta relativo al punto y no por un ancho fijo.
    const size_t degreeDigits = static_cast<size_t>(dot - field) - 2;

    char degreeBuf[8];
    if (degreeDigits >= sizeof(degreeBuf)) {
        return false;
    }
    memcpy(degreeBuf, field, degreeDigits);
    degreeBuf[degreeDigits] = '\0';

    const double degrees = atof(degreeBuf);
    const double minutes = atof(field + degreeDigits);

    double value = degrees + minutes / 60.0;
    if (hemisphere == 'S' || hemisphere == 'W') {
        value = -value;
    } else if (hemisphere != 'N' && hemisphere != 'E') {
        return false;
    }

    out = value;
    return true;
}

bool viaNmeaParse(const char* sentence, GpsFix& out) {
    out.valid = false;
    out.satellites = 0;
    out.utc[0] = '\0';

    size_t bodyLen = 0;
    if (!validateChecksum(sentence, bodyLen)) {
        return false;
    }

    // Se copia el cuerpo a un buffer local porque splitFields() escribe '\0' sobre las comas y la
    // sentencia de entrada es const (en el build real viene del buffer del UART, que se reutiliza).
    char body[120];
    if (bodyLen >= sizeof(body)) {
        return false;
    }
    memcpy(body, sentence + 1, bodyLen);
    body[bodyLen] = '\0';

    const char* fields[MAX_FIELDS] = {nullptr};
    const int fieldCount = splitFields(body, fields);
    if (fieldCount < 1) {
        return false;
    }

    const char* type = fields[0];

    // Se comparan solo los ultimos 3 caracteres del identificador ("RMC"/"GGA") para aceptar
    // cualquier prefijo de constelacion: GP=GPS, GN=multi-GNSS, GL=GLONASS, BD/GB=BeiDou. Un
    // NEO-8M en Bogota emite GN* cuando tiene fix mixto GPS+GLONASS, no GP*.
    const size_t typeLen = strlen(type);
    if (typeLen < 3) {
        return false;
    }
    const char* talker = type + (typeLen - 3);

    if (strcmp(talker, "RMC") == 0) {
        // $xxRMC,hhmmss.ss,A,lat,N,lon,W,vel,rumbo,ddmmyy,...
        if (fieldCount < 7) {
            return false;
        }
        if (fields[2][0] != 'A') {
            return false; // 'V' = void: el modulo aun no tiene fix.
        }
        if (!viaNmeaCoordToDegrees(fields[3], fields[4][0], out.pos.lat)) {
            return false;
        }
        if (!viaNmeaCoordToDegrees(fields[5], fields[6][0], out.pos.lon)) {
            return false;
        }
    } else if (strcmp(talker, "GGA") == 0) {
        // $xxGGA,hhmmss.ss,lat,N,lon,W,calidad,satelites,hdop,altitud,...
        if (fieldCount < 8) {
            return false;
        }
        if (fields[6][0] == '0' || fields[6][0] == '\0') {
            return false; // Calidad 0 = sin fix.
        }
        if (!viaNmeaCoordToDegrees(fields[2], fields[3][0], out.pos.lat)) {
            return false;
        }
        if (!viaNmeaCoordToDegrees(fields[4], fields[5][0], out.pos.lon)) {
            return false;
        }
        out.satellites = static_cast<uint8_t>(atoi(fields[7]));
    } else {
        return false; // Sentencia que no nos interesa (GSV, GSA, VTG...).
    }

    const size_t utcLen = strlen(fields[1]);
    if (utcLen > 0 && utcLen < sizeof(out.utc)) {
        memcpy(out.utc, fields[1], utcLen + 1);
    }

    out.valid = true;
    return true;
}
