#include "loraMeshService.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"

#ifdef LM_HAS_MEMBER_SLEEP
#if CONFIG_IDF_TARGET_ESP32
#include "esp32/rtc.h"
#elif CONFIG_IDF_TARGET_ESP32S2
#include "esp32s2/rtc.h"
#elif CONFIG_IDF_TARGET_ESP32S3
#include "esp32s3/rtc.h"
#elif CONFIG_IDF_TARGET_ESP32C3
#include "esp32c3/rtc.h"
#endif
#endif

static const char* LMS_TAG = "LoRaMeshService";

#ifdef LM_HAS_MEMBER_SLEEP
// Sleep counters for the HEALTH line, in RTC memory so they add up across deep
// sleeps. A deep sleep is booked on the next boot (onBoot), because the library
// can still call it off after the prepare-sleep callback allowed it.
struct SleepStats {
    uint32_t magic;
    uint32_t light_n;
    uint32_t light_ms;
    uint32_t deep_n;
    uint32_t deep_ms;
    uint32_t deep_pending;     // the callback allowed a deep sleep
    uint32_t deep_planned_ms;  // its planned duration
};
static constexpr uint32_t kSleepStatsMagic = 0x534C5031;  // "SLP1"
RTC_DATA_ATTR static SleepStats s_sleepStats;
#endif

// #define LORA_CS 18    // SPI Chip Select (NSS)
// #define LORA_RST 23   // Radio Reset pin
// #define LORA_IRQ 26   // DIO0 - Primary interrupt
// #define LORA_IO1 33   // DIO1 - Secondary interrupt


#ifdef USE_LORAMESHER_V2
// ============================================================
// LoRaMesher v2 (Builder pattern, callback-based)
// ============================================================

void LoRaMeshService::initLoraMesherService() {
#ifdef LORA_ENABLED
    loramesher::PinConfig pinConfig(LORA_CS, LORA_RST, LORA_IRQ, LORA_IO1, LORA_SCK, LORA_MISO,
                                    LORA_MOSI);

    // Step 2: Configure radio parameters
    loramesher::RadioConfig radioConfig(LORA_RADIO_TYPE, LORA_FREQUENCY, LORA_SPREADING_FACTOR,
                                        LORA_BANDWIDTH, LORA_CODING_RATE, LORA_POWER,
                                        LORA_SYNC_WORD, LORA_CRC, LORA_PREAMBLE_LENGTH);

    // #ifdef LORA_MODULE_SX1276
    //     loramesher::RadioConfig radioConfig(loramesher::RadioType::kSx1276);
    // #elif defined(LORA_MODULE_SX1278)
    //     loramesher::RadioConfig radioConfig(loramesher::RadioType::kSx1278);
    // #else
    //     loramesher::RadioConfig radioConfig(loramesher::RadioType::kSx1276);
    // #endif

    loramesher::LoRaMeshProtocolConfig meshConfig;

    loramesher::AddressType my_address = loramesher::LoraMesher::GenerateAddressFromHardware();

#if defined(LORA_MANAGER_ID) && (LORA_MANAGER_ID != 0)
    // Pin the Network Manager: that node creates the network, every other node only
    // joins. LORA_MANAGER_ID 0 leaves all nodes on the library default (AUTO), so a
    // lost manager is replaced by election.
    if (my_address == LORA_MANAGER_ID) {
        meshConfig.setNodeRole(loramesher::NodeRole::NETWORK_MANAGER);
    } else {
        meshConfig.setNodeRole(loramesher::NodeRole::NODE_ONLY);
    }
#endif

    meshConfig.setTargetDutyCycle(LORA_DUTY_CYCLE);
    meshConfig.setMaxPacketSize(LORA_MAX_PACKET_SIZE);
    meshConfig.setMinSleepFraction(LORA_MIN_SLEEP_FRACTION);
    meshConfig.setDefaultDataSlots(LORA_DEFAULT_DATA_SLOTS);
    meshConfig.setMaxNetworkNodes(LORA_MAX_NETWORK_NODES);
    meshConfig.setMaxDataSlots(LORA_MAX_DATA_SLOTS);

    loramesher::LoraMesher::Builder builder;
    builder.withRadioConfig(radioConfig).withPinConfig(pinConfig).withLoRaMeshProtocol(meshConfig);

#ifdef LM_HAS_MEMBER_SLEEP
#if defined(LORA_MANAGER_ID) && (LORA_MANAGER_ID != 0)
    [[maybe_unused]] const bool pinnedManager = my_address == LORA_MANAGER_ID;
#else
    [[maybe_unused]] const bool pinnedManager = false;
#endif
    // The Network Manager stays awake: it gets no sleep callbacks (the MCU only
    // sleeps with one) and no deep-sleep policy (the library rejects it).
#if SIM_SLEEP_MODE >= 1
    if (!pinnedManager) {
        builder
            .withPrepareSleepCallback([](const loramesher::power::SleepContext& ctx) {
                return LoRaMeshService::getInstance().onPrepareSleep(ctx);
            })
            .withWakeUpCallback([](loramesher::power::PowerState previous) {
                LoRaMeshService::getInstance().onWakeUp(previous);
            });
    }
#endif
#if SIM_SLEEP_MODE == 2
    if (!pinnedManager) {
        // Sleep-clock drift allowances stay on the library defaults
        loramesher::power::DeepSleepPolicy policy;
        policy.enabled = true;
        policy.min_sleep_ms = LORA_DEEP_SLEEP_MIN_MS;
        policy.boot_time_ms = LORA_DEEP_SLEEP_BOOT_MS;
        builder.withStateStore(std::make_shared<loramesher::storage::RtcStateStore>())
            .withDeepSleep(policy);
    }
#endif
#if SIM_STOPSTART == 2
    // Kept in RAM across Stop()/Start(), so Start() resumes instead of rejoining
    builder.withStateStore(std::make_shared<loramesher::storage::MemoryStateStore>());
#endif
#endif  // LM_HAS_MEMBER_SLEEP

    mesher_ = builder.Build();

    radioInfo_ = "SF=" + String((unsigned)LORA_SPREADING_FACTOR) + " BW=" +
                 String((float)LORA_BANDWIDTH, 1) + " pow=" + String((int)LORA_POWER) +
                 " maxPkt=" + String((unsigned)LORA_MAX_PACKET_SIZE);

    loraReceiveQueue_ = xQueueCreate(10, sizeof(LoRaQueueMessage*));

#ifdef LM_HAS_RECEIVED_DATA
    // 2.0.0: the extended callback reports the destination, so group traffic can
    // be told apart from unicast. Only this one is registered (both would fire).
    mesher_->SetDataCallbackEx([](const loramesher::ReceivedData& msg) {
        LoRaMeshService::getInstance().handleReceived(msg.source, msg.dest, msg.payload.data(),
                                                      msg.payload.size());
    });
#else
    mesher_->SetDataCallback([](loramesher::AddressType source, const std::vector<uint8_t>& data) {
        auto& svc = LoRaMeshService::getInstance();
        svc.handleReceived(source, svc.getLocalAddress(), data.data(), data.size());
    });
#endif

    mesher_->SetDeliveryCallback([](const loramesher::LoraMesher::DeliveryResult& result) {
        LoRaMeshService::getInstance().onDelivery(result);
    });

    heap_caps_check_integrity_all(true);
    auto result = mesher_->Start();
    ESP_LOGI(LMS_TAG, "BOOT_READY node=0x%04X app_ms=%lu", getLocalAddress(),
             (unsigned long)millis());
    heap_caps_check_integrity_all(true);
    if (result) {
        ESP_LOGI(LMS_TAG, "LoraMesher v2 initialized");
        logBootConfig();
        createReceiveTask();
#if SIM_GROUP != 0
        if (!mesher_->JoinGroup(SIM_GROUP_ADDR)) {
            ESP_LOGE(LMS_TAG, "JoinGroup(0x%04X) failed", SIM_GROUP_ADDR);
        } else {
            ESP_LOGI(LMS_TAG, "Joined group 0x%04X", SIM_GROUP_ADDR);
        }
#endif
        xTaskCreate(diagLoop, "LMS_Diag", 4096, nullptr, 1, &diagTask_Handle);
    } else {
        ESP_LOGE(LMS_TAG, "LoraMesher v2 Start failed");
    }
#endif
}

