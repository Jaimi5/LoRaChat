#include "nodeStatus.h"

#include <cmath>
#include <vector>

#include "config.h"
#include "loramesh/loraMeshService.h"
#include "mqtt/mqttService.h"
#include "wifi/wifiServerService.h"

void fillNodeStatus(StatusSnapshot& snapshot, bool gateway) {
    LoRaMeshService& mesh = LoRaMeshService::getInstance();

    snapshot.gateway = gateway;

    MeshStatus status = mesh.getMeshStatus();
    snapshot.meshState = status.state;
    snapshot.syncKnown = status.synchronized;
    snapshot.connectedNodes = status.connectedNodes;

    std::vector<loramesher::RouteEntry> routes = mesh.getRoutingTableEntries();
    uint32_t heardAgeMs = 0;
    if (mesh.getLastHeardAgeMs(routes, heardAgeMs)) statusNoteHeard(snapshot, heardAgeMs / 1000);

    snapshot.hasRoute = !gateway && mesh.getGatewayRoute(snapshot.nextHop, snapshot.gatewayHops);
    for (const auto& route : routes) {
        // The mesh keeps signal readings of direct neighbours only.
        if (!route.is_valid || route.destination != route.next_hop) continue;
        StatusNeighbour neighbour;
        neighbour.address = route.destination;
        neighbour.signalKnown = route.last_rssi != 0.0F;
        neighbour.rssiDbm = static_cast<int16_t>(lroundf(route.last_rssi));
        neighbour.snrDb = route.last_snr;
        neighbour.ageSeconds = route.last_seen_ms / 1000;
        statusAddNeighbour(snapshot, neighbour);
        if (snapshot.hasRoute && route.destination == snapshot.nextHop) {
            snapshot.nextHopSnrKnown = neighbour.signalKnown;
            snapshot.nextHopSnrDb = neighbour.snrDb;
        }
    }

    if (gateway) {
#ifdef WIFI_ENABLED
        int8_t rssi = 0;
        snapshot.wifiConnected = WiFiServerService::getInstance().getRssi(rssi);
        snapshot.wifiRssiDbm = rssi;
#endif
#ifdef MQTT_ENABLED
        snapshot.mqttConnected = MqttService::getInstance().isDeviceConnected();
#endif
    }
}
