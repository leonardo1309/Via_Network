/**
 * @file via_pins.h
 * @brief Pines del ESP32 usados por los perifericos del validador.
 *
 * @note Centralizados aqui para que la migracion a ESP32-S3 (ver la nota de hardware del proyecto)
 * sea un solo archivo y no una caceria de #define por todo el codigo. Los archivos *_sim.cpp no
 * incluyen este header: la simulacion no tiene pines.
 */
#ifndef VIA_PINS_H
#define VIA_PINS_H

// ---- Lector NFC PN532 (I2C) ----
#define VIA_PIN_I2C_SDA 21
#define VIA_PIN_I2C_SCL 22

// ---- Modulo GPS (UART2) ----
// Ojo con el cruce: el TX del GPS va al RX del ESP32 y viceversa.
#define VIA_PIN_GPS_RX 16 ///< RX del ESP32  <- TX del modulo GPS.
#define VIA_PIN_GPS_TX 17 ///< TX del ESP32  -> RX del modulo GPS.
#define VIA_GPS_UART_NUM 2
#define VIA_GPS_BAUD 9600 ///< Baudrate de fabrica de los NEO-6M/NEO-8M.

// ---- LED de estado ----
#define VIA_PIN_LED 2

#endif // VIA_PINS_H