void LoRaMeshService::handleReceived(loramesher::AddressType source,
                                     loramesher::AddressType dest, const uint8_t* data,
                                     size_t len) {
    ESP_LOGV(LMS_TAG, "v2 data callback from %04X to %04X, size=%d", source, dest, len);

    if (len < sizeof(LoRaMeshMessage)) {
        ESP_LOGW(LMS_TAG, "Received packet too small");
        return;
    }

    const LoRaMeshMessage* lmMsg = reinterpret_cast<const LoRaMeshMessage*>(data);

    // Group range [0x8000, 0xFFFE]; 0xFFFF is broadcast and keeps the old path.
    if (dest >= 0x8000 && dest <= 0xFFFE) {
        ESP_LOGI(LMS_TAG, "GROUP_RX src=0x%04X grp=0x%04X seq=%u", source, dest,
                 (unsigned)lmMsg->messageId);
        return;
    }

    uint32_t payloadSize = len - sizeof(LoRaMeshMessage);
    DataMessage* dm = (DataMessage*)pvPortMalloc(sizeof(DataMessage) + payloadSize);
    if (!dm) return;

    dm->appPortDst = lmMsg->appPortDst;
    dm->appPortSrc = lmMsg->appPortSrc;
    dm->messageId = lmMsg->messageId;
    dm->addrSrc = source;
    dm->addrDst = getLocalAddress();
    dm->messageSize = payloadSize;
    memcpy(dm->message, lmMsg->dataMessage, payloadSize);

    auto* qMsg = new LoRaQueueMessage{source, dm};
    if (xQueueSend(loraReceiveQueue_, &qMsg, 0) != pdTRUE) {
        vPortFree(dm);
        delete qMsg;
        ESP_LOGW(LMS_TAG, "Receive queue full, dropping packet");
    }
}

void LoRaMeshService::trackMessage(uint64_t key, uint32_t appSeq, bool group) {
    portENTER_CRITICAL(&trackedMux_);
    size_t slot = kMaxTracked;
    for (size_t i = 0; i < kMaxTracked; i++) {
        if (!tracked_[i].used) {
            slot = i;
            break;
        }
    }
    if (slot == kMaxTracked) {
        // Full: overwrite round-robin (the library tracks at most 8 at a time).
        slot = trackedNext_;
        trackedNext_ = (trackedNext_ + 1) % kMaxTracked;
    }
    tracked_[slot] = {key, appSeq, group, true};
    portEXIT_CRITICAL(&trackedMux_);
}

