#pragma once
#include "sensor_avg.h"
#include "global.h"

// One coherent copy of the last telemetry packet accepted by PubSubClient.
// QoS 0: this is NOT a server acknowledgement.
struct PublishedSnapshot {
    SensorSnapshot data{};
    uint32_t id = 0, sentMs = 0, session = 0;
};
struct PublishedStore {
    portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    PublishedSnapshot last{};
};
inline PublishedStore &publishedStore() {
    static PublishedStore store;
    return store;
}
inline void recordPublished(const SensorSnapshot &s, uint32_t id, uint32_t session) {
    auto &store = publishedStore();
    PublishedSnapshot p;
    p.data = s; p.id = id; p.sentMs = millis(); p.session = session;
    portENTER_CRITICAL(&store.mux);
    store.last = p;
    portEXIT_CRITICAL(&store.mux);
}
inline PublishedSnapshot lastPublished() {
    auto &store = publishedStore();
    portENTER_CRITICAL(&store.mux);
    PublishedSnapshot p = store.last;
    portEXIT_CRITICAL(&store.mux);
    return p;
}
// Online: freeze the display at the last sent sample. Offline/after mode
// change: keep local AVG available, with id=0 (not synchronized).
inline bool getDisplaySnapshot(SensorSnapshot *out, uint32_t *id = nullptr) {
    if (id) *id = 0;
    if (!out || !getSensorSnapshot(out)) return false;
    const PublishedSnapshot p = lastPublished();
    if (p.id && isWifiConnected.load() && p.session == wifiSession.load() &&
        uint32_t(millis() - p.sentMs) <= 15000U &&
        p.data.generation == out->generation && p.data.testMode == out->testMode) {
        *out = p.data;
        if (id) *id = p.id;
    }
    return true;
}
