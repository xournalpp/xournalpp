#include "util/serializing/HexObjectEncoding.h"

#include <cstdint>  // for uint8_t
#include <limits>   // for numeric_limits

#include <glib.h>  // for g_string_set_size, gsize

HexObjectEncoding::HexObjectEncoding() = default;

HexObjectEncoding::~HexObjectEncoding() = default;

void HexObjectEncoding::addData(const void* data, size_t len) {
    if (!this->data || !data || len == 0) {
        return;
    }

    constexpr char HEX_DIGITS[] = "0123456789abcdef";
    const gsize oldLen = this->data->len;
    if (len > (std::numeric_limits<gsize>::max() - oldLen) / 2) {
        return;
    }

    g_string_set_size(this->data, oldLen + static_cast<gsize>(len) * 2);
    char* dst = this->data->str + oldLen;
    const auto* src = static_cast<const uint8_t*>(data);

    for (size_t i = 0; i < len; ++i) {
        const uint8_t byte = src[i];
        dst[i * 2] = HEX_DIGITS[byte >> 4];
        dst[i * 2 + 1] = HEX_DIGITS[byte & 0x0F];
    }
}