bool LoRaMeshService::findTracked(uint64_t key, bool remove, uint32_t* appSeq, bool* group) {
    bool found = false;
    portENTER_CRITICAL(&trackedMux_);
    for (size_t i = 0; i < kMaxTracked; i++) {
        if (tracked_[i].used && tracked_[i].key == key) {
            *appSeq = tracked_[i].appSeq;
            *group = tracked_[i].group;
            if (remove)
                tracked_[i].used = false;
            found = true;
            break;
        }
    }
    portEXIT_CRITICAL(&trackedMux_);
    return found;
}

void LoRaMeshService::onDelivery(const loramesher::LoraMesher::DeliveryResult& result) {
    using Outcome = loramesher::protocols::reliability::Outcome;
    const uint64_t key = static_cast<uint64_t>(result.id.value());
    const bool final = result.outcome != Outcome::Delivered;
    uint32_t appSeq = 0;
    bool group = false;
    // A group send reports Delivered once per acknowledging member, then
    // GroupWindowClosed; only the final outcome releases the entry.
    if (!findTracked(key, final, &appSeq, &group)) {
        ESP_LOGW(LMS_TAG, "Delivery outcome %d for untracked message seq=%u",
                 (int)result.outcome, (unsigned)result.id.seq);
        return;
    }

    const uint16_t local = getLocalAddress();
    switch (result.outcome) {
        case Outcome::Delivered:
            if (group) {
                ESP_LOGI(LMS_TAG, "GROUP_ACK src=0x%04X grp=0x%04X seq=%u by=0x%04X rtt=%u", local,
                         SIM_GROUP_ADDR, (unsigned)appSeq, result.by, (unsigned)result.rtt_ms);
            } else {
                ESP_LOGI(LMS_TAG, "APP_ACK src=0x%04X seq=%u rtt=%u by=0x%04X", local,
                         (unsigned)appSeq, (unsigned)result.rtt_ms, result.by);
            }
            break;
        case Outcome::GroupWindowClosed:
            ESP_LOGI(LMS_TAG, "GROUP_WIN src=0x%04X grp=0x%04X seq=%u acks=%u", local,
                     SIM_GROUP_ADDR, (unsigned)appSeq, (unsigned)result.ack_count);
            break;
        case Outcome::Failed:
        default:
            if (group) {
                ESP_LOGI(LMS_TAG, "GROUP_WIN src=0x%04X grp=0x%04X seq=%u acks=%u", local,
                         SIM_GROUP_ADDR, (unsigned)appSeq, (unsigned)result.ack_count);
            } else {
                ESP_LOGI(LMS_TAG, "APP_FAIL src=0x%04X seq=%u reason=failed", local,
                         (unsigned)appSeq);
            }
            break;
    }
}

bool LoRaMeshService::isJoined() {
    if (!mesher_)
        return false;
    const int state = static_cast<int>(mesher_->GetNetworkStatus().current_state);
    return state == 3 || state == 4;  // NORMAL_OPERATION / NETWORK_MANAGER
}

bool LoRaMeshService::sendGroup(DataMessage* message) {
    if (!mesher_)
        return false;

    LoRaMeshMessage* loraMeshMessage = createLoRaMeshMessage(message);
    if (!loraMeshMessage)
        return false;

    const size_t totalSize = sizeof(LoRaMeshMessage) + message->messageSize;
    const uint16_t local = getLocalAddress();
    ESP_LOGI(LMS_TAG, "GROUP_TX src=0x%04X grp=0x%04X seq=%u size=%u", local, SIM_GROUP_ADDR,
             (unsigned)message->messageId, (unsigned)totalSize);

    loramesher::GroupSendOptions options;
    options.request_acks = true;
    options.window_ms = SIM_GROUP_WINDOW_MS;
    auto id = mesher_->SendGroup(
        SIM_GROUP_ADDR,
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(loraMeshMessage), totalSize),
        options);
    vPortFree(loraMeshMessage);

    if (id.source == 0) {
        ESP_LOGI(LMS_TAG, "GROUP_WIN src=0x%04X grp=0x%04X seq=%u acks=0", local, SIM_GROUP_ADDR,
                 (unsigned)message->messageId);
        ESP_LOGW(LMS_TAG, "SendGroup rejected");
        return false;
    }
    trackMessage(static_cast<uint64_t>(id.value()), message->messageId, true);
    return true;
}

void LoRaMeshService::logHealth(int role, int state) {
    uint32_t lslN = 0, lslMs = 0, dslN = 0, dslMs = 0;
#ifdef LM_HAS_MEMBER_SLEEP
    lslN = s_sleepStats.light_n;
    lslMs = s_sleepStats.light_ms;
    dslN = s_sleepStats.deep_n;
    dslMs = s_sleepStats.deep_ms;
#endif
    ESP_LOGI(LMS_TAG,
             "HEALTH node=0x%04X heap=%u minheap=%u role=%d state=%d lsl_n=%u lsl_ms=%u dsl_n=%u "
             "dsl_ms=%u boot_reason=%d",
             getLocalAddress(), (unsigned)esp_get_free_heap_size(),
             (unsigned)esp_get_minimum_free_heap_size(), role, state, (unsigned)lslN,
             (unsigned)lslMs, (unsigned)dslN, (unsigned)dslMs, (int)esp_reset_reason());
}

