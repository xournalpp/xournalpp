#include "util/serializing/ObjectInputStream.h"

#include <cstdint>      // for uint32_t
#include <cstring>      // for memcpy
#include <sstream>      // for ostringstream
#include <type_traits>  // for is_trivially_copyable_v

#include <glib.h>  // for g_free, g_strdup_...

#include "util/PlaceholderString.h"                 // for PlaceholderString
#include "util/i18n.h"                              // for FORMAT_STR, FS
#include "util/serializing/InputStreamException.h"  // for InputStreamException
#include "util/serializing/Serializable.h"          // for XML_VERSION_STR

template size_t ObjectInputStream::readType<size_t>();

// This function requires that T is read from its binary representation to work (e.g. integer type)
template <typename T>
T ObjectInputStream::readType() {
    static_assert(std::is_trivially_copyable_v<T>);
    if (remaining() < sizeof(T)) {
        std::ostringstream oss;
        oss << "End reached: trying to read " << sizeof(T) << " bytes while only " << remaining() << " bytes available";
        throw InputStreamException(oss.str(), __FILE__, __LINE__);
    }
    T output;
    std::memcpy(&output, buffer.data() + pos, sizeof(T));
    pos += sizeof(T);
    return output;
}

auto ObjectInputStream::read(const char* data, size_t dataLen) -> bool {
    if (!data || dataLen == 0) {
        this->buffer = {};
        this->pos = 0;
        return false;
    }

    this->buffer = std::as_bytes(std::span<const char>{data, dataLen});
    this->pos = 0;

    try {
        std::string version = readString();
        if (version != XML_VERSION_STR) {
            g_warning("ObjectInputStream version mismatch... two different Xournal versions running? (%s / %s)",
                      version.c_str(), XML_VERSION_STR);
            return false;
        }
    } catch (const InputStreamException& e) {
        g_warning("InputStreamException: %s", e.what());
        return false;
    }
    return true;
}

void ObjectInputStream::readObject(const char* name) {
    std::string type = readObject();
    if (type != name) {
        throw InputStreamException(FS(FORMAT_STR("Try to read object type {1} but read object type {2}") % name % type),
                                   __FILE__, __LINE__);
    }
}

auto ObjectInputStream::readObject() -> std::string {
    checkType('{');
    return readString();
}

auto ObjectInputStream::getNextObjectName() -> std::string {
    const size_t savedPos = this->pos;
    try {
        checkType('{');
        std::string name = readString();
        this->pos = savedPos;
        return name;
    } catch (...) {
        this->pos = savedPos;
        throw;
    }
}

auto ObjectInputStream::nextObjectIs(const char* name) -> bool {
    if (!name || remaining() < 2) {
        return false;
    }

    const size_t savedPos = this->pos;
    const char underscore = static_cast<char>(buffer[pos]);
    const char type = static_cast<char>(buffer[pos + 1]);
    if (underscore != '_' || type != '{') {
        return false;
    }

    pos += 2;
    bool result = false;
    try {
        result = readString() == name;
    } catch (const InputStreamException&) {
        result = false;
    }

    this->pos = savedPos;
    return result;
}

void ObjectInputStream::endObject() { checkType('}'); }

auto ObjectInputStream::readInt() -> int {
    checkType('i');
    return readType<int>();
}

auto ObjectInputStream::readUInt() -> uint32_t {
    checkType('u');
    return readType<uint32_t>();
}

auto ObjectInputStream::readDouble() -> double {
    checkType('d');
    return readType<double>();
}

auto ObjectInputStream::readSizeT() -> size_t {
    checkType('l');
    return readType<size_t>();
}

auto ObjectInputStream::readString() -> std::string {
    checkType('s');

    const size_t lenString = readType<size_t>();
    if (lenString > remaining()) {
        std::ostringstream oss;
        oss << "End reached: trying to read a string of " << lenString << " bytes while only " << remaining()
            << " bytes are available";
        throw InputStreamException(oss.str(), __FILE__, __LINE__);
    }

    if (lenString == 0) {
        return {};
    }

    std::string output(reinterpret_cast<const char*>(buffer.data() + pos), lenString);
    pos += lenString;
    return output;
}

auto ObjectInputStream::readImage() -> std::string {
    checkType('m');

    if (remaining() < sizeof(size_t)) {
        throw InputStreamException("End reached, but try to read an image's data's length", __FILE__, __LINE__);
    }

    const size_t lenString = readType<size_t>();
    if (lenString > remaining()) {
        std::ostringstream oss;
        oss << "End reached: trying to read an image of " << lenString << " bytes while only " << remaining()
            << " bytes are available";
        throw InputStreamException(oss.str(), __FILE__, __LINE__);
    }

    if (lenString == 0) {
        return {};
    }

    std::string data(reinterpret_cast<const char*>(buffer.data() + pos), lenString);
    pos += lenString;
    return data;
}

void ObjectInputStream::checkType(char type) {
    if (remaining() < 2) {
        throw InputStreamException(FS(FORMAT_STR("End reached, but try to read {1}, index {2} of {3}") % getType(type) %
                                      pos % buffer.size()),
                                   __FILE__, __LINE__);
    }

    const char underscore = static_cast<char>(buffer[pos]);
    const char t = static_cast<char>(buffer[pos + 1]);

    if (underscore != '_') {
        throw InputStreamException(FS(FORMAT_STR("Expected type signature of {1}, index {2} of {3}, but read '{4}'") %
                                      getType(type) % (pos + 1) % buffer.size() % underscore),
                                   __FILE__, __LINE__);
    }

    pos += 2;

    if (t != type) {
        throw InputStreamException(FS(FORMAT_STR("Expected {1} but read {2}") % getType(type) % getType(t)), __FILE__,
                                   __LINE__);
    }
}

auto ObjectInputStream::getType(char type) -> std::string {
    std::string ret;
    if (type == '{') {
        ret = "Object begin";
    } else if (type == '}') {
        ret = "Object end";
    } else if (type == 'i') {
        ret = "Number";
    } else if (type == 'u') {
        ret = "Unsigned Number";
    } else if (type == 'd') {
        ret = "Floating point";
    } else if (type == 'l') {
        ret = "Size";
    } else if (type == 's') {
        ret = "String";
    } else if (type == 'b') {
        ret = "Binary";
    } else if (type == 'm') {
        ret = "Image";
    } else {
        char* str = g_strdup_printf("Unknown type: %02hhx (%c)", type, type);
        ret = str;
        g_free(str);
    }

    return ret;
}
