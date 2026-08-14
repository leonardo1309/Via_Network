#include "via_zones.h"

const ZoneRef VIA_ZONES[] = {
    {1, "Portal Norte", {4.7538, -74.0453}}, // Bogota
    {2, "Chia",         {4.8588, -74.0587}},
    {3, "Cajica",       {4.9175, -74.0248}},
    {4, "Tabio",        {4.9158, -74.0983}}, // destino final
};

const size_t VIA_ZONE_COUNT = sizeof(VIA_ZONES) / sizeof(VIA_ZONES[0]);

const ZoneRef* viaZoneAt(const GeoPoint& p, double radiusM) {
    const ZoneRef* best = nullptr;
    double bestDistance = radiusM;

    for (size_t i = 0; i < VIA_ZONE_COUNT; ++i) {
        const double d = viaHaversineMeters(p, VIA_ZONES[i].center);
        if (d <= bestDistance) {
            bestDistance = d;
            best = &VIA_ZONES[i];
        }
    }

    return best;
}

uint8_t viaZoneIdAt(const GeoPoint& p, double radiusM) {
    const ZoneRef* zone = viaZoneAt(p, radiusM);
    return zone != nullptr ? zone->id : VIA_ZONE_UNKNOWN;
}

const char* viaZoneName(uint8_t zoneId) {
    for (size_t i = 0; i < VIA_ZONE_COUNT; ++i) {
        if (VIA_ZONES[i].id == zoneId) {
            return VIA_ZONES[i].name;
        }
    }
    return "desconocida";
}