#ifdef LM_HAS_MEMBER_SLEEP
loramesher::power::SleepResult LoRaMeshService::onPrepareSleep(
    const loramesher::power::SleepContext& ctx) {
    // Runs on the protocol task: no calls back into the mesher, no blocking.
    // An elected Network Manager (LORA_MANAGER_ID 0) stays awake like a pinned one.
    if (cachedState_ == 4) {
        return loramesher::power::SleepResult{false};
    }
    if (ctx.requested_state == loramesher::power::PowerState::DEEP_SLEEP) {
#if SIM_SLEEP_MODE == 2
        if (beforeDeepSleepHook_) {
            beforeDeepSleepHook_();
        }
        s_sleepStats.deep_pending = 1;
        s_sleepStats.deep_planned_ms = ctx.sleep_duration_ms;
        logHealth(cachedRole_, cachedState_);
        ESP_LOGI(LMS_TAG, "SLEEPCB node=0x%04X type=deep planned_ms=%u", getLocalAddress(),
                 (unsigned)ctx.sleep_duration_ms);
        Serial.flush();
        return loramesher::power::SleepResult{true};
#else
        // Light sleep only: the veto makes the library ask again for LIGHT_SLEEP
        return loramesher::power::SleepResult{false};
#endif
    }
    s_sleepStats.deep_pending = 0;
    lightSleepPlannedMs_ = ctx.sleep_duration_ms;
    return loramesher::power::SleepResult{true};
}

void LoRaMeshService::onWakeUp(loramesher::power::PowerState previous) {
    if (previous == loramesher::power::PowerState::LIGHT_SLEEP) {
        s_sleepStats.light_n++;
        s_sleepStats.light_ms += lightSleepPlannedMs_;
    }
}
#endif

void LoRaMeshService::diagLoop(void*) {
    auto& svc = LoRaMeshService::getInstance();
    // HEALTH right after Start() (boot or deep-sleep resume), then every 60 s on
    // the persistent clock
    svc.logHealth((int)svc.mesher_->GetNodeRole(),
                  (int)svc.mesher_->GetNetworkStatus().current_state);
    uint64_t lastHealthUs = persistentTimeUs();
#if SIM_STOPSTART
    uint32_t phaseStartMs = millis();
    bool stopped = false;
#endif
    for (;;) {
        vTaskDelay(1000 / portTICK_PERIOD_MS);
        [[maybe_unused]] const uint32_t now = millis();
        const uint64_t nowUs = persistentTimeUs();
        [[maybe_unused]] const uint16_t local = svc.getLocalAddress();

#if SIM_SLEEP_MODE
        svc.cachedRole_ = (int)svc.mesher_->GetNodeRole();
        svc.cachedState_ = (int)svc.mesher_->GetNetworkStatus().current_state;
#endif

        if (nowUs - lastHealthUs >= 60000000ULL) {
            lastHealthUs = nowUs;
            auto status = svc.mesher_->GetNetworkStatus();
            svc.logHealth((int)svc.mesher_->GetNodeRole(), (int)status.current_state);
        }

#if SIM_STOPSTART
        if (!stopped && now - phaseStartMs >= SIM_STOPSTART_PERIOD_MS) {
            ESP_LOGI(LMS_TAG, "STOPSTART stop node=0x%04X", local);
#if SIM_STOPSTART == 2
            auto saved = svc.mesher_->SaveState();
            if (!saved) {
                ESP_LOGW(LMS_TAG, "SaveState failed: %s", saved.GetErrorMessage().c_str());
            }
#endif
            svc.mesher_->Stop();
            stopped = true;
            phaseStartMs = now;
        } else if (stopped && now - phaseStartMs >= SIM_STOPSTART_OFF_MS) {
            const bool ok = static_cast<bool>(svc.mesher_->Start());
            ESP_LOGI(LMS_TAG, "STOPSTART start node=0x%04X ok=%d", local, ok ? 1 : 0);
            stopped = false;
            phaseStartMs = now;
        }
#endif

#if SIM_NM_FAILOVER_MS > 0
        if (now >= SIM_NM_FAILOVER_MS && now < SIM_NM_FAILOVER_MS + 60000 &&
            static_cast<int>(svc.mesher_->GetNetworkStatus().current_state) == 4) {
            ESP_LOGI(LMS_TAG, "NM_FAILOVER node=0x%04X uptime_ms=%u", local, (unsigned)now);
            vTaskDelay(200 / portTICK_PERIOD_MS);
            esp_restart();
        }
#endif
    }
}

void LoRaMeshService::createReceiveTask() {
    xTaskCreate(loraReceiveLoop, "LoRa_Receive", 8192, nullptr, 2, &loraReceiveTask_Handle);
}

void LoRaMeshService::loraReceiveLoop(void*) {
    auto& svc = LoRaMeshService::getInstance();
    LoRaQueueMessage* qMsg = nullptr;
    for (;;) {
        if (xQueueReceive(svc.loraReceiveQueue_, &qMsg, portMAX_DELAY) == pdTRUE) {
            MessageManager::getInstance().processReceivedMessage(LoRaMeshPort, qMsg->dataMessage);
            vPortFree(qMsg->dataMessage);
            delete qMsg;
            ESP_LOGD(LMS_TAG, "LoRa_Receive stack high water: %u bytes",
                     uxTaskGetStackHighWaterMark(NULL));
        }
    }
}

