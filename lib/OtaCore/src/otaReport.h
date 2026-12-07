#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "otaRecord.h"

/** What a node report tells the server. The names are the server's schema v1 events. */
enum class ReportEvent : uint8_t {
    /** The server offers nothing to install (the policy decision says why). */
    NOOP,
    /** A new image was written and is about to boot. */
    WRITTEN,
    /** The new image passed its self-test. */
    VALID,
    /** The new image was rolled back. */
    ROLLBACK,
    /** A download or install failed; the running image stays. */
    FAILED,
    /**
     * The node says what it is doing in a window, for the live view of an update: it joined the
     * network, or how much of the image it has downloaded. The server keeps only the newest one.
     */
    PROGRESS,
};

/** @return the schema name of @p event. */
const char* reportEventName(ReportEvent event);

/**
 * @brief Identifies the verdict of an update attempt, so that it is reported once.
 *
 * The attempted image, its outcome and the count of unexplained rollbacks: each rollback of
 * the same image is a new verdict.
 */
std::vector<uint8_t> verdictId(const OtaRecord& record);

/**
 * @brief Decides when a download reports its progress: at every STEP_PERCENT of the image, and
 *        never more often than MIN_GAP_MS, so the reports cost little time and stay far below
 *        the server's rate limit.
 */
class DownloadProgress {
public:
    static constexpr uint8_t STEP_PERCENT = 10;
    static constexpr uint32_t MIN_GAP_MS = 1500;

    /** @param totalBytes size of the image. */
    explicit DownloadProgress(uint32_t totalBytes) : total_(totalBytes) {}

    /** Starts again from byte 0, for a new attempt. The next report is due at once. */
    void restart();

    /**
     * @brief Notes that @p bytes of the image have arrived at @p nowMs.
     * @param percent set to the share downloaded, 0 to 100, when a report is due.
     * @return true if a report is due now.
     */
    bool due(uint32_t bytes, uint32_t nowMs, uint8_t& percent);

private:
    uint32_t total_;
    /** Share the next report is due at. */
    uint8_t next_ = 0;
    bool reported_ = false;
    uint32_t lastMs_ = 0;
};

/**
 * @brief Writes the JSON body of a node report for POST /report (server schema v1).
 *
 * Fields are written in the order they are added, after {"v":1. Text values must be 1-48
 * printable ASCII characters without quotes or backslashes, as the server requires; any other
 * value makes the whole report invalid.
 */
class ReportBuilder {
public:
    static constexpr size_t MAX_SIZE = 1024;
    static constexpr size_t MAX_TEXT = 48;

    ReportBuilder();

    ReportBuilder& addText(const char* name, const std::string& value);
    ReportBuilder& addNumber(const char* name, int64_t value);
    ReportBuilder& addFlag(const char* name, bool value);

    /** @return the body, or an empty string if a value was invalid or it exceeds MAX_SIZE. */
    std::string body() const;

private:
    void key(const char* name);

    std::string json_;
    bool valid_ = true;
};
