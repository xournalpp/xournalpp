/*
 * Xournal++
 *
 * Serialized input stream
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <cstddef>  // for byte, size_t
#include <cstdint>  // for uint32_t
#include <cstring>  // for memcpy
#include <span>     // for span
#include <string>   // for string
#include <vector>   // for vector

#include "InputStreamException.h"

class ObjectInputStream {
public:
    ObjectInputStream() = default;
    virtual ~ObjectInputStream() = default;

public:
    bool read(const char* data, size_t len);

    void readObject(const char* name);
    std::string readObject();
    std::string getNextObjectName();
    bool nextObjectIs(const char* name);
    void endObject();

    int readInt();
    uint32_t readUInt();
    double readDouble();
    size_t readSizeT();
    std::string readString();

    template <typename T>
    void readData(std::vector<T>& data);

    /// Reads raw image data from the stream.
    std::string readImage();

private:
    void checkType(char type);

    static std::string getType(char type);

    template <class T>
    T readType();

    [[nodiscard]] size_t remaining() const noexcept { return buffer.size() - pos; }

private:
    std::span<const std::byte> buffer;
    size_t pos = 0;
};

extern template size_t ObjectInputStream::readType<size_t>();

template <typename T>
void ObjectInputStream::readData(std::vector<T>& data) {
    checkType('b');

    if (remaining() < 2 * sizeof(size_t)) {
        throw InputStreamException("End reached, but try to read data len and width", __FILE__, __LINE__);
    }

    const size_t len = readType<size_t>();
    const size_t width = readType<size_t>();

    if (width != sizeof(T)) {
        throw InputStreamException("Data width mismatch requested type width", __FILE__, __LINE__);
    }

    if (len == 0) {
        data.clear();
        return;
    }

    if (width == 0 || len > remaining() / width) {
        throw InputStreamException("End reached, but try to read data", __FILE__, __LINE__);
    }

    const size_t totalBytes = len * width;
    data.resize(len);
    std::memcpy(data.data(), buffer.data() + pos, totalBytes);
    pos += totalBytes;
}