uint16_t LoRaMeshService::getLocalAddress() {
    return mesher_ ? mesher_->GetNodeAddress()
                   : loramesher::LoraMesher::GenerateAddressFromHardware();
}

String LoRaMeshService::getRoutingTable() {
    String routingTable = "--- Routing Table ---\n";

    if (!mesher_) {
        routingTable += "No mesher";
        return routingTable;
    }

    auto routes = mesher_->GetRoutingTable();
    if (routes.empty()) {
        routingTable += "No routes";
    } else {
        for (const auto& route : routes) {
            routingTable += String(route.destination) + " (hops:" + String(route.hop_count) +
                            " lq:" + String(route.link_quality) +
                            ") - Via: " + String(route.next_hop) + "\n";
        }
    }

    return routingTable;
}

std::vector<uint16_t> LoRaMeshService::getNodeAddresses() {
    std::vector<uint16_t> addresses;

    if (!mesher_)
        return addresses;

    for (const auto& route : mesher_->GetRoutingTable()) {
        if (route.is_valid)
            addresses.push_back(route.destination);
    }

    return addresses;
}

void LoRaMeshService::send(DataMessage* message) {
    if (!mesher_)
        return;

    ESP_LOGV(LMS_TAG, "Heap size send: %d", ESP.getFreeHeap());

    LoRaMeshMessage* loraMeshMessage = createLoRaMeshMessage(message);
    if (!loraMeshMessage)
        return;

    size_t totalSize = sizeof(LoRaMeshMessage) + message->messageSize;
    heap_caps_check_integrity_all(true);
    std::vector<uint8_t> payload(reinterpret_cast<uint8_t*>(loraMeshMessage),
                                 reinterpret_cast<uint8_t*>(loraMeshMessage) + totalSize);

#if SIM_RELIABLE
    if (message->appPortSrc == appPort::SimApp) {
        auto id = mesher_->SendReliable(message->addrDst, payload);
        if (id.source == 0) {
            ESP_LOGI(LMS_TAG, "APP_FAIL src=0x%04X seq=%u reason=rejected", getLocalAddress(),
                     (unsigned)message->messageId);
        } else {
            trackMessage(static_cast<uint64_t>(id.value()), message->messageId, false);
        }
        vPortFree(loraMeshMessage);
        heap_caps_check_integrity_all(true);
        return;
    }
#endif

    auto result = mesher_->Send(message->addrDst, payload);
    if (!result) {
        ESP_LOGW(LMS_TAG, "v2 Send failed");
    }

    vPortFree(loraMeshMessage);
    heap_caps_check_integrity_all(true);
    ESP_LOGV(LMS_TAG, "Heap size send 2: %d", ESP.getFreeHeap());
}

bool LoRaMeshService::sendClosestGateway(DataMessage* message) {
    if (!mesher_)
        return false;

    auto gateway = mesher_->GetClosestGateway();
    if (!gateway.has_value()) {
        ESP_LOGE(LMS_TAG, "No gateway found");
        return false;
    }

    message->addrDst = gateway->destination;
    ESP_LOGI(LMS_TAG, "Sending message to gateway %X", message->addrDst);
    send(message);
    return true;
}

void LoRaMeshService::setGateway() {
    if (mesher_) {
        mesher_->SetNodeCapabilities(loramesher::NodeCapabilities::GATEWAY);
    }
}

void LoRaMeshService::removeGateway() {
    if (mesher_) {
        mesher_->SetNodeCapabilities(loramesher::NodeCapabilities::NONE);
    }
}

bool LoRaMeshService::hasActiveConnections() {
    if (!mesher_)
        return false;

    // TODO: Implement this.
    //  return mesher_->GetPendingTXPackets();
    return false;
}

bool LoRaMeshService::hasActiveSentConnections() {
    // v2 doesn't distinguish sent/received connections
    return hasActiveConnections();
}

bool LoRaMeshService::hasActiveReceivedConnections() {
    // v2 doesn't distinguish sent/received connections
    return hasActiveConnections();
}

size_t LoRaMeshService::queueWaitingSendPacketsLength() {
    // v2 doesn't expose queue sizes directly
    return 0;
}

void LoRaMeshService::standby() {
    if (mesher_) {
        mesher_->Stop();
    }
}

bool LoRaMeshService::hasGateway() {
    if (!mesher_)
        return false;
    return mesher_->GetClosestGateway().has_value();
}

void LoRaMeshService::updateRoutingTable() {
    // v2 routing table is always fresh from GetRoutingTable()
    if (mesher_ && mesher_->GetRoutingTable().empty()) {
        ESP_LOGW(LMS_TAG, "No routes in the routing table");
    }
}

std::vector<loramesher::RouteEntry> LoRaMeshService::getRoutingTableEntries() {
    if (!mesher_)
        return {};
    return mesher_->GetRoutingTable();
}

LoRaMeshMessage* LoRaMeshService::createLoRaMeshMessage(DataMessage* message) {
    LoRaMeshMessage* loraMeshMessage =
        (LoRaMeshMessage*)pvPortMalloc(sizeof(LoRaMeshMessage) + message->messageSize);

    if (loraMeshMessage) {
        loraMeshMessage->appPortDst = message->appPortDst;
        loraMeshMessage->appPortSrc = message->appPortSrc;
        loraMeshMessage->messageId = message->messageId;
        memcpy(loraMeshMessage->dataMessage, message->message, message->messageSize);
    }

    return loraMeshMessage;
}


