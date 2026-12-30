#include "stream.hpp"
#include <algorithm>
#include <array>
#include <fstream>
#include <stdexcept>
#include <zlib.h>

namespace gr {
Bytes load(const std::string &name) {
    std::ifstream in(name, std::ios::binary | std::ios::ate);
    if (!in || in.tellg() <= 0 || in.tellg() > max_bytes)
        throw std::runtime_error("missing, empty or oversized input: " + name);
    Bytes data(static_cast<size_t>(in.tellg()));
    in.seekg(0);
    if (!in.read(reinterpret_cast<char *>(data.data()), data.size()))
        throw std::runtime_error("short read: " + name);
    return data;
}

Positions Index::boundaries() const {
    Positions x{0};
    for (const auto &p : points)
        x.push_back(p.plain);
    x.push_back(length);
    return x;
}

Index Index::select(const Path &path) const {
    Index result{length, {}};
    for (size_t j = 1; j + 1 < path.size(); ++j)
        result.points.push_back(points.at(path[j] - 1));
    return result;
}

const Point *Index::predecessor(Offset at) const {
    auto pos = std::upper_bound(points.begin(), points.end(), at,
                                [](Offset q, const Point &p) { return q < p.plain; });
    return pos == points.begin() ? nullptr : &*std::prev(pos);
}

Offset Index::span() const {
    Offset largest = 0;
    auto x = boundaries();
    for (size_t i = 1; i < x.size(); ++i)
        largest = std::max(largest, x[i] - x[i >= 2 ? i - 2 : 0]);
    return largest;
}

namespace {
struct Inflater {
    z_stream z{};
    Inflater(View data, int mode) {
        if (data.empty() || data.size() > max_bytes || inflateInit2(&z, mode) != Z_OK)
            throw std::runtime_error("invalid inflater input");
        z.next_in = const_cast<Bytef *>(data.data());
        z.avail_in = data.size();
    }
    Inflater(const Inflater &) = delete;
    ~Inflater() { inflateEnd(&z); }
    int step(std::span<uint8_t> target, int flush) {
        z.avail_out = target.size();
        z.next_out = target.data();
        auto rc = inflate(&z, flush);
        if (rc != Z_OK && rc != Z_STREAM_END)
            throw std::runtime_error("damaged or incomplete DEFLATE stream");
        return rc;
    }
};
} // namespace

Index scan(View source) {
    Inflater decoder(source, MAX_WBITS + 16);
    auto &z = decoder.z;
    Index idx;
    std::array<uint8_t, 65536> scratch;
    for (;;) {
        auto status = decoder.step(scratch, Z_BLOCK);
        if (z.total_out > max_bytes)
            throw std::runtime_error("decoded size limit exceeded");
        if (status == Z_STREAM_END)
            break;
        // zlib reports 128 at a block boundary, 64 for the final block.
        // A run of empty blocks needs just one usable restart.
        if ((z.data_type & 192) != 128 || !z.total_out ||
            (!idx.points.empty() && idx.points.back().plain == z.total_out))
            continue;
        if (idx.points.size() > 600)
            throw std::runtime_error("too many block boundaries");
        Point p{Offset(z.total_out), Offset(z.total_in), uint8_t(z.data_type & 7), Bytes(window)};
        unsigned size = 0;
        if (inflateGetDictionary(&z, p.history.data(), &size) != Z_OK)
            throw std::runtime_error("cannot capture history");
        p.history.resize(size);
        idx.points.push_back(std::move(p));
    }
    if (z.avail_in || !z.total_out)
        throw std::runtime_error("expected one nonempty gzip member and no trailing bytes");
    idx.length = z.total_out;
    if (!idx.points.empty() && idx.points.back().plain == idx.length)
        idx.points.pop_back();
    if (idx.points.size() > 600)
        throw std::runtime_error("too many block boundaries");
    return idx;
}

Bytes read_range(View source, const Index &idx, Offset start, Offset length) {
    if (start > idx.length || length > idx.length - start)
        throw std::invalid_argument("read outside stream");
    if (!length)
        return {};
    auto point = idx.predecessor(start);
    Offset packed = point ? point->packed : 0;
    Inflater decoder(source.subspan(packed), point ? -MAX_WBITS : MAX_WBITS + 16);
    auto &z = decoder.z;
    Offset skip = start;
    if (point) {
        skip -= point->plain;
        // The high unused bits in the previous byte belong to the next block.
        if (point->bits &&
            inflatePrime(&z, point->bits, source[packed - 1] >> (8 - point->bits)) != Z_OK)
            throw std::runtime_error("invalid restart bits");
        if (inflateSetDictionary(&z, point->history.data(), point->history.size()) != Z_OK)
            throw std::runtime_error("invalid restart window");
    }
    std::array<uint8_t, 32768> scratch;
    Bytes result(length);
    Offset copied = 0;
    while (copied < length) {
        auto target = skip ? std::span(scratch).first(std::min(skip, window))
                           : std::span(result).subspan(copied);
        auto status = decoder.step(target, Z_NO_FLUSH);
        auto wrote = target.size() - z.avail_out;
        if (skip)
            skip -= wrote;
        else
            copied += wrote;
        if (status == Z_STREAM_END && copied < length)
            throw std::runtime_error("unexpected EOF");
    }
    return result;
}
} // namespace gr
