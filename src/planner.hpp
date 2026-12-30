#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace gr {
using Offset = uint32_t;
using Positions = std::vector<Offset>;
using Path = std::vector<int>;
using Cost = uint64_t;

struct Layout {
    Path path; // indices into x, including the permanent origin and end sentinel
    Cost work;
    Offset span;
};

class Planner {
    Positions x;
    Positions requests;
    std::vector<Cost> sums;
    std::vector<size_t> ranks;
    int n;
    int count;

    Cost segment(int a, int b, bool flat) const;
    Layout describe(Path path) const;
    Layout nearest(const Positions &targets) const;

  public:
    Planner(Positions boundaries, Positions training, int checkpoints);
    Layout spaced() const;
    Layout quantiles() const;
    Layout optimize(Offset cap, bool flat = false) const;
    std::vector<Layout> frontier() const;
};
} // namespace gr
