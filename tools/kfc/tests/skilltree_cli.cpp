// SPDX-License-Identifier: MIT
// Runs kiln.skills' tree builder (native/services/skills/tree.cpp, the code kiln-skills.dll runs at boot) on the game's own
// SkillTreeResource, for tools/kfc/tests/test_skilltree_slots.py.
//   skilltree_cli <resource.bin> <definitions.json> [--no-shadow|--shadow] [<built.bin>]
// definitions.json: [{"mod": "<owner id>", "node": {<a node of skills/*.json>}} or {"mod", "edit": {<an edit of a game node>}}, ...]
// stdout: {"nodes": [{"name", "id", "state", "shadow", "index", "levelIndex", "error"}], "edits": [{"node", "state", "error",
// "notes"}], "shadowNodes", "freeLevels", "problems", "verify" (the round-trip check), "repair", "hidden", "removedLinks"}
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "save_repair.h"
#include "tree.h"

using namespace kiln::skills;

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    std::ifstream res(argv[1], std::ios::binary);
    const std::vector<uint8_t> v((std::istreambuf_iterator<char>(res)), {});
    std::ifstream df(argv[2], std::ios::binary);
    const json in = json::parse(df);
    const bool shadow_ok = !(argc > 3 && std::strcmp(argv[3], "--no-shadow") == 0);
    std::vector<std::unique_ptr<Def>> owned;
    std::vector<Def*> defs;
    std::vector<std::unique_ptr<EditDef>> owned_edits;
    std::vector<EditDef*> edits;
    std::vector<json> lists;  // {"list": [["0x<id>", level], ...]}: a character's saved nodes, for the login guard's repair
    for (const json& e : in) {
        if (e.contains("list")) {
            lists.push_back(e.at("list"));
            continue;
        }
        if (e.contains("edit")) {
            auto x = std::make_unique<EditDef>();
            std::string why;
            if (!parse_edit(e.at("edit"), x.get(), &why)) {
                std::cerr << "bad edit: " << why << "\n";
                return 3;
            }
            x->owner_id = e.at("mod").get<std::string>();
            x->seq = owned_edits.size();
            edits.push_back(x.get());
            owned_edits.push_back(std::move(x));
            continue;
        }
        auto d = std::make_unique<Def>();
        std::string why;
        if (!parse_node(e.at("node"), &d->node, &why)) {
            std::cerr << "bad node: " << why << "\n";
            return 3;
        }
        d->owner_id = e.at("mod").get<std::string>();
        d->source = "test";
        defs.push_back(d.get());
        owned.push_back(std::move(d));
    }
    const Built b = build(v.data(), v.size(), defs, false, true, shadow_ok, nullptr, &edits);
    json out;
    out["ok"] = b.ok;
    out["vanilla"] = b.vanilla_nodes;
    out["shadowNodes"] = b.shadow_nodes;
    out["freeLevels"] = b.free_levels;
    out["problems"] = b.problems;
    out["nodes"] = json::array();
    for (const Def* d : defs)
        out["nodes"].push_back({{"name", d->node.name}, {"id", hex32(d->node.id)}, {"state", static_cast<int>(d->state)}, {"shadow", d->shadow},
                                {"index", d->index}, {"levelIndex", d->level_index}, {"mod", d->owner_id}, {"error", d->error}});
    out["edits"] = json::array();
    for (const EditDef* x : edits)
        out["edits"].push_back({{"node", hex32(x->node)}, {"state", x->state}, {"error", x->error}, {"notes", x->notes}, {"mod", x->owner_id}});
    out["verify"] = verify(v.data(), v.size(), b.bytes.data(), b.bytes.size(), &b.edited);
    out["repair"] = b.repair;
    out["hidden"] = b.hidden_nodes;
    out["removedLinks"] = b.removed_links;
    out["nodeCount"] = b.nodes;
    out["linkCount"] = b.links;
    std::set<uint32_t> shadow;
    for (const ShadowNode& s : b.shadow) shadow.insert(s.id);
    out["layout"] = layout_digest(b.bytes.data(), b.bytes.size(), &shadow);
    out["vanillaClients"] = vanilla_mismatch(v.data(), v.size(), b.bytes.data(), b.bytes.size(), &shadow);
    out["plans"] = json::array();
    const repair::Graph g = repair::make_graph(b.graph);
    for (const json& l : lists) {
        std::vector<uint32_t> ids(256, 0);
        std::vector<uint8_t> lv(256, 0);
        for (size_t k = 0; k < l.size() && k < 256; ++k) {
            ids[k] = static_cast<uint32_t>(std::stoul(l[k][0].get<std::string>(), nullptr, 16));
            lv[k] = static_cast<uint8_t>(l[k][1].get<int>() << 5);
        }
        const repair::Plan p = repair::plan(g, ids.data(), lv.data(), 256);
        json r = {{"strip", json::array()}, {"levels", json::array()}};
        for (int slot : p.strip) r["strip"].push_back(hex32(ids[slot]));
        for (auto& [slot, byte] : p.levels) r["levels"].push_back({hex32(ids[slot]), byte >> 5});
        out["plans"].push_back(r);
    }
    if (argc > 4) {  // the built bytes, for a second reader (kfc's reflection decoder)
        std::ofstream o(argv[4], std::ios::binary);
        o.write(reinterpret_cast<const char*>(b.bytes.data()), static_cast<std::streamsize>(b.bytes.size()));
    }
    std::cout << out.dump() << "\n";
    return 0;
}
