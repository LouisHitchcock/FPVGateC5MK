#include "ota_port.h"

#include <string.h>

#include "esp_app_desc.h"
#include "esp_system.h"
#include "image_profile.h"
#include "uart_link.h"

namespace nodelink {

bool OtaPort::begin(uint32_t size, const uint8_t sha256[32]) {
    abort();
    target_ = esp_ota_get_next_update_partition(nullptr);
    if (!target_ || size > target_->size) return false;
    if (esp_ota_begin(target_, size, &handle_) != ESP_OK) {   // erases size bytes
        handle_ = 0;
        return false;
    }
    memcpy(want_, sha256, sizeof want_);
    size_ = size;
    got_ = 0;
    mbedtls_sha256_init(&sha_);
    mbedtls_sha256_starts(&sha_, 0);
    return true;
}

bool OtaPort::write(const uint8_t* data, size_t n) {
    if (!handle_) return false;
    mbedtls_sha256_update(&sha_, data, n);
    got_ += (uint32_t)n;
    return esp_ota_write(handle_, data, n) == ESP_OK;
}

bool OtaPort::finish() {
    if (!handle_) return false;
    uint8_t digest[32];
    mbedtls_sha256_finish(&sha_, digest);
    mbedtls_sha256_free(&sha_);
    if (got_ != size_ || memcmp(digest, want_, sizeof digest) != 0) {
        esp_ota_abort(handle_);
        handle_ = 0;
        return false;
    }
    esp_err_t e = esp_ota_end(handle_);
    handle_ = 0;
    esp_app_desc_t candidate;
    if (e != ESP_OK || esp_ota_get_partition_description(target_, &candidate) != ESP_OK) return false;
    if (!compatibleImage(esp_app_get_description()->version, candidate.version)) return false;
    return esp_ota_set_boot_partition(target_) == ESP_OK;
}

void OtaPort::abort() {
    if (!handle_) return;
    esp_ota_abort(handle_);
    mbedtls_sha256_free(&sha_);
    handle_ = 0;
}

void OtaPort::restart() {
    uartlink::waitSent();   // let u,done reach the S3
    esp_restart();
}

}  // namespace nodelink
