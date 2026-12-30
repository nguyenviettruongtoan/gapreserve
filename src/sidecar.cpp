#include "stream.hpp"
#include <algorithm>
#include <stdexcept>
#include <unistd.h>
#include <zlib.h>

namespace gr {
namespace {
constexpr size_t header = 28, record = window + 16;
constexpr uint32_t magic = 0x31585247; // GRX1, little endian
uint32_t crc(View v) { return crc32(0, v.data(), v.size()); }
void put(Bytes &b, uint32_t value) {
    for (int i = 0; i < 4; ++i)
        b.push_back(value >> (8 * i));
}
uint32_t get(View b, size_t at) {
    uint32_t value = 0;
    for (int i = 0; i < 4; ++i)
        value |= uint32_t(b[at + i]) << (8 * i);
    return value;
}
} // namespace

Bytes serialize(View source, const Index &idx) {
    Bytes out;
    put(out, magic);
    put(out, source.size());
    put(out, crc(source));
    put(out, idx.length);
    put(out, idx.points.size());
    put(out, idx.span());
    put(out, crc(out));
    for (const auto &p : idx.points) {
        size_t start = out.size();
        put(out, p.plain);
        put(out, p.packed);
        put(out, p.bits);
        out.insert(out.end(), p.history.begin(), p.history.end());
        out.resize(start + record - 4, 0);
        put(out, crc(View(out).subspan(start)));
    }
    return out;
}

Index restore(View source, View file) {
    if (file.size() < header || get(file, 0) != magic || crc(file.first(24)) != get(file, 24))
        throw std::runtime_error("invalid GRX header");
    if (get(file, 4) != source.size() || get(file, 8) != crc(source))
        throw std::runtime_error("source mismatch");
    auto count = get(file, 16), limit = get(file, 20);
    Index idx{get(file, 12), {}};
    if (!idx.length || idx.length > max_bytes || count > 32 ||
        file.size() != header + record * count || !limit || limit > idx.length)
        throw std::runtime_error("invalid GRX dimensions");
    unsigned missing = 0;
    Offset prev = 0;
    for (size_t i = 0; i < count; ++i) {
        auto row = file.subspan(header + record * i, record);
        if (get(row, record - 4) != crc(row.first(record - 4))) {
            if (++missing > 1)
                throw std::runtime_error("more than one record failed CRC");
            continue;
        }
        auto plain = get(row, 0), packed = get(row, 4), bits = get(row, 8);
        if (plain <= prev || plain >= idx.length || plain - prev > limit || !packed ||
            packed >= source.size() || bits > 7)
            throw std::runtime_error("invalid checkpoint");
        auto history = row.subspan(12, std::min(plain, window));
        idx.points.push_back({plain, packed, uint8_t(bits), {history.begin(), history.end()}});
        prev = plain;
    }
    if (idx.length - prev > limit || (!missing && idx.span() != limit))
        throw std::runtime_error("inconsistent span");
    idx.degraded = missing != 0;
    return idx;
}

// Publish a completed file without replacing another process's output.
void publish(const std::string &path, View data) {
    std::string tmp = path + ".tmp.XXXXXX";
    int fd = mkstemp(tmp.data());
    if (fd < 0)
        throw std::runtime_error("cannot create temporary index");
    while (!data.empty()) {
        auto n = write(fd, data.data(), data.size());
        if (n <= 0)
            break;
        data = data.subspan(n);
    }
    bool saved = close(fd) == 0 && data.empty() && link(tmp.c_str(), path.c_str()) == 0;
    unlink(tmp.c_str());
    if (!saved)
        throw std::runtime_error("cannot publish index (target must be new)");
}
} // namespace gr
