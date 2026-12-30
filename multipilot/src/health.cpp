#include "health.h"

#include "driver/temperature_sensor.h"
#include "dump.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "uart_link.h"

namespace health {
namespace {
temperature_sensor_handle_t tempSensor = nullptr;
}  // namespace

void begin() {
    temperature_sensor_config_t cfg = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
    if (temperature_sensor_install(&cfg, &tempSensor) == ESP_OK) {
        if (temperature_sensor_enable(tempSensor) != ESP_OK) {
            temperature_sensor_uninstall(tempSensor);
            tempSensor = nullptr;
        }
    } else {
        tempSensor = nullptr;
    }
}

void fill(node::Health* out) {
    if (!out) return;
    out->uptimeSec = (uint32_t)(esp_timer_get_time() / 1000000ULL);
    out->freeHeap = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    out->minFreeHeap = (uint32_t)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    out->largestBlock = (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    out->tempC10 = -999;
    if (tempSensor) {
        float c = 0.0f;
        if (temperature_sensor_get_celsius(tempSensor, &c) == ESP_OK) {
            int t10 = (int)(c * 10.0f + (c >= 0.0f ? 0.5f : -0.5f));
            if (t10 < -500) t10 = -500;
            if (t10 > 1500) t10 = 1500;
            out->tempC10 = (int16_t)t10;
        }
    }
    out->resetReason = (uint8_t)esp_reset_reason();
    const dump::Stats& ds = dump::stats();
    out->radioTimeouts = ds.timeouts;
    out->radioIncomplete = ds.incomplete;
    out->uartDriverErrors = uartlink::stats().errors();
}

}  // namespace health