size_t LoRaMeshService::GetRxQueueSize() const {
    return mesher_->GetRxQueueSize();
}

size_t LoRaMeshService::GetTxQueueSize() const {
    return mesher_->GetTxQueueSize();
}

uint32_t LoRaMeshService::getTimeUntilNextDataSlot(uint32_t guard_time_ms) const {
    if (!mesher_)
        return 0;
    return mesher_->GetTimeUntilNextDataSlot(guard_time_ms);
}

#else
// ============================================================
// LoRaMesher v1 (singleton, task-notification API)
// ============================================================

#if defined(NAYAD_V1) || defined(NAYAD_V1R2) || defined(T_BEAM_LORA_32) || defined(T_BEAM_V10) || \
    defined(T_BEAM_V12)
SPIClass newSPI(HSPI);
#endif

void LoRaMeshService::initLoraMesherService() {
#ifdef LORA_ENABLED
    LoraMesher::LoraMesherConfig config = LoraMesher::LoraMesherConfig();

    config.loraCs = LORA_CS;
    config.loraRst = LORA_RST;
    config.loraIrq = LORA_IRQ;
    config.loraIo1 = LORA_IO1;

    ESP_LOGV(LMS_TAG, "LoraMesher config: CS: %d, RST: %d, IRQ: %d, IO1: %d", config.loraCs,
             config.loraRst, config.loraIrq, config.loraIo1);

#ifdef LORA_MODULE_SX1276
    config.module = LoraMesher::LoraModules::SX1276_MOD;
#elif defined(LORA_MODULE_SX1262)
    config.module = LoraMesher::LoraModules::SX1262_MOD;
#endif

#if defined(NAYAD_V1) || defined(NAYAD_V1R2) || defined(T_BEAM_LORA_32) || defined(T_BEAM_V10) || \
    defined(T_BEAM_V12)
    newSPI.begin(LORA_SCK, LORA_MISO, LORA_MOSI, LORA_CS);
    config.spi = &newSPI;
#endif

    ESP_LOGV(LMS_TAG, "LoraMesher config: Module: %d", config.module);
    ESP_LOGV(LMS_TAG, "LoraMesher config: LORA_SCK: %d, LORA_MISO: %d, LORA_MOSI: %d, LORA_CS: %d",
             LORA_SCK, LORA_MISO, LORA_MOSI, LORA_CS);

    // Apply radio parameters from config.h. Without these the v1 library keeps
    // its LM_* struct defaults (SF7 / 869.9 MHz / 6 dBm / sync 19) and every
    // batch/baseline override is silently ignored — mirror the v2 RadioConfig.
    config.freq = LORA_FREQUENCY;
    config.bw = LORA_BANDWIDTH;
    config.sf = LORA_SPREADING_FACTOR;
    config.cr = LORA_CODING_RATE;
    config.syncWord = LORA_SYNC_WORD;
    config.power = LORA_POWER;
    config.preambleLength = LORA_PREAMBLE_LENGTH;
    config.max_packet_size = LORA_MAX_PACKET_SIZE;

    // Confirmation log of what actually goes into begin(). MUST be ESP_LOGI: the
    // ESP_LOGV lines above are compiled out at CORE_DEBUG_LEVEL=3. Logging the
    // struct fields (not the macros) also flags a future re-break — if the block
    // above is removed, config.sf falls back to LM_LORASF and this prints SF=7.
    ESP_LOGI(LMS_TAG,
             "v1 radio applied: SF=%u freq=%.3f BW=%.1f CR=%u SW=%u pow=%d preLen=%u maxPkt=%u",
             config.sf, config.freq, config.bw, config.cr, config.syncWord, config.power,
             config.preambleLength, (unsigned)config.max_packet_size);

    radioInfo_ = "SF=" + String((unsigned)config.sf) + " BW=" + String(config.bw, 1) +
                 " pow=" + String((int)config.power) + " maxPkt=" + String((unsigned)config.max_packet_size);

    // Initialize LoRaMesher
    radio.begin(config);

    // Create the receive task and add it to the LoRaMesher
    createReceiveMessages();

    // Start LoRaMesher
    radio.start();
    ESP_LOGI(LMS_TAG, "BOOT_READY node=0x%04X app_ms=%lu", getLocalAddress(),
             (unsigned long)millis());
    logBootConfig();

    ESP_LOGV(LMS_TAG, "LoraMesher initialized");
#endif
}

void LoRaMeshService::loopReceivedPackets() {
    // Iterate through all the packets inside the Received User Packets FiFo
    while (radio.getReceivedQueueSize() > 0) {
        ESP_LOGV(LMS_TAG, "LoRaPacket received");
        ESP_LOGV(LMS_TAG, "Queue receiveUserData size: %d", radio.getReceivedQueueSize());
        ESP_LOGV(LMS_TAG, "Heap size receive: %d", ESP.getFreeHeap());

        // Get the first element inside the Received User Packets FiFo
        AppPacket<LoRaMeshMessage>* packet = radio.getNextAppPacket<LoRaMeshMessage>();

        // Create a DataMessage from the received packet
        DataMessage* message = createDataMessage(packet);

        if (message) {
            // Process the packet
            MessageManager::getInstance().processReceivedMessage(LoRaMeshPort, message);

            // Delete the message
            vPortFree(message);
        } else {
            ESP_LOGE(LMS_TAG, "No memory for a received message, dropped");
        }

        // Delete the packet when used. It is very important to call this function to release the
        // memory of the packet.
        radio.deletePacket(packet);
        ESP_LOGV(LMS_TAG, "Heap size receive2: %d", ESP.getFreeHeap());
    }
}

