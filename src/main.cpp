#include "stream.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <zlib.h>

namespace {
using namespace gr;
Offset number(std::string_view text) {
    Offset result;
    auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), result);
    if (ec != std::errc() || end != text.data() + text.size())
        throw std::invalid_argument("expected an unsigned decimal number");
    return result;
}

Positions trace(const std::string &name, Offset length) {
    std::ifstream input(name);
    Positions requests;
    std::string token;
    while (input >> token) {
        Offset q = number(token);
        if (q >= length || requests.size() >= 1000000)
            throw std::invalid_argument("trace exceeds stream or request limit");
        requests.push_back(q);
    }
    if (!input.eof() || requests.empty())
        throw std::runtime_error("missing or empty trace");
    return requests;
}

int budget(std::string_view text) {
    auto k = number(text);
    if (k > 32)
        throw std::invalid_argument("checkpoint limit is 32");
    return k;
}

void measure(std::string_view name, View source, const Index &all, const Layout &layout,
             const Positions &queries) {
    auto idx = all.select(layout.path);
    Positions skips;
    Cost work = 0;
    uint32_t digest = 0;
    for (auto q : queries) {
        auto p = idx.predecessor(q);
        Offset skip = q - (p ? p->plain : 0);
        work += skip;
        skips.push_back(skip);
    }
    std::sort(skips.begin(), skips.end());
    auto start = std::chrono::steady_clock::now();
    for (auto q : queries) {
        auto bytes = read_range(source, idx, q, std::min<Offset>(64, idx.length - q));
        digest = crc32(digest, bytes.data(), bytes.size());
    }
    auto elapsed =
        std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start);
    std::cout << std::setprecision(12) << name << ',' << layout.work << ','
              << double(work) / queries.size() << ',' << skips[(95 * skips.size() - 1) / 100] << ','
              << layout.span << ',' << elapsed.count() / queries.size() << ',' << digest << '\n';
}

void run(int argc, char **argv) {
    if (argc < 3)
        throw std::invalid_argument("commands: scan, frontier, build, read, audit, bench");
    std::string cmd = argv[1];
    auto source = load(argv[2]);
    if (cmd == "read" || cmd == "audit") {
        if (argc != (cmd == "read" ? 6 : 4))
            throw std::invalid_argument("read GZ INDEX START SIZE | audit GZ INDEX");
        auto file = load(argv[3]);
        auto idx = restore(source, file);
        auto damaged = idx.degraded;
        if (damaged)
            std::cerr << "One damaged record skipped. Rebuild the index.\n";
        if (cmd == "read") {
            auto bytes = read_range(source, idx, number(argv[4]), number(argv[5]));
            if (!bytes.empty())
                std::cout.write(reinterpret_cast<const char *>(bytes.data()), bytes.size());
            if (!std::cout)
                throw std::runtime_error("output failed");
        } else {
            auto x = idx.boundaries();
            Offset gap = 0;
            for (size_t i = 1; i < x.size(); ++i)
                gap = std::max(gap, x[i] - x[i - 1]);
            std::cout << "GRX1  |  usable " << idx.points.size() << "  |  current max gap " << gap
                      << " B\n";
            if (!damaged)
                std::cout << "One-loss span  " << idx.span() << " B\n";
            std::cout << "Decoded starts";
            for (auto &p : idx.points)
                std::cout << "  " << p.plain;
            std::cout << '\n';
        }
        return;
    }
    auto all = scan(source);
    if (cmd == "scan" && argc == 3) {
        size_t unaligned = 0;
        for (const auto &p : all.points)
            unaligned += p.bits != 0;
        std::cout << "Decoded " << all.length << " B  |  restart candidates " << all.points.size()
                  << "  |  non-byte-aligned " << unaligned << "\n";
        return;
    }
    if (cmd == "frontier" && argc == 5) {
        auto train = trace(argv[3], all.length);
        Planner plan(all.boundaries(), train, budget(argv[4]));
        std::cout << "One-loss span (B)    Mean skip (B)    Restart offsets\n";
        for (const auto &layout : plan.frontier()) {
            std::cout << std::setw(17) << layout.span << std::setw(17) << std::fixed
                      << std::setprecision(1) << double(layout.work) / train.size() << "    ";
            for (const auto &p : all.select(layout.path).points)
                std::cout << p.plain << " ";
            std::cout << '\n';
        }
        return;
    }
    if (cmd == "build" && argc == 7) {
        auto train = trace(argv[3], all.length);
        Planner plan(all.boundaries(), train, budget(argv[5]));
        auto limit = std::string_view(argv[6]) == "auto" ? plan.spaced().span : number(argv[6]);
        auto solution = plan.optimize(limit);
        auto bytes = serialize(source, all.select(solution.path));
        publish(argv[4], bytes);
        std::cout << "GapReserve  |  " << bytes.size() << " B index  |  " << train.size()
                  << " training reads\n"
                  << "Mean skip  " << double(solution.work) / train.size()
                  << " B  |  one-loss span  " << solution.span << " / " << limit << " B\n";
        return;
    }
    if (cmd == "bench" && argc == 6) {
        Planner plan(all.boundaries(), trace(argv[3], all.length), budget(argv[5]));
        auto queries = trace(argv[4], all.length);
        auto spaced = plan.spaced();
        auto relaxed = std::min(all.length, spaced.span + spaced.span / 4);
        std::cout << "policy,train_total,mean,p95,span,us,crc\n";
        measure("spaced", source, all, spaced, queries);
        measure("quantile", source, all, plan.quantiles(), queries);
        measure("uncapped", source, all, plan.optimize(all.length), queries);
        measure("tight", source, all, plan.optimize(spaced.span), queries);
        measure("flat", source, all, plan.optimize(relaxed, true), queries);
        measure("reserve", source, all, plan.optimize(relaxed), queries);
        return;
    }
    throw std::invalid_argument(
        "scan GZ | frontier GZ TRAIN K | build GZ TRAIN INDEX K CAP | bench GZ TRAIN TEST K");
}
} // namespace

int main(int argc, char **argv) {
    try {
        run(argc, argv);
    } catch (const std::exception &e) {
        std::cerr << "gapreserve: " << e.what() << '\n';
        return 2;
    }
}
