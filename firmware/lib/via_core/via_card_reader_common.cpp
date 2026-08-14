/**
 * @file via_card_reader_common.cpp
 * @brief Parte de via_card_reader.h que es identica en el build real y en el simulado.
 */
#include "via_card_reader.h"

#include <stdio.h>

const char* viaCardUidToHex(const CardUid& uid, char* buf, size_t bufLen) {
    if (buf == nullptr || bufLen == 0) {
        return "";
    }

    size_t written = 0;
    for (uint8_t i = 0; i < uid.length && i < VIA_CARD_UID_MAX_LEN; ++i) {
        // 3 chars por byte ("XX:") + el '\0' final.
        if (written + 4 > bufLen) {
            break;
        }
        const char* format = (i == 0) ? "%02X" : ":%02X";
        const int n = snprintf(buf + written, bufLen - written, format, uid.bytes[i]);
        if (n <= 0) {
            break;
        }
        written += static_cast<size_t>(n);
    }

    buf[written < bufLen ? written : bufLen - 1] = '\0';
    return buf;
}
