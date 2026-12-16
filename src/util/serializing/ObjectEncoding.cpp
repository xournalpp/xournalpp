#include "util/serializing/ObjectEncoding.h"

ObjectEncoding::ObjectEncoding() { this->data = g_string_new(""); }

ObjectEncoding::~ObjectEncoding() {
    if (this->data != nullptr) {
        g_string_free(this->data, TRUE);
        this->data = nullptr;
    }
}

void ObjectEncoding::addStr(const char* str) const {
    if (this->data && str) {
        g_string_append(this->data, str);
    }
}

auto ObjectEncoding::stealData() -> GString* {
    GString* str = this->data;
    this->data = nullptr;
    return str;
}
