#include "otaReport.h"

constexpr size_t ReportBuilder::MAX_SIZE;
constexpr size_t ReportBuilder::MAX_TEXT;

std::vector<uint8_t> verdictId(const OtaRecord& record) {
    std::vector<uint8_t> id(record.attemptSha.begin(), record.attemptSha.end());
    id.push_back(static_cast<uint8_t>(record.lastOutcome));
    id.push_back(record.unexplainedRollbacks);
    return id;
}

const char* reportEventName(ReportEvent event) {
    switch (event) {
        case ReportEvent::NOOP:
            return "noop";
        case ReportEvent::WRITTEN:
            return "written";
        case ReportEvent::VALID:
            return "valid";
        case ReportEvent::ROLLBACK:
            return "rollback";
        case ReportEvent::FAILED:
            return "failed";
        case ReportEvent::PROGRESS:
            return "progress";
    }
    return "failed";
}

constexpr uint8_t DownloadProgress::STEP_PERCENT;
constexpr uint32_t DownloadProgress::MIN_GAP_MS;

void DownloadProgress::restart() {
    next_ = 0;
    reported_ = false;
}

bool DownloadProgress::due(uint32_t bytes, uint32_t nowMs, uint8_t& percent) {
    uint64_t share = total_ == 0 ? 0 : static_cast<uint64_t>(bytes) * 100 / total_;
    uint8_t now = static_cast<uint8_t>(share > 100 ? 100 : share);
    if (now < next_) return false;
    if (reported_ && nowMs - lastMs_ < MIN_GAP_MS) return false;
    percent = now;
    reported_ = true;
    lastMs_ = nowMs;
    next_ = static_cast<uint8_t>(now - now % STEP_PERCENT + STEP_PERCENT);
    return true;
}

ReportBuilder::ReportBuilder() : json_("{\"v\":1") {}

void ReportBuilder::key(const char* name) {
    json_ += ",\"";
    json_ += name;
    json_ += "\":";
}

ReportBuilder& ReportBuilder::addText(const char* name, const std::string& value) {
    bool ok = !value.empty() && value.size() <= MAX_TEXT;
    for (char c : value) ok = ok && c > ' ' && c <= '~' && c != '"' && c != '\\';
    if (!ok) valid_ = false;
    key(name);
    json_ += "\"" + value + "\"";
    return *this;
}

ReportBuilder& ReportBuilder::addNumber(const char* name, int64_t value) {
    key(name);
    json_ += std::to_string(value);
    return *this;
}

ReportBuilder& ReportBuilder::addFlag(const char* name, bool value) {
    key(name);
    json_ += value ? "true" : "false";
    return *this;
}

std::string ReportBuilder::body() const {
    std::string body = json_ + "}";
    return valid_ && body.size() <= MAX_SIZE ? body : "";
}
