// SPDX-License-Identifier: MIT
// kiln.playeranim's villager merge (villager.cpp) on the host, against the Python reference (tools/animcook/anicook/villagergraph.py;
// see run.sh, gen_villager_cases.py): every case's merged bytes, report and entered ids, byte for byte and field for field (the report's
// key order too), then what only the port has (the lab switch), and the time on the game's graphs when the cases hold them.
//   test_villager <cases dir>
// No game process, no Wine.
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>

#include "blob.h"
#include "merge.h"
#include "nlohmann/json.hpp"
#include "typedb.h"
#include "villager.h"

using namespace kpa;
using json = nlohmann::json;
using ojson = nlohmann::ordered_json;

namespace {

int g_failed = 0, g_passed = 0;

bool check(const std::string& name, bool ok, const std::string& detail = "") {
    (ok ? g_passed : g_failed)++;
    if (!ok) std::printf("FAIL %s%s%s\n", name.c_str(), detail.empty() ? "" : ": ", detail.c_str());
    return ok;
}
std::string slurp(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}
Bytes slurp_bytes(const std::string& p) {
    const std::string s = slurp(p);
    return Bytes(s.begin(), s.end());
}
std::string first_diff(const Bytes& a, const Bytes& b) {
    for (size_t i = 0; i < std::min(a.size(), b.size()); ++i)
        if (a[i] != b[i]) return "first difference at byte " + std::to_string(i) + " of " + std::to_string(a.size()) + "/" + std::to_string(b.size());
    return "sizes " + std::to_string(a.size()) + " and " + std::to_string(b.size());
}
std::string diff(const ojson& want, const ojson& got) {
    const json patch = json::diff(json::parse(want.dump()), json::parse(got.dump()));
    std::string s = patch.empty() ? "(same values, another key order)" : patch.dump();
    return s.size() > 1500 ? s.substr(0, 1500) + "..." : s;
}

std::map<std::string, std::unique_ptr<TypeDb>> g_types;
const TypeDb* types_of(const std::string& path) {
    auto& t = g_types[path];
    if (!t) {
        t = std::make_unique<TypeDb>();
        std::string why;
        if (!TypeDb::from_json(slurp(path), t.get(), &why)) {
            std::printf("FAIL types %s: %s\n", path.c_str(), why.c_str());
            ++g_failed;
            t.reset();
            return nullptr;
        }
    }
    return t.get();
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: test_villager <cases dir>\n");
        return 2;
    }
    const std::string dir = argv[1];
    const ojson cases = ojson::parse(slurp(dir + "/villager-cases.json"));
    const TypeDb* bundled = nullptr;
    const Bytes* synth_v = nullptr;
    const Bytes* synth_p = nullptr;
    std::vector<std::unique_ptr<Bytes>> keep;
    for (const ojson& c : cases["cases"]) {
        const std::string name = c["name"].get<std::string>();
        const TypeDb* types = types_of(c["types"].get<std::string>());
        if (!types) continue;
        auto load = [&](const char* key) -> const Bytes* {
            if (c[key].is_null()) return nullptr;
            keep.push_back(std::make_unique<Bytes>(slurp_bytes(dir + "/" + c[key].get<std::string>())));
            return keep.back().get();
        };
        const Bytes* v = load("villager");
        const Bytes* p = load("player");
        const VillagerMergeResult r = merge_villager(v, p, *types);
        check("villager " + name + ": report", r.report == c["report"], diff(c["report"], r.report));
        if (c["merged"].is_null()) {
            check("villager " + name + ": no graph", !r.graph.has_value());
        } else {
            const Bytes want = slurp_bytes(dir + "/" + c["merged"].get<std::string>());
            check("villager " + name + ": bytes", r.graph && *r.graph == want, r.graph ? first_diff(want, *r.graph) : "no graph");
        }
        std::vector<uint32_t> entered;
        for (const auto& x : c["entered"]) entered.push_back(x.get<uint32_t>());
        check("villager " + name + ": entered ids", r.entered == entered, std::to_string(r.entered.size()) + " of " + std::to_string(entered.size()));
        if (name == "synthetic") bundled = types, synth_v = v, synth_p = p;
        if (name == "the game's graphs" && r.graph) {
            double best = 1e300;
            for (int i = 0; i < 3; ++i) best = std::min(best, merge_villager(v, p, *types).ms);
            std::printf("TIME villager merge, the game's graphs: %.1f ms wall (best of 3), %zu -> %zu bytes, %zu entered ids\n", best, v->size(), r.graph->size(),
                        r.entered.size());
        }
    }
    if (bundled && synth_v && synth_p) {
        // the lab switch: a field the merge writes taken as missing
        const VillagerMergeResult off = merge_villager(synth_v, synth_p, *bundled, "hierarchy");
        check("villager lab switch: off", !off.graph && off.report["graph"] == "off");
        check("villager lab switch: the reason names the field", off.report["reason"].get<std::string>().find("has no field hierarchy") != std::string::npos,
              off.report["reason"].dump());
        const VillagerMergeResult a = merge_villager(synth_v, synth_p, *bundled), b = merge_villager(synth_v, synth_p, *bundled);
        check("villager merge twice: the same bytes", a.graph && b.graph && *a.graph == *b.graph);
        check("villager node ids", villager_node_id("machine") == fnv1a(std::string_view("kiln.villager.machine")) &&
                                       villager_node_id("walkrun.a") == fnv1a(std::string_view("kiln.villager.walkrun.a")) &&
                                       villager_node_id("walkrun.b") == fnv1a(std::string_view("kiln.villager.walkrun.b")) &&
                                       villager_node_id("run.a") == fnv1a(std::string_view("kiln.villager.run.a")) &&
                                       villager_node_id("run.b") == fnv1a(std::string_view("kiln.villager.run.b")) &&
                                       villager_node_id("run.list") == fnv1a(std::string_view("kiln.villager.run.list")));
    } else {
        check("villager cases: the synthetic case is there", false);
    }
    std::printf("villager: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed ? 1 : 0;
}