/**
 * @brief Function that process the received packets
 *
 */
void processReceivedPackets(void*) {
    for (;;) {
        ESP_LOGV(LMS_TAG, "Stack space unused after entering the task: %d",
                 uxTaskGetStackHighWaterMark(NULL));

        /* Wait for the notification of processReceivedPackets and enter blocking */
        ulTaskNotifyTake(pdPASS, portMAX_DELAY);
        LoRaMeshService::getInstance().loopReceivedPackets();
    }
}


/**
 * @brief Create a Receive Messages Task and add it to the LoRaMesher
 *
 */
void LoRaMeshService::createReceiveMessages() {
    int res = xTaskCreate(processReceivedPackets, "Receive App Task", 5000, (void*)1, 2,
                          &receiveLoRaMessage_Handle);
    if (res != pdPASS) {
        ESP_LOGE(LMS_TAG, "Receive App Task creation gave error: %d", res);
    }

    radio.setReceiveAppDataTaskHandle(receiveLoRaMessage_Handle);
}

LoRaMeshMessage* LoRaMeshService::createLoRaMeshMessage(DataMessage* message) {
    LoRaMeshMessage* loraMeshMessage =
        (LoRaMeshMessage*)pvPortMalloc(sizeof(LoRaMeshMessage) + message->messageSize);

    if (loraMeshMessage) {
        loraMeshMessage->appPortDst = message->appPortDst;
        loraMeshMessage->appPortSrc = message->appPortSrc;
        loraMeshMessage->messageId = message->messageId;
        memcpy(loraMeshMessage->dataMessage, message->message, message->messageSize);
    }

    return loraMeshMessage;
}

DataMessage* LoRaMeshService::createDataMessage(AppPacket<LoRaMeshMessage>* appPacket) {
    uint32_t dataMessageSize =
        appPacket->payloadSize + sizeof(DataMessage) - sizeof(LoRaMeshMessage);
    uint32_t messageSize = dataMessageSize - sizeof(DataMessage);

    DataMessage* dataMessage = (DataMessage*)pvPortMalloc(dataMessageSize);

    if (dataMessage) {
        LoRaMeshMessage* message = appPacket->payload;

        dataMessage->appPortDst = message->appPortDst;
        dataMessage->appPortSrc = message->appPortSrc;
        dataMessage->messageId = message->messageId;

        dataMessage->addrSrc = appPacket->src;
        dataMessage->addrDst = appPacket->dst;

        dataMessage->messageSize = messageSize;

        memcpy(dataMessage->message, message->dataMessage, messageSize);
    }

    return dataMessage;
}

uint16_t LoRaMeshService::getLocalAddress() {
    return radio.getLocalAddress();
}

String LoRaMeshService::getRoutingTable() {
    String routingTable = "--- Routing Table ---\n";

    // Set the routing table list that is being used and cannot be accessed (Remember to release use
    // after usage)
    LM_LinkedList<RouteNode>* routingTableList = radio.routingTableListCopy();

    routingTableList->setInUse();

    if (routingTableList->moveToStart()) {
        do {
            RouteNode* routeNode = routingTableList->getCurrent();
            NetworkNode node = routeNode->networkNode;
            routingTable += String(node.address) + " (" + String(node.metric) +
                            ") - Via: " + String(routeNode->via) + "\n";
        } while (routingTableList->next());
    } else {
        routingTable += "No routes";
    }

    // Release routing table list usage.
    routingTableList->releaseInUse();

    routingTableList->Clear();

    return routingTable;
}

std::vector<uint16_t> LoRaMeshService::getNodeAddresses() {
    std::vector<uint16_t> addresses;

    LM_LinkedList<RouteNode>* nodes = radio.routingTableListCopy();
    if (nodes == NULL)
        return addresses;

    nodes->setInUse();

    if (nodes->moveToStart()) {
        do {
            addresses.push_back(nodes->getCurrent()->networkNode.address);
        } while (nodes->next());
    }

    nodes->releaseInUse();

    nodes->Clear();
    delete nodes;

    return addresses;
}

void LoRaMeshService::send(DataMessage* message) {
    ESP_LOGV(LMS_TAG, "Heap size send: %d", ESP.getFreeHeap());

    LoRaMeshMessage* loraMeshMessage = createLoRaMeshMessage(message);
    if (!loraMeshMessage) {
        ESP_LOGE(LMS_TAG, "No memory to send a message, dropped");
        return;
    }

#if SEND_RELIABLE == 0
    radio.createPacketAndSend(message->addrDst, (uint8_t*)loraMeshMessage,
                              sizeof(LoRaMeshMessage) + message->messageSize);
#else
    radio.sendReliablePacket(message->addrDst, (uint8_t*)loraMeshMessage,
                             sizeof(LoRaMeshMessage) + message->messageSize);
#endif

    vPortFree(loraMeshMessage);
    ESP_LOGV(LMS_TAG, "Heap size send 2: %d", ESP.getFreeHeap());
}

