#include "planner.hpp"
#include <algorithm>
#include <bit>
#include <cassert>
#include <iostream>
#include <map>
#include <numeric>
#include <random>
#include <stdexcept>

using namespace gr;

// Rebuild the surviving layout for every individual erasure.
Offset brute_span(Positions cuts) {
    Offset largest = 0;
    for (size_t loss = 1; loss < cuts.size(); ++loss) {
        Positions remaining = cuts;
        if (loss + 1 < cuts.size())
            remaining.erase(remaining.begin() + loss);
        for (size_t j = 1; j < remaining.size(); ++j)
            largest = std::max(largest, remaining[j] - remaining[j - 1]);
    }
    return largest;
}

Cost brute_cost(const Positions &q, const Positions &cuts) {
    Cost result = 0;
    for (auto p : q) {
        Offset start = 0;
        for (auto c : cuts)
            if (c <= p)
                start = c;
        result += p - start;
    }
    return result;
}

void trial(std::mt19937 &rng, int trial) {
    int n = 1 + rng() % 10;
    int k = rng() % (n + 1);
    Positions x{0};
    for (int i = 0; i <= n; ++i)
        x.push_back(x.back() + 1 + rng() % 20);
    Positions q{0, x.back() - 1, x[1], x[1]};
    for (int i = 0; i < 25; ++i)
        q.push_back(rng() % x.back());
    Planner plan(x, q, k);
    std::map<Offset, Cost> optimum;
    for (unsigned mask = 0; mask < (1u << n); ++mask) {
        if (std::popcount(mask) != k)
            continue;
        Positions cuts{0};
        for (int i = 0; i < n; ++i)
            if (mask >> i & 1)
                cuts.push_back(x[i + 1]);
        cuts.push_back(x.back());
        auto span = brute_span(cuts);
        auto cost = brute_cost(q, cuts);
        auto [it, added] = optimum.emplace(span, cost);
        if (!added)
            it->second = std::min(it->second, cost);
    }
    auto curve = plan.frontier();
    Cost best = UINT64_MAX;
    for (auto [limit, cost] : optimum) {
        if (cost >= best)
            continue;
        best = cost;
        assert(!curve.empty());
        auto layout = curve.back();
        curve.pop_back();
        assert(layout.span == limit && layout.work == cost);
        assert(layout.path.size() == size_t(k + 2));
        Positions cuts;
        for (int i : layout.path)
            cuts.push_back(x.at(i));
        assert(std::is_sorted(cuts.begin(), cuts.end()));
        assert(brute_span(cuts) == limit && brute_cost(q, cuts) == cost);
    }
    assert(curve.empty());
    try {
        plan.optimize(optimum.begin()->first - 1);
        throw std::logic_error("infeasible cap accepted");
    } catch (const std::invalid_argument &) {
    }
    if (trial % 5 == 0) {
        Positions flat(x.back());
        std::iota(flat.begin(), flat.end(), 0);
        auto limit = plan.spaced().span;
        auto a = Planner(x, flat, k).optimize(limit);
        auto b = plan.optimize(limit, true);
        assert(a.path == b.path);
    }
}

int main() {
    std::mt19937 rng(213);
    for (int i = 0; i < 500; ++i)
        trial(rng, i);
    Planner large({0, 100000000, 200000000}, Positions(100000, 199999999), 1);
    assert(large.optimize(200000000).work == 9999999900000ULL);
    std::cout << "500 exhaustive frontiers and large-cost check passed\n";
}
