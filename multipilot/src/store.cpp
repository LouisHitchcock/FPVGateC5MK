#include "store.h"

#include "config.h"
#include "nvs.h"

namespace store {
namespace {

constexpr const char* kNamespace = "mpnode";
constexpr const char* kGain = "gain";       // i32
constexpr const char* kAntenna = "antext";  // u8

template <class Read>
void load(Read read) {
    nvs_handle_t h;
    if (nvs_open(kNamespace, NVS_READONLY, &h) != ESP_OK) return;
    read(h);
    nvs_close(h);
}

template <class Write>
bool save(Write write) {
    nvs_handle_t h;
    if (nvs_open(kNamespace, NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t err = write(h);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err == ESP_OK;
}

}  // namespace

int gain() {
    int32_t g = c5mk::kDefaultGain;
    load([&](nvs_handle_t h) { nvs_get_i32(h, kGain, &g); });
    return g;
}

bool setGain(int gain) {
    return save([&](nvs_handle_t h) { return nvs_set_i32(h, kGain, gain); });
}

bool externalAntenna() {
    uint8_t v = 0;
    load([&](nvs_handle_t h) { nvs_get_u8(h, kAntenna, &v); });
    return v != 0;
}

bool setExternalAntenna(bool external) {
    return save([&](nvs_handle_t h) { return nvs_set_u8(h, kAntenna, external); });
}

}  // namespace store