bool LoRaMeshService::sendClosestGateway(DataMessage* message) {
    RouteNode* gatewayNode = radio.getClosestGateway();

    if (!gatewayNode) {
        ESP_LOGE(LMS_TAG, "No gateway found");
        return false;
    }

    message->addrDst = gatewayNode->networkNode.address;

    ESP_LOGI(LMS_TAG, "Sending message to gateway %X", message->addrDst);

    send(message);

    return true;
}

void LoRaMeshService::setGateway() {
    LoraMesher::getInstance().addGatewayRole();
}

void LoRaMeshService::removeGateway() {
    LoraMesher::getInstance().removeGatewayRole();
}

bool LoRaMeshService::hasActiveConnections() {
    return radio.hasActiveConnections();
}

bool LoRaMeshService::hasActiveSentConnections() {
    return radio.hasActiveSentConnections();
}

bool LoRaMeshService::hasActiveReceivedConnections() {
    return radio.hasActiveReceivedConnections();
}

size_t LoRaMeshService::queueWaitingSendPacketsLength() {
    return radio.queueWaitingSendPacketsLength();
}

void LoRaMeshService::standby() {
    return radio.standby();
}

bool LoRaMeshService::hasGateway() {
    RouteNode* gatewayNode = radio.getClosestGateway();

    return gatewayNode != nullptr;
}

void LoRaMeshService::updateRoutingTable() {
    if (radio.routingTableSize() == 0) {
        ESP_LOGW(LMS_TAG, "No routes in the routing table");
    }

    if (routingTableList != NULL) {
        routingTableList->Clear();
        delete (routingTableList);
    }

    routingTableList = radio.routingTableListCopy();
}

#endif  // USE_LORAMESHER_V2

// ============================================================
// Version-agnostic send pacing helpers (declared outside the #ifdef so both
// library backends share one definition; the v2-only API calls are guarded).
// ============================================================

uint8_t LoRaMeshService::getMaxHopDepth() {
#ifdef USE_LORAMESHER_V2
    uint8_t depth = 0;
    for (const auto& route : getRoutingTableEntries()) {
        if (route.is_valid && route.hop_count > depth)
            depth = route.hop_count;
    }
    return depth > 0 ? depth : 1;
#else
    return 1;
#endif
}

void LoRaMeshService::waitForDataSlots(uint8_t nSlots, uint32_t fallbackMs) {
    if (nSlots == 0)
        nSlots = 1;
#ifdef USE_LORAMESHER_V2
    for (uint8_t i = 0; i < nSlots; i++) {
        // 0 means "not joined / no slot yet" — fall back so warmup still advances.
        uint32_t waitMs = getTimeUntilNextDataSlot();
        if (waitMs == 0)
            waitMs = fallbackMs;
        vTaskDelay(waitMs / portTICK_PERIOD_MS);
    }
#else
    // v1 has no slot schedule; approximate with a single fallback wait.
    vTaskDelay(fallbackMs / portTICK_PERIOD_MS);
#endif
}

// Version-agnostic: returns the radio config recorded at init by either branch.
String LoRaMeshService::getRadioInfo() {
    return radioInfo_;
}

#ifndef SIM_PDR_COMPARE
#define SIM_PDR_COMPARE 0
#endif
#ifndef LORA_MANAGER_ID
#define LORA_MANAGER_ID 0
#endif

void LoRaMeshService::logBootConfig() {
    ESP_LOGI(LMS_TAG,
             "CFG node=0x%04X sf=%u pdr=%u sleep=%u msf=%.2f dds=%u mgr=0x%04X pc=%u pd=%lu ss=%u "
             "rel=%u grp=%u send=%u",
             getLocalAddress(), (unsigned)LORA_SPREADING_FACTOR, (unsigned)SIM_PDR_COMPARE,
             (unsigned)SIM_SLEEP_MODE, (double)LORA_MIN_SLEEP_FRACTION,
             (unsigned)LORA_DEFAULT_DATA_SLOTS, (unsigned)LORA_MANAGER_ID, (unsigned)PACKET_COUNT,
             (unsigned long)PACKET_DELAY, (unsigned)SIM_STOPSTART, (unsigned)SIM_RELIABLE,
             (unsigned)SIM_GROUP, (unsigned)SIM_SEND_PATH);
}

void LoRaMeshService::onBoot() {
#ifdef LM_HAS_MEMBER_SLEEP
    if (esp_reset_reason() != ESP_RST_DEEPSLEEP || s_sleepStats.magic != kSleepStatsMagic) {
        s_sleepStats = SleepStats{};
        s_sleepStats.magic = kSleepStatsMagic;
        return;
    }
    if (s_sleepStats.deep_pending) {
        s_sleepStats.deep_pending = 0;
        s_sleepStats.deep_n++;
        s_sleepStats.deep_ms += s_sleepStats.deep_planned_ms;
    }
#endif
}

bool LoRaMeshService::isReadyToSend() {
#if defined(USE_LORAMESHER_V2) && defined(LM_HAS_MEMBER_SLEEP)
    return mesher_ && static_cast<bool>(mesher_->IsReadyToSend());
#else
    return true;
#endif
}

uint64_t LoRaMeshService::persistentTimeUs() {
#ifdef LM_HAS_MEMBER_SLEEP
    // The library's own persistent clock: the RTC timer runs through deep sleep
    return esp_rtc_get_time_us();
#else
    return (uint64_t)esp_timer_get_time();
#endif
}
