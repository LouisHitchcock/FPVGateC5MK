// Where a firmware update from the host is written: the spare app partition.
#ifndef C5MK_OTA_PORT_H
#define C5MK_OTA_PORT_H

#include "esp_ota_ops.h"
#include "mbedtls/sha256.h"
#include "node_core.h"

namespace nodelink {

// esp_ota_end() also checks the image itself; the SHA-256 checks it is the
// one the S3 sent.
class OtaPort : public node::UpdatePort {
public:
    bool begin(uint32_t size, const uint8_t sha256[32]) override;
    bool write(const uint8_t* data, size_t n) override;
    bool finish() override;
    void abort() override;
    void restart() override;
    bool open() const { return handle_ != 0; }

private:
    esp_ota_handle_t handle_ = 0;
    const esp_partition_t* target_ = nullptr;
    mbedtls_sha256_context sha_;
    uint8_t want_[32];
    uint32_t size_ = 0, got_ = 0;
};

}  // namespace nodelink

#endif
