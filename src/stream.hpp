#pragma once
#include "planner.hpp"
#include <cstddef>
#include <span>
#include <string>

namespace gr {
using Bytes = std::vector<uint8_t>;
using View = std::span<const uint8_t>;
constexpr Offset window = 32768;
constexpr Offset max_bytes = 256u << 20;

struct Point {
    Offset plain, packed;
    uint8_t bits;
    Bytes history;
};

struct Index {
    Offset length = 0;
    std::vector<Point> points;
    bool degraded = false;
    Positions boundaries() const;
    Index select(const Path &path) const;
    const Point *predecessor(Offset at) const;
    Offset span() const;
};

Bytes load(const std::string &name);
Index scan(View source);
Bytes read_range(View source, const Index &idx, Offset start, Offset length);
Bytes serialize(View source, const Index &idx);
Index restore(View source, View file);
void publish(const std::string &path, View data);
} // namespace gr
