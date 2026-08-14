/**
 * @file via_geo.h
 * @brief Tipos y utilidades geograficas basicas. Codigo portable (sin Arduino), testeable en PC.
 */
#ifndef VIA_GEO_H
#define VIA_GEO_H

/** @brief Un punto geografico en grados decimales (WGS84, el sistema que reporta el GPS). */
struct GeoPoint {
    double lat; ///< Latitud en grados decimales. Positiva = norte.
    double lon; ///< Longitud en grados decimales. Positiva = este (Colombia siempre negativa).
};

/**
 * @brief Distancia sobre la superficie terrestre entre dos puntos (formula del haversine).
 * @dev Se usa haversine y no una aproximacion plana porque el error de la aproximacion plana crece
 * con la distancia, y el corredor Bogota-Tabio tiene ~19 km de punta a punta. A esta escala el
 * haversine sobre una esfera de radio medio es exacto a menos de un metro, mas que suficiente para
 * decidir si el bus esta dentro de una geocerca de 2.5 km.
 * @param a Primer punto.
 * @param b Segundo punto.
 * @return Distancia en metros.
 */
double viaHaversineMeters(const GeoPoint& a, const GeoPoint& b);

#endif // VIA_GEO_H
