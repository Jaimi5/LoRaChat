#pragma once

#include <Arduino.h>

#include "config.h"
#include "message/messageService.h"
#include "nodeCommandService.h"
#include "nodeRole.h"
#include "sleepMode.h"

/**
 * @brief Node-level settings stored in NVS: the role (gateway or sensor) and the sleep settings.
 *
 * The role decides at boot whether WiFi and MQTT run and whether the node is the LoRaMesher
 * network manager. The sleep mode decides how a sensor's MCU sleeps in the SLEEP slots; the sleep
 * fraction is the minimum share of the superframe the network sleeps, set by the network manager.
 */
/** Errors of /role.set, /sleep.set and /sleep.fraction. */
constexpr uint8_t NODE_ERR_VERIFYING = 128;
constexpr uint8_t NODE_ERR_STORE = 129;
constexpr uint8_t NODE_ERR_RESTART = 130;

class NodeService : public MessageService {
public:
    static NodeService& getInstance() {
        static NodeService instance;
        return instance;
    }

    /**
     * Loads the role and the sleep settings from NVS, or picks the default role for @p address.
     * NVS must be ready.
     */
    void init(uint16_t address);

    NodeRole role() const { return role_; }

    bool isGateway() const { return role_ == NodeRole::GATEWAY; }

    /** @return the role and whether it is stored or the default. */
    String describeRole() const;

    /**
     * @brief Stores the role named in @p text and restarts the node to apply it.
     * @return the reply to the command.
     */
    CommandReply setRole(const String& text);

    SleepMode sleepMode() const { return sleepMode_; }

    /** @return the stored minimum sleep fraction in percent, or -1 if none is stored. */
    int sleepFractionPercent() const { return sleepFraction_; }

    /** @return the sleep mode and sleep fraction, each marked stored or default. */
    String describeSleep() const;

    /**
     * @brief Stores the sleep mode named in @p text and restarts the node to apply it.
     * @return the reply to the command.
     */
    CommandReply setSleepMode(const String& text);

    /**
     * @brief Stores the minimum sleep fraction (whole percent, 0 to 90) and restarts the node.
     * @return the reply to the command.
     */
    CommandReply setSleepFraction(const String& text);

private:
    NodeService() : MessageService(NodeApp, "Node") { commandService = &commands_; }

    NodeCommandService commands_;
    /**
     * Stores @p value under @p key and restarts the node once the reply has left.
     * @return the reply, or an error.
     */
    CommandReply storeAndRestart(const char* key, uint8_t value, const String& done);

    NodeRole role_ = NodeRole::SENSOR;
    bool stored_ = false;
    SleepMode sleepMode_ = LORA_DEFAULT_SLEEP_MODE;
    bool sleepModeStored_ = false;
    int sleepFraction_ = -1;
};
