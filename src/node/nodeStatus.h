#pragma once

#include "statusScreen.h"

/**
 * @brief Fills the mesh part of @p snapshot: mesh state, the last time the node heard the mesh,
 *        the route to the gateway and the direct neighbours. On a gateway also WiFi and MQTT.
 *        Any task may call it.
 * @param gateway the node is a gateway.
 */
void fillNodeStatus(StatusSnapshot& snapshot, bool gateway);
