#include "via_geo.h"

#include <math.h>

namespace {
/** @brief Radio medio de la Tierra en metros (IUGG). */
const double EARTH_RADIUS_M = 6371000.0;
const double DEG_TO_RAD = 3.14159265358979323846 / 180.0;
} // namespace

double viaHaversineMeters(const GeoPoint& a, const GeoPoint& b) {
    const double lat1 = a.lat * DEG_TO_RAD;
    const double lat2 = b.lat * DEG_TO_RAD;
    const double dLat = (b.lat - a.lat) * DEG_TO_RAD;
    const double dLon = (b.lon - a.lon) * DEG_TO_RAD;

    const double sinDLat = sin(dLat / 2.0);
    const double sinDLon = sin(dLon / 2.0);

    double h = sinDLat * sinDLat + cos(lat1) * cos(lat2) * sinDLon * sinDLon;
    if (h > 1.0) {
        h = 1.0; // Blindaje contra error de redondeo: asin(x>1) es NaN.
    }

    return 2.0 * EARTH_RADIUS_M * asin(sqrt(h));
}
