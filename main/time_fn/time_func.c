/**
 * @file time_func.c
 * @brief SNTP Time Synchronization, DS3231 RTC and Timestamp Utilities
 *
 * This module:
 *  - Configures the timezone (Asia/Colombo)
 *  - At boot: sets the system time from the DS3231 RTC (works without internet)
 *  - When the router connects: synchronizes with SNTP and updates the RTC
 *    (obtain_time task, started from wifi_hub.c on every router IP)
 *  - Provides helper function to get ISO 8601 timestamps
 *
 * Same functions as the valve's time_fn, with these hub changes:
 *  - I2C pins from menuconfig (ESP32-S3 has no GPIO 22; 26-37 are flash / PSRAM)
 *  - A missing or unset RTC does not stop the boot; the hub then waits for SNTP
 *  - The DS3231 keeps UTC; the timezone is set back after reading it
 */

#include <stdio.h>
#include <time.h>
#include <string.h>
#include <stdbool.h>
#include <sys/time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_err.h"

#include "i2cdev.h"
#include "ds3231.h"

#include "esp_sntp.h"
#include "esp_log.h"

#include "time_fn/time_func.h"
#include "log_fn/device_log.h"


#define I2C_PORT            I2C_NUM_0
#define SDA_GPIO            CONFIG_HUB_RTC_SDA_GPIO
#define SCL_GPIO            CONFIG_HUB_RTC_SCL_GPIO

#define TIMEZONE            "IST-5:30"          // same as the valve
#define SNTP_SERVER         "pool.ntp.org"
#define SYNC_RETRY_COUNT    30                  // x 2 s
#define VALID_YEAR          2024                // earlier = clock / RTC not set

static const char *TAG_TIME = "TimeSync";

static i2c_dev_t rtc_dev;
static bool      s_rtc_ok = false;              // DS3231 found at boot



/* ======================================================================== */
/* ============================ RTC FUNCTIONS ============================= */
/* ======================================================================== */

static void rtcmodule_init(void)
{
    memset(&rtc_dev, 0, sizeof(i2c_dev_t));

    esp_err_t err = i2cdev_init();
    if (err == ESP_OK) {
        err = ds3231_init_desc(&rtc_dev, I2C_PORT, SDA_GPIO, SCL_GPIO);
    }

    if (err != ESP_OK) {
        ESP_LOGW(TAG_TIME, "RTC init failed (%s): time only from SNTP", esp_err_to_name(err));
        DLOG_WARN("RTC init failed: %s", esp_err_to_name(err));
        return;
    }

    s_rtc_ok = true;
    ESP_LOGI(TAG_TIME, "RTC initialized (SDA %d, SCL %d)", SDA_GPIO, SCL_GPIO);
}

static bool rtc_get_time(struct tm *timeinfo)
{
    return s_rtc_ok && ds3231_get_time(&rtc_dev, timeinfo) == ESP_OK;
}

static void rtc_set_time(const struct tm *timeinfo)
{
    if (s_rtc_ok) {
        ds3231_set_time(&rtc_dev, (struct tm *)timeinfo);
    }
}

/**
 * @brief System time <- RTC (the RTC keeps UTC)
 */
static void set_system_time_from_rtc(void)
{
    struct tm rtc_time;

    if (!s_rtc_ok) {
        return;
    }
    if (!rtc_get_time(&rtc_time)) {
        ESP_LOGW(TAG_TIME, "RTC read failed");
        DLOG_WARN("RTC read failed");
        return;
    }
    if (rtc_time.tm_year + 1900 < VALID_YEAR) {
        ESP_LOGW(TAG_TIME, "RTC not set yet (year %d), waiting for SNTP", rtc_time.tm_year + 1900);
        return;
    }

    /* mktime() uses the timezone: read the RTC as UTC, then back to local time */
    setenv("TZ", "UTC0", 1);
    tzset();
    time_t utc_time = mktime(&rtc_time);
    setenv("TZ", TIMEZONE, 1);
    tzset();

    struct timeval now = {
        .tv_sec  = utc_time,
        .tv_usec = 0
    };
    settimeofday(&now, NULL);

    char timestamp[32];
    get_current_timestamp(timestamp, sizeof(timestamp));
    ESP_LOGI(TAG_TIME, "System time restored from RTC: %s", timestamp);
}

