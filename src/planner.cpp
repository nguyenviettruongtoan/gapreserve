#include "planner.hpp"
#include <algorithm>
#include <cstddef>
#include <limits>
#include <stdexcept>

namespace gr {
Planner::Planner(Positions boundaries, Positions training, int checkpoints)
    : x(std::move(boundaries)), requests(std::move(training)), count(checkpoints) {
    if (x.size() < 2 || x.size() > 602 || x.front() != 0 ||
        std::adjacent_find(x.begin(), x.end(), std::greater_equal<>()) != x.end())
        throw std::invalid_argument("expected origin, increasing boundaries and end");
    n = static_cast<int>(x.size());
    if (count < 0 || count > 32 || count > n - 2)
        throw std::invalid_argument("request 0–32 checkpoints within the available boundaries");
    if (requests.empty() || requests.size() > 1000000)
        throw std::invalid_argument("expected 1–1000000 training offsets");
    std::sort(requests.begin(), requests.end());
    if (requests.back() >= x.back())
        throw std::invalid_argument("training offset outside stream");
    sums.push_back(0);
    for (auto q : requests)
        sums.push_back(sums.back() + q);
    for (auto p : x)
        ranks.push_back(std::lower_bound(requests.begin(), requests.end(), p) - requests.begin());
}

Cost Planner::segment(int a, int b, bool flat) const {
    if (flat) {
        Cost length = x[b] - x[a];
        return length * (length - 1) / 2;
    }
    auto first = ranks[a], last = ranks[b];
    return sums[last] - sums[first] - Cost(x[a]) * (last - first);
}

Layout Planner::describe(Path path) const {
    Cost work = 0;
    Offset span = 0;
    for (size_t t = 1; t < path.size(); ++t) {
        work += segment(path[t - 1], path[t], false);
        span = std::max(span, x[path[t]] - x[path[t >= 2 ? t - 2 : 0]]);
    }
    return {std::move(path), work, span};
}

Layout Planner::nearest(const Positions &targets) const {
    Path path{0};
    for (int t = 1; t <= count; ++t) {
        int lo = path.back() + 1, hi = n - 2 - (count - t);
        auto target = targets[t - 1];
        int i = std::lower_bound(x.begin() + lo, x.begin() + hi + 1, target) - x.begin();
        if (i > hi || (i > lo && target - x[i - 1] <= x[i] - target))
            --i;
        path.push_back(i);
    }
    path.push_back(n - 1);
    return describe(std::move(path));
}

Layout Planner::spaced() const {
    Positions targets;
    for (int i = 1; i <= count; ++i)
        targets.push_back(Cost(x.back()) * i / (count + 1));
    return nearest(targets);
}

Layout Planner::quantiles() const {
    Positions targets;
    for (int i = 1; i <= count; ++i)
        targets.push_back(requests[requests.size() * i / (count + 1)]);
    return nearest(targets);
}

Layout Planner::optimize(Offset cap, bool flat) const {
    constexpr Cost infinity = std::numeric_limits<Cost>::max();
    // State (i,j) holds the cheapest prefix ending in consecutive cuts i,j.
    // One erased record joins two adjacent intervals. A transition to t is
    // legal precisely when x[t]-x[i] <= cap, including t at EOF.
    std::vector<Cost> prev(n * n, infinity), next(n * n);
    std::vector<std::vector<int16_t>> parent(count + 2, std::vector<int16_t>(n * n, -1));
    for (int j = 1; j < n && x[j] <= cap; ++j)
        prev[j] = segment(0, j, flat);
    for (int edges = 2; edges <= count + 1; ++edges) {
        std::fill(next.begin(), next.end(), infinity);
        for (int j = edges - 1; j < n - 1; ++j) {
            int i = j - 1, best = -1;
            Cost price = infinity;
            // Move the right edge leftward. The eligible predecessor suffix
            // only expands, so each candidate enters the minimum once.
            for (int t = n - 1; t > j; --t) {
                while (i >= 0 && x[t] - x[i] <= cap) {
                    if (prev[i * n + j] < price) {
                        best = i;
                        price = prev[i * n + j];
                    }
                    --i;
                }
                if (best >= 0) {
                    next[j * n + t] = price + segment(j, t, flat);
                    parent[edges][j * n + t] = best;
                }
            }
        }
        prev.swap(next);
    }
    const int last = static_cast<int>(x.size()) - 1;
    int mid = 0;
    for (int j = 1; j < last; ++j)
        if (prev[j * n + last] < prev[mid * n + last])
            mid = j;
    if (prev[mid * n + last] == infinity)
        throw std::invalid_argument("infeasible recovery span for this budget");
    Path path(count + 2);
    path.back() = last;
    path[count] = mid;
    for (int e = count + 1; e >= 2; --e)
        path[e - 2] = parent[e][path[e - 1] * n + path[e]];
    return describe(std::move(path));
}
std::vector<Layout> Planner::frontier() const {
    if (n > 82)
        throw std::invalid_argument("frontier supports up to 80 candidate points");
    std::vector<Layout> curve;
    Offset limit = x.back();
    while (limit) {
        try {
            auto solution = optimize(limit);
            // A cheaper feasible layout at this span would contradict optimality.
            // The next distinct tradeoff must have strictly smaller span.
            limit = solution.span - 1;
            if (!curve.empty() && curve.back().work == solution.work)
                curve.pop_back();
            curve.push_back(std::move(solution));
        } catch (const std::invalid_argument &) {
            break; // remaining limits are infeasible
        }
    }
    return curve;
}
} // namespace gr