/**
 * @brief RTC <- system time (after SNTP)
 */
static void update_rtc_after_ntp(void)
{
    time_t now;
    struct tm utc_time;

    if (!s_rtc_ok) {
        return;
    }
    time(&now);
    gmtime_r(&now, &utc_time);
    rtc_set_time(&utc_time);
    ESP_LOGI(TAG_TIME, "RTC updated from NTP");
}



/* ======================================================================== */
/* ========================== TIME SYNCHRONIZATION ======================== */
/* ======================================================================== */

static bool s_sntp_started      = false;        // SNTP configured at least once
static bool s_sync_task_running = false;

/**
 * @brief Synchronize system time using SNTP (FreeRTOS task, deletes itself)
 *
 * Start it after the router gives the hub an IP:
 *     xTaskCreate(obtain_time, "sntp_task", 4096, NULL, 5, NULL);
 *
 * Waits up to 60 s for a sync, then writes the time to the RTC.
 */
void obtain_time(void *pvParameters)
{
    (void) pvParameters;

    if (s_sync_task_running) {
        ESP_LOGW(TAG_TIME, "Time sync task already running, skipping");
        vTaskDelete(NULL);
        return;
    }
    s_sync_task_running = true;

    if (!s_sntp_started) {
        ESP_LOGI(TAG_TIME, "Initializing SNTP");
        esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
        esp_sntp_setservername(0, SNTP_SERVER);         // 1 server (CONFIG_LWIP_SNTP_MAX_SERVERS = 1)
        esp_sntp_init();
        s_sntp_started = true;
    } else {
        ESP_LOGI(TAG_TIME, "SNTP already running, restarting sync");
        sntp_set_sync_status(SNTP_SYNC_STATUS_RESET);  /* force a fresh sync */
        esp_sntp_restart();
    }

    int retry = 0;
    while (sntp_get_sync_status() == SNTP_SYNC_STATUS_RESET && retry < SYNC_RETRY_COUNT) {
        ESP_LOGI(TAG_TIME, "Waiting for SNTP sync...");
        vTaskDelay(pdMS_TO_TICKS(2000));
        retry++;
    }

    time_t now = 0;
    struct tm timeinfo = {0};
    time(&now);
    localtime_r(&now, &timeinfo);

    if (sntp_get_sync_status() != SNTP_SYNC_STATUS_RESET && timeinfo.tm_year + 1900 >= VALID_YEAR) {
        char timestamp[32];
        get_current_timestamp(timestamp, sizeof(timestamp));
        ESP_LOGI(TAG_TIME, "NTP Time synchronized successfully: %s", timestamp);

        update_rtc_after_ntp();
    } else {
        ESP_LOGW(TAG_TIME, "NTP Time sync failed, using %s time", s_rtc_ok ? "RTC" : "default system");
        DLOG_WARN("NTP Time sync failed, using %s time", s_rtc_ok ? "RTC" : "default system");
    }

    s_sync_task_running = false;                        // the next router connect can sync again
    vTaskDelete(NULL);
}



/* ======================================================================== */
/* ========================== TIMESTAMP UTILITY =========================== */
/* ======================================================================== */

/**
 * @brief Get current local timestamp in ISO 8601 format
 *
 * Example: 2026-12-03T16:35:08+0530   (1970-... until the RTC or SNTP set the clock)
 */
void get_current_timestamp(char *timestamp, size_t timestamp_size)
{
    time_t rawtime;
    struct tm local_time;

    time(&rawtime);
    localtime_r(&rawtime, &local_time);

    strftime(timestamp, timestamp_size, "%Y-%m-%dT%H:%M:%S%z", &local_time);
}



/* ======================================================================== */
/* ======================= Module Initialization ========================== */
/* ======================================================================== */

/**
 * @brief Timezone + RTC (call early at boot; SNTP starts when the router connects)
 */
void time_module_init(void)
{
    ESP_LOGI(TAG_TIME, "Initializing Time Module");

    setenv("TZ", TIMEZONE, 1);
    tzset();

    // Initialize RTC
    rtcmodule_init();

    // Set system time from RTC first
    set_system_time_from_rtc();
}