// SPDX-License-Identifier: MIT
// Included by ui_values_test.cpp after ui_values_sockets_test.inc: ui.gemforge.sources (gemforge_sources), a server's
// offered chest gems in the GEMS grid. The grid link, the selected-row resolve and the two price tests run against a
// fake game array, a fake state block and a fake frame; "game memory" is this process's. Two code shapes: client
// 26430625's (the price tests compare esi, the material summed inline, r10d the material; the selected view at
// rbp-0x20) and the one since client 27054636 (each price test right after a call of stations/client.UiAvailableCount:
// ecx the material at the call, eax the count at its return; the selected view at rbp-0x10).
namespace src_test {
using Grid = void (*)(void*, void*, void*, void*, float, uint8_t);
struct Seen {
    int calls = 0;
    uint64_t data = 0, count = 0;
    void* header = nullptr;
    std::vector<uint8_t> rows;
} seen;
void fake_grid(void*, void* header, void*, void*, float, uint8_t) {
    ++seen.calls;
    seen.header = header;
    std::memcpy(&seen.data, header, 8);
    std::memcpy(&seen.count, static_cast<uint8_t*>(header) + 8, 8);
    seen.rows.assign(reinterpret_cast<const uint8_t*>(seen.data), reinterpret_cast<const uint8_t*>(seen.data) + seen.count * 0x48);
}
// The exe file's bytes of the fixture's "code" (a copy taken when the fixture is built: a later live edit differs).
const uint8_t* live_base = nullptr;
std::vector<uint8_t> file;
bool file_ok = true;
bool file_bytes(uintptr_t at, uint8_t* out, size_t n) {
    const auto base = reinterpret_cast<uintptr_t>(live_base);
    if (!file_ok || !live_base || at < base || at + n > base + file.size()) return false;
    std::memcpy(out, file.data() + (at - base), n);
    return true;
}
// A call rel32 at `at` (in the fixture's code) to `target`.
void put_call(std::vector<uint8_t>& code, size_t at, uintptr_t target) {
    code[at] = 0xE8;
    const auto rel = static_cast<int32_t>(static_cast<intptr_t>(target) - static_cast<intptr_t>(addr(code.data()) + at + 5));
    std::memcpy(code.data() + at + 1, &rel, 4);
}
}  // namespace src_test

struct SourcesFixture {
    // the three sites' measured bytes, in "code" the fake symbols point at
    std::vector<uint8_t> code = std::vector<uint8_t>(0x200, 0xCC);
    uintptr_t resolve = 0, slot = 0, upgrade = 0, avail = 0;
    bool counted = false;  // the shape since client 27054636
    int view = -0x20;      // the selected view's frame slot, rbp-relative
    std::vector<uint8_t> game = std::vector<uint8_t>(0x48 * 2);  // the game's GEMS array: two of the player's own rows
    uint64_t header[4]{};
    uint8_t state[0x100]{};
    uint8_t frame[0x80]{};  // rbp points at frame + 0x40: the selected view at rbp-0x20, its item at rbp-0x18
    KilnOwner owner = 0;
    explicit SourcesFixture(bool row = true, bool count_call = false) : counted(count_call), view(count_call ? -0x10 : -0x20) {
        fake::reset();
        if (row) fake::rows.insert("ui.gemforge.sources");
        // the view copy's last movsd lands at the view's slot + 0x40 (rbp+0x20 on 26430625, rbp+0x30 since 27054636)
        const uint8_t tail[] = {0xF2, 0x0F, 0x10, 0x42, 0x40, 0xF2, 0x0F, 0x11, 0x45, static_cast<uint8_t>(view + 0x40)};
        std::memcpy(code.data() + 0x40 - sizeof tail, tail, sizeof tail);
        const uint8_t r[] = {0x48, 0x8B, 0x05};
        std::memcpy(code.data() + 0x40, r, sizeof r);
        avail = addr(code.data()) + 0x1c0;  // stations/client.UiAvailableCount
        if (!counted) {
            const uint8_t s[] = {0x41, 0x3B, 0xF7, 0x0F, 0x93, 0x44, 0x24, 0x51};
            std::memcpy(code.data() + 0x100, s, sizeof s);
            const uint8_t u[] = {0x45, 0x3B, 0x66, 0x08, 0x73, 0x09, 0x41, 0x3B, 0xF7, 0x72, 0x04};
            std::memcpy(code.data() + 0x180, u, sizeof u);
        } else {
            // call UiAvailableCount; cmp eax, r15d; setae [rbp-0x4f] / call; cmp r12d, [r14+8]; jae; cmp eax, r15d; jb
            src_test::put_call(code, 0x100 - 5, avail);
            const uint8_t s[] = {0x41, 0x3B, 0xC7, 0x0F, 0x93, 0x45, 0xB1};
            std::memcpy(code.data() + 0x100, s, sizeof s);
            src_test::put_call(code, 0x180 - 5, avail);
            const uint8_t u[] = {0x45, 0x3B, 0x66, 0x08, 0x73, 0x09, 0x41, 0x3B, 0xC7, 0x72, 0x04};
            std::memcpy(code.data() + 0x180, u, sizeof u);
        }
        resolve = addr(code.data()) + 0x40;
        slot = addr(code.data()) + 0x100;
        upgrade = addr(code.data()) + 0x180;
        fake::symbols["ui/GemForgeGrid"] = 0x140caefc0ull;
        fake::symbols["ui/GemForgeMenu"] = resolve - 0x416;
        fake::symbols["ui/GemForgeActions"] = slot - 0x44c;
        fake::symbols["ui/GemForgeSelectResolve"] = resolve;
        fake::symbols["ui/GemForgeAffordSlot"] = slot;
        fake::symbols["ui/GemForgeAffordUpgrade"] = upgrade;
        fake::symbols["stations/client.UiAvailableCount"] = avail;  // resolves on every client (the call shape uses it)
        // the view's fields as every client has them (sigdb ui/view.*; since 0.2.0-dev.32.16 the sources read them all)
        const std::pair<const char*, int64_t> view_fields[] = {
            {"ui/view.stride", 0x48}, {"ui/view.inventoryPage", 0}, {"ui/view.slotIndex", 4}, {"ui/view.item", 8},
            {"ui/view.count", 0x10},  {"ui/view.pide", 0x14},       {"ui/view.level", 0x24},  {"ui/view.rarity", 0x2c}};
        for (const auto& [name, at] : view_fields) fake::constants[name] = at;
        fake::constants["ui/gemforge.selected"] = 0x10;
        fake::constants["ui/gemforge.selectedView"] = static_cast<uint8_t>(view);  // the raw disp8 sigdb captures
        // the view copy's last store before the resolve (sigdb ui/gemforge.selectedViewLast, a raw disp8): slot + 0x40
        fake::constants["ui/gemforge.selectedViewLast"] = static_cast<uint8_t>(view + 0x40);
        env().gemforge_abi = +[] { return true; };
        // the client's catalog: 110..113 are gems (WeaponGem 15), 200 a sword (Weapons 2), anything else unknown
        env().item_category = +[](uint32_t item, uint8_t* cat) {
            if (item >= 110 && item <= 113) return *cat = 15, 1;
            if (item == 200) return *cat = 2, 1;
            return 0;
        };
        fake::client.session = 3;
        fake::client.local_player = 77;
        fake::ticks = 10000;
        owner = fake::owner("kiln.ui.values");
        fill_view_bytes(game.data(), 0x5000, 2, 110, 1, 901, 0, 0);
        fill_view_bytes(game.data() + 0x48, 0x5000, 3, 111, 1, 902, 0, 0);
        header[0] = addr(game.data());
        header[1] = 2;
        header[2] = 2;
        src_test::live_base = code.data();
        src_test::file = code;
        src_test::file_ok = true;
        env().file_bytes = &src_test::file_bytes;
    }
    static KilnUiGemForgeSource row(uint32_t page, uint8_t slot, uint32_t item, uint32_t pide, uint32_t level, uint8_t group = 0) {
        KilnUiGemForgeSource r{};
        r.size = sizeof r;
        r.page = page;
        r.slot = slot;
        r.item = item;
        r.pide = pide;
        r.level = level;
        r.rarity = 2;
        r.group = group;
        r.token = 0xabc0 + pide;
        r.expires_ms = 20000;
        return r;
    }
    KilnResult set(std::initializer_list<KilnUiGemForgeSource> rows, std::initializer_list<KilnUiGemForgePayer> payers = {}) {
        std::vector<KilnUiGemForgeSource> r(rows);
        std::vector<KilnUiGemForgePayer> p(payers);
        return T()->gemforge_sources(owner, r.data(), static_cast<uint32_t>(r.size()), p.data(), static_cast<uint32_t>(p.size()));
    }
    const fake::Raw* raw() const {
        for (const auto& r : fake::raws)
            if (r.label == "ui.values/GemForgeSources") return &r;
        return nullptr;
    }
    KilnMidFn mid(const char* label) const {
        for (const auto& m : fake::mids)
            if (m.label == label) return m.fn;
        return nullptr;
    }
    // the grid as the game calls it (GEMS role unless weapons)
    void draw(uint8_t weapons = 0) {
        src_test::seen = {};
        const auto* r = raw();
        if (!r) return src_test::fake_grid(nullptr, header, nullptr, nullptr, 0, weapons);
        *r->original = reinterpret_cast<void*>(&src_test::fake_grid);
        reinterpret_cast<src_test::Grid>(r->fn)(nullptr, header, nullptr, nullptr, 0.5f, weapons);
    }
    // the selected view in the fake frame (rbp = frame + 0x40)
    uint8_t* selected() { return frame + 0x40 + view; }
    uint32_t selected_u32(size_t at) {
        uint32_t v = 0;
        std::memcpy(&v, selected() + at, 4);
        return v;
    }
    // the selected-row resolve with `key` at state+0x10 and the game's found item (0: not found)
    KilnRegisters resolve_with(uint32_t page, uint8_t slot_index, uint32_t found_item) {
        std::memset(state, 0, sizeof state);
        std::memset(frame, 0xEE, sizeof frame);
        put(state, 0x10, page);
        state[0x14] = slot_index;
        put(selected(), 8, found_item);
        KilnRegisters regs{};
        regs.rdi = addr(state);
        regs.rbp = addr(frame) + 0x40;
        regs.rcx = found_item;
        if (auto fn = mid("ui.values/GemForgeSelectResolve")) fn(&regs, nullptr);
        return regs;
    }
    uint32_t price(const char* label, uint32_t page, uint8_t slot_index, uint32_t material, uint32_t have) {
        std::memset(state, 0, sizeof state);
        put(state, 0x10, page);
        state[0x14] = slot_index;
        KilnRegisters regs{};
        regs.r13 = addr(state);
        regs.r10 = material;
        regs.rsi = have;
        if (auto fn = mid(label)) fn(&regs, nullptr);
        return static_cast<uint32_t>(regs.rsi);
    }
    // the call shape's price test: the UiAvailableCount call (rcx the material; skipped when !call), then its return
    // (rax the game's count, rcx clobbered by the callee)
    uint32_t counted_price(const char* label, uint32_t page, uint8_t slot_index, uint32_t material, uint32_t game,
                           bool call = true) {
        std::memset(state, 0, sizeof state);
        put(state, 0x10, page);
        state[0x14] = slot_index;
        KilnRegisters regs{};
        regs.r13 = addr(state);
        regs.rsi = 0x5150;  // the stock map (not read)
        if (call) {
            regs.rcx = material;
            if (auto fn = mid((std::string(label) + "Count").c_str())) fn(&regs, nullptr);
        }
        regs.rcx = 0xdead;
        regs.r10 = 0xdead;
        regs.rax = game;
        if (auto fn = mid(label)) fn(&regs, nullptr);
        return static_cast<uint32_t>(regs.rax);
    }
};

KilnUiGemForgePayer payer(uint8_t group, uint32_t item, uint32_t count, bool player_first = false) {
    KilnUiGemForgePayer p{};
    p.size = sizeof p;
    p.group = group;
    p.item = item;
    p.count = count;
    p.player_first = player_first;
    return p;
}

// Since client 27054636 each price test follows a call of stations/client.UiAvailableCount (the bag plus, while the
// player stands in a base, the base's Magic-chest stock): a mid hook on the call takes its material argument, the one
// at its return answers eax; the selected view sits at rbp-0x10.
void sources_counted_tests() {
    {
        SourcesFixture f(true, true);
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 112, 1201, 3, 1), SourcesFixture::row(0x9001, 4, 113, 1202, 7)}) == KILN_OK,
              "sources (call shape): the first rows install the hooks");
        CHECK(f.raw() && fake::mids.size() == 5, "sources (call shape): the grid link and five mids");
        const bool where = fake::mids.size() == 5 && fake::mids[0].target == f.resolve && fake::mids[1].target == f.slot - 5 &&
                           fake::mids[2].target == f.slot && fake::mids[3].target == f.upgrade - 5 && fake::mids[4].target == f.upgrade;
        CHECK(where, "sources (call shape): the resolve, each count call and the price test at its return");
        f.draw();
        CHECK(src_test::seen.count == 4, "sources (call shape): the grid draws the chest rows");

        KilnRegisters r = f.resolve_with(0x9001, 4, 0);
        CHECK(f.selected_u32(8) == 113 && f.selected_u32(0x14) == 1202 && r.rcx == 113 && f.frame[0x40 - 0x20] == 0xEE,
              "sources (call shape): the offered view goes to rbp-0x10 (nothing written at the old slot)");
        r = f.resolve_with(0x5000, 2, 110);
        CHECK(f.selected_u32(8) == 110 && r.rcx == 110, "sources (call shape): a key the model resolved is left alone");

        CHECK(f.counted_price("ui.values/GemForgeAffordUpgrade", 0x9001, 1, 0x2b0cf1d5, 3) == 3,
              "sources (call shape): before the server said what the payers hold, the game's count");
        KilnUiGemForgeSourcesState st{};
        st.size = sizeof st;
        CHECK(T()->gemforge_sources_state(&st) == KILN_OK && st.wanted_count == 1 && st.wanted[0] == 0x2b0cf1d5,
              "sources (call shape): the call's material is the one wanted");
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 112, 1201, 3, 1), SourcesFixture::row(0x9001, 4, 113, 1202, 7)},
                    {payer(1, 0x2b0cf1d5, 40)}) == KILN_OK, "sources (call shape): the server's payer counts arrive");
        CHECK(f.counted_price("ui.values/GemForgeAffordSlot", 0x9001, 1, 0x2b0cf1d5, 3) == 40 &&
                  f.counted_price("ui.values/GemForgeAffordUpgrade", 0x9001, 1, 0x2b0cf1d5, 55) == 40,
              "sources (call shape): a chest row of a payer group: have = what the group holds, whatever the game counted");
        CHECK(f.counted_price("ui.values/GemForgeAffordSlot", 0x9001, 1, 0x11111111, 3) == 3,
              "sources (call shape): another material than the payer row's: the game's count");
        CHECK(f.counted_price("ui.values/GemForgeAffordSlot", 0x9001, 4, 0x2b0cf1d5, 3) == 3,
              "sources (call shape): a row the player pays for: the game's count");
        CHECK(f.counted_price("ui.values/GemForgeAffordSlot", 0x5000, 2, 0x2b0cf1d5, 3) == 3,
              "sources (call shape): the player's own gem: the game's count");
        CHECK(f.counted_price("ui.values/GemForgeAffordSlot", 0x9001, 1, 0x2b0cf1d5, 3, false) == 3,
              "sources (call shape): no material taken at the call: the game's count");
        CHECK(f.counted_price("ui.values/GemForgeAffordSlot", 0x9001, 1, 0x2b0cf1d5, 3) == 40 &&
                  f.counted_price("ui.values/GemForgeAffordUpgrade", 0x9001, 1, 0x2b0cf1d5, 3, false) == 3,
              "sources (call shape): a call's material answers its own return only");
        // player first: the game's count holds the bag and, in a base, the base's Magic chests, the very payers of
        // PlayerThenBaseStorage; Kiln shows the greater of it and what the server says the base holds
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 112, 1201, 3, 1)}, {payer(1, 0x2b0cf1d5, 40, true)}) == KILN_OK &&
                  f.counted_price("ui.values/GemForgeAffordUpgrade", 0x9001, 1, 0x2b0cf1d5, 3) == 40 &&
                  f.counted_price("ui.values/GemForgeAffordUpgrade", 0x9001, 1, 0x2b0cf1d5, 45) == 45,
              "sources (call shape): player first: the greater of the game's count and the base's (never both added)");
        st = {};
        st.size = sizeof st;
        T()->gemforge_sources_state(&st);
        CHECK(st.priced >= 3 && st.resolved >= 1 && st.injected >= 1, "sources (call shape): the state counts what the hooks did");
    }
    {
        SourcesFixture f(true, true);
        src_test::put_call(f.code, 0x100 - 5, f.avail + 0x10);  // the Insert test's call goes elsewhere
        src_test::file = f.code;
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 110, 1201, 3)}) == KILN_ERR_UNAVAILABLE && fake::mids.empty() && fake::raws.empty(),
              "sources (call shape): a price test not right after a call of UiAvailableCount: off");
    }
    {
        SourcesFixture f(true, true);
        fake::symbols.erase("stations/client.UiAvailableCount");
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 110, 1201, 3)}) == KILN_ERR_UNAVAILABLE && fake::mids.empty(),
              "sources (call shape): UiAvailableCount not resolved: off");
    }
    {
        SourcesFixture f(true, true);
        src_test::put_call(f.code, 0x180 - 5, f.avail + 0x40);  // another module redirected the live Upgrade call
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 110, 1201, 3)}) == KILN_ERR_UNAVAILABLE && fake::mids.empty() &&
                  !fake::rows_off.empty() && fake::rows_off.back() == "ui.gemforge.sources",
              "sources (call shape): a live call that is not the file's (a foreign redirect): off, the row reported off");
    }
    {
        SourcesFixture f(true, true);
        f.code[0x100] = 0xE9;  // a foreign detour on the Insert test at the call's return
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 110, 1201, 3)}) == KILN_ERR_UNAVAILABLE && fake::mids.empty(),
              "sources (call shape): live bytes at the return that are not the file's: off");
    }
    {
        SourcesFixture f(true, true);
        src_test::file_ok = false;  // the exe file's code is not at hand (sigdb's live fallback)
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 110, 1201, 3)}) == KILN_ERR_UNAVAILABLE && fake::mids.empty(),
              "sources (call shape): without the file's bytes the calls cannot be proven: off");
    }
    {
        SourcesFixture f(true, true);
        fake::constants["ui/gemforge.selectedView"] = 0xe0;  // client 26430625's slot on this build's copy
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 110, 1201, 3)}) == KILN_ERR_UNAVAILABLE && fake::mids.empty(),
              "sources (call shape): a captured view slot the resolve's copy does not fill: off");
    }
    {
        SourcesFixture f(true, true);
        fake::hook_result = KILN_ERR_INTERNAL;
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 110, 1201, 3)}) == KILN_ERR_UNAVAILABLE, "sources (call shape): a refused hook: off");
        fake::hook_result = KILN_OK;
    }
}

// GitHub #210: linked crafting sources on the Gem Forge's Insert and Upgrade price tests (gemforge_linked_stock), alone
// and composed with ui.gemforge.sources in either install order.
void sources_linked_stock_tests() {
    static_assert(offsetof(KilnUiValuesApi, gemforge_linked_stock) == 152 && sizeof(KilnUiValuesApi) >= 160);  // tooltip_values_flags follows (kiln#249)
    // 1. Linked stock alone (no OfferChestGems, call shape): raises both Insert and Upgrade price tests for player's own gems.
    {
        SourcesFixture f(false, true);  // ui.gemforge.sources row OFF: linked stock must not depend on chest-gem offers
        CHECK(T()->gemforge_linked_stock != nullptr, "linked gem stock: table slot present");
        if (!T()->gemforge_linked_stock) return;
        CHECK(T()->gemforge_linked_stock(2, nullptr, 0) == KILN_ERR_INVALID_ARGUMENT &&
                  T()->gemforge_linked_stock(1, nullptr, 1) == KILN_ERR_INVALID_ARGUMENT,
              "linked gem stock: bad arguments refused");
        const KilnUiGemForgeStock zero[] = {{0, 10}};
        CHECK(T()->gemforge_linked_stock(1, zero, 1) == KILN_ERR_INVALID_ARGUMENT, "linked gem stock: item 0 refused");
        const KilnUiGemForgeStock rows[] = {{0x2b0cf1d5, 25}, {0x33333333, 0x7ffffff0}};
        CHECK(T()->gemforge_linked_stock(1, rows, 2) == KILN_OK, "linked gem stock: installs price hooks alone");
        CHECK(fake::raws.empty() && fake::mids.size() == 4, "linked gem stock: only the 4 price-test mids installed (no grid/resolve)");
        CHECK(f.counted_price("ui.values/GemForgeAffordSlot", 0x5000, 2, 0x2b0cf1d5, 0) == 25 &&
                  f.counted_price("ui.values/GemForgeAffordUpgrade", 0x5000, 2, 0x2b0cf1d5, 5) == 30,
              "linked gem stock: player's own gem adds linked essence on Insert and Upgrade (also with 0 in bag/base)");
        CHECK(f.counted_price("ui.values/GemForgeAffordSlot", 0x5000, 2, 0x33333333, 50) == 0x7fffffffu,
              "linked gem stock: saturates cleanly without overflow");
        CHECK(f.counted_price("ui.values/GemForgeAffordSlot", 0x5000, 2, 0x99999999, 7) == 7,
              "linked gem stock: unrelated material keeps the game's count");
        // Another client world drops stale linked stock
        fake::client.session = 4;
        CHECK(f.counted_price("ui.values/GemForgeAffordSlot", 0x5000, 2, 0x2b0cf1d5, 3) == 3,
              "linked gem stock: world change drops stale linked stock");
        fake::client.session = 3;
        CHECK(T()->gemforge_linked_stock(1, rows, 2) == KILN_OK && T()->gemforge_linked_stock(0, nullptr, 0) == KILN_OK &&
                  f.counted_price("ui.values/GemForgeAffordSlot", 0x5000, 2, 0x2b0cf1d5, 3) == 3,
              "linked gem stock: on=0 clears back to the game's count");
        const KilnUiGemForgeStock dup_zero[] = {{0x2b0cf1d5, 25}, {0x2b0cf1d5, 0}};
        CHECK(T()->gemforge_linked_stock(1, dup_zero, 2) == KILN_OK &&
                  f.counted_price("ui.values/GemForgeAffordSlot", 0x5000, 2, 0x2b0cf1d5, 3) == 3,
              "linked gem stock: trailing count 0 clears earlier row for the same item");
    }
    // 2. Install order A: linked stock FIRST, then OfferChestGems (must NOT conflict on src_counted_live or double-hook!).
    {
        SourcesFixture f(true, true);
        const KilnUiGemForgeStock linked[] = {{0x2b0cf1d5, 25}};
        CHECK(T()->gemforge_linked_stock(1, linked, 1) == KILN_OK && fake::mids.size() == 4,
              "linked + offers (linked first): price hooks go in first");
        // Simulate SafetyHook's live detour bytes on the already-hooked price sites
        f.code[0x100 - 5] = 0xE9;
        f.code[0x100] = 0xE9;
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 112, 1201, 3, 1), SourcesFixture::row(0x9001, 4, 113, 1202, 7, 0)},
                    {payer(1, 0x2b0cf1d5, 40)}) == KILN_OK,
              "linked + offers (linked first): OfferChestGems installs cleanly reusing already-installed price hooks");
        CHECK(fake::raws.size() == 1 && fake::mids.size() == 5,
              "linked + offers (linked first): grid + resolve added, price hooks NOT duplicated (5 mids total)");
        // Offered gem with default payer (group 0) DOES get linked essence; explicit payer (group 1) does NOT!
        CHECK(f.counted_price("ui.values/GemForgeAffordSlot", 0x9001, 4, 0x2b0cf1d5, 3) == 28 &&
                  f.counted_price("ui.values/GemForgeAffordUpgrade", 0x9001, 4, 0x2b0cf1d5, 0) == 25,
              "linked + offers: offered gem with default payer (group 0) counts linked essence");
        CHECK(f.counted_price("ui.values/GemForgeAffordSlot", 0x9001, 1, 0x2b0cf1d5, 3) == 40 &&
                  f.counted_price("ui.values/GemForgeAffordUpgrade", 0x9001, 1, 0x2b0cf1d5, 3) == 40,
              "linked + offers: offered gem with explicit payer (group 1) uses payer only (never adds linked stock)");
        CHECK(f.counted_price("ui.values/GemForgeAffordSlot", 0x5000, 2, 0x2b0cf1d5, 3) == 28,
              "linked + offers: player's own gem counts linked essence");
        // Explicit payer with uncovered material keeps game count (never falls through to linked stock)
        CHECK(f.counted_price("ui.values/GemForgeAffordSlot", 0x9001, 1, 0x44444444, 3) == 3,
              "linked + offers: explicit payer with uncovered material keeps game count");
    }
    // 3. Install order B: OfferChestGems FIRST, then linked stock.
    {
        SourcesFixture f(true, true);
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 112, 1201, 3, 1), SourcesFixture::row(0x9001, 4, 113, 1202, 7, 0)},
                    {payer(1, 0x2b0cf1d5, 40)}) == KILN_OK && fake::mids.size() == 5,
              "linked + offers (offers first): OfferChestGems installs grid, resolve, and 4 price mids");
        f.code[0x100 - 5] = 0xE9;
        const KilnUiGemForgeStock linked[] = {{0x2b0cf1d5, 19}};
        CHECK(T()->gemforge_linked_stock(1, linked, 1) == KILN_OK && fake::mids.size() == 5,
              "linked + offers (offers first): linked stock reuses installed price hooks with no duplicate mids");
        CHECK(f.counted_price("ui.values/GemForgeAffordSlot", 0x9001, 4, 0x2b0cf1d5, 2) == 21 &&
                  f.counted_price("ui.values/GemForgeAffordSlot", 0x9001, 1, 0x2b0cf1d5, 2) == 40 &&
                  f.counted_price("ui.values/GemForgeAffordUpgrade", 0x5000, 2, 0x2b0cf1d5, 0) == 19,
              "linked + offers (offers first): default-payer offer + player gem add linked, explicit payer keeps 40");
    }
    // 4. Foreign patch on price test refuses linked stock and leaves no hooks installed.
    {
        SourcesFixture f(true, true);
        f.code[0x100] = 0xE9;
        const KilnUiGemForgeStock linked[] = {{0x2b0cf1d5, 10}};
        CHECK(T()->gemforge_linked_stock(1, linked, 1) == KILN_ERR_UNAVAILABLE && fake::mids.empty(),
              "linked gem stock: foreign detour on price test refuses without hooking");
    }
}

void sources_tests() {
    static_assert(offsetof(KilnUiValuesApi, gemforge_sources) == 112 && offsetof(KilnUiValuesApi, gemforge_sources_state) == 120);
    static_assert(offsetof(KilnUiValuesApi, tooltip_lines_native) == 128);  // the next slot starts where this one ended
    static_assert(sizeof(KilnUiGemForgeSource) == 48 && offsetof(KilnUiGemForgeSource, token) == 32);
    static_assert(sizeof(KilnUiGemForgePayer) == 16 && sizeof(KilnUiGemForgeSourcesState) == 200);
    {
        SourcesFixture f;
        CHECK(T()->header.size == sizeof(KilnUiValuesApi) && T()->gemforge_sources && T()->gemforge_sources_state,
              "sources: the table's size covers gemforge_sources and its state");
        CHECK(f.set({}) == KILN_OK && fake::raws.empty() && fake::mids.empty(), "sources: no rows installs nothing (a vanilla forge)");
        f.draw();
        CHECK(src_test::seen.count == 2 && src_test::seen.header == f.header, "sources: without the hooks the grid gets the game's array");
        CHECK(T()->gemforge_sources(0, nullptr, 0, nullptr, 0) == KILN_ERR_INVALID_ARGUMENT, "sources: owner 0 is refused");
        KilnUiGemForgeSource bad = SourcesFixture::row(0x9001, 8, 110, 1201, 3);
        CHECK(T()->gemforge_sources(f.owner, &bad, 1, nullptr, 0) == KILN_ERR_INVALID_ARGUMENT && fake::raws.empty(),
              "sources: slot 8 is refused before any hook");
        bad = SourcesFixture::row(0, 1, 110, 1201, 3);
        CHECK(T()->gemforge_sources(f.owner, &bad, 1, nullptr, 0) == KILN_ERR_INVALID_ARGUMENT, "sources: page 0 is refused");
        bad = SourcesFixture::row(0x9001, 1, 110, 0, 3);
        CHECK(T()->gemforge_sources(f.owner, &bad, 1, nullptr, 0) == KILN_ERR_INVALID_ARGUMENT, "sources: a row without its item entity is refused");
        KilnUiGemForgePayer bp = payer(0, 0x2b0cf1d5, 9);
        KilnUiGemForgeSource ok = SourcesFixture::row(0x9001, 1, 110, 1201, 3, 1);
        CHECK(T()->gemforge_sources(f.owner, &ok, 1, &bp, 1) == KILN_ERR_INVALID_ARGUMENT, "sources: a payer row of group 0 is refused");
    }
    {
        // review 2026-11-17: a row whose item the client's catalog does not know as a gem is dropped (never drawn)
        SourcesFixture f;
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 112, 1201, 3), SourcesFixture::row(0x9001, 2, 999, 1202, 3),
                     SourcesFixture::row(0x9001, 3, 200, 1203, 3)}) == KILN_OK,
              "sources: rows with an unknown item and a non-gem item are taken as a call");
        KilnUiGemForgeSourcesState st{};
        st.size = sizeof st;
        CHECK(T()->gemforge_sources_state(&st) == KILN_OK && st.rows == 1, "sources: only the row of a known gem is kept");
        f.draw();
        CHECK(src_test::seen.count == 3, "sources: the grid gets the game's two rows and the one known gem");
        env().item_category = +[](uint32_t, uint8_t*) { return -1; };  // no catalog on this client
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 112, 1201, 3)}) == KILN_OK, "sources: without a catalog the call is taken");
        st = {};
        st.size = sizeof st;
        CHECK(T()->gemforge_sources_state(&st) == KILN_OK && st.rows == 0, "sources: without a catalog no row is kept (fail closed)");
    }
    {
        SourcesFixture f(false);
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 110, 1201, 3)}) == KILN_ERR_UNAVAILABLE && fake::raws.empty() && fake::mids.empty(),
              "sources: the row off: refused, nothing hooked");
    }
    {
        SourcesFixture f;
        f.code[0x100] = 0xE9;  // another hook (or another build) on the Insert price test
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 110, 1201, 3)}) == KILN_ERR_UNAVAILABLE && fake::raws.empty() && fake::mids.empty() &&
                  !fake::rows_off.empty() && fake::rows_off.back() == "ui.gemforge.sources",
              "sources: a site whose bytes are not the measured instruction: off, nothing hooked, the row reported off");
        f.code[0x100] = 0x41;
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 110, 1201, 3)}) == KILN_ERR_UNAVAILABLE && fake::raws.empty(),
              "sources: off stays off for the process");
        f.draw();
        CHECK(src_test::seen.header == f.header, "sources: off: the grid gets the game's array");
    }
    {
        SourcesFixture f;
        f.code[0x40 - 2] = 0x00;  // the view copy right before the resolve site is not the measured one
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 110, 1201, 3)}) == KILN_ERR_UNAVAILABLE && fake::mids.empty(),
              "sources: the resolve's view copy differs: off");
    }
    {
        SourcesFixture f;
        fake::constants.erase("ui/gemforge.selectedView");
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 110, 1201, 3)}) == KILN_ERR_UNAVAILABLE && fake::mids.empty(),
              "sources: the selected view's frame slot not captured: off");
    }
    {
        SourcesFixture f;
        fake::constants["ui/gemforge.selectedView"] = 0xf0;  // a slot the view copy before the resolve does not fill
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 110, 1201, 3)}) == KILN_ERR_UNAVAILABLE && fake::mids.empty(),
              "sources: a captured view slot the resolve's copy does not fill: off");
    }
    {
        SourcesFixture f;
        fake::constants.erase("ui/gemforge.selectedViewLast");
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 110, 1201, 3)}) == KILN_ERR_UNAVAILABLE && fake::mids.empty() &&
                  !fake::rows_off.empty() && fake::rows_off.back() == "ui.gemforge.sources",
              "sources: the view copy's last store not captured (sigdb ui/gemforge.selectedViewLast): off, the row reported off");
    }
    {
        SourcesFixture f;
        fake::constants["ui/gemforge.selectedViewLast"] = 0x28;  // the copy ends one qword short of the captured view
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 110, 1201, 3)}) == KILN_ERR_UNAVAILABLE && fake::mids.empty(),
              "sources: a captured last store that does not end the view: off");
    }
    {
        SourcesFixture f;
        src_test::file_ok = false;  // the exe file's code is not at hand (sigdb's live fallback)
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 110, 1201, 3)}) == KILN_ERR_UNAVAILABLE && fake::mids.empty(),
              "sources: client 26430625's shape: without the exe file's bytes the sites cannot be proven: off");
    }
    {
        // Since 0.2.0-dev.32.16 every offset the hooks read and write is the build's: a build whose selection and view
        // fields moved (selected key at +0x18, slot at +6, count +0x18, entity +0x1c, level +0x28, rarity +0x30) is
        // served at its own offsets, never at client 26430625's.
        SourcesFixture f;
        fake::constants["ui/gemforge.selected"] = 0x18;
        fake::constants["ui/view.slotIndex"] = 6;
        fake::constants["ui/view.count"] = 0x18;
        fake::constants["ui/view.pide"] = 0x1c;
        fake::constants["ui/view.level"] = 0x28;
        fake::constants["ui/view.rarity"] = 0x30;
        for (size_t i = 0; i < 2; ++i) {  // the game's own two rows at the moved offsets
            uint8_t* v = f.game.data() + i * 0x48;
            std::memset(v, 0, 0x48);
            put(v, 0, uint32_t{0x5000});
            v[6] = static_cast<uint8_t>(2 + i);
            put(v, 8, uint32_t(110 + i));
        }
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 112, 1201, 3), SourcesFixture::row(0x5000, 3, 111, 902, 1)}) == KILN_OK &&
                  fake::mids.size() == 3,
              "sources (moved layout): installed with the build's offsets");
        f.draw();
        const bool three = src_test::seen.count == 3 && src_test::seen.rows.size() >= 3 * 0x48;
        const uint8_t* mine = three ? src_test::seen.rows.data() + 2 * 0x48 : nullptr;
        uint32_t page = 0, item = 0, count = 0, pide = 0, level = 0;
        if (mine) {
            std::memcpy(&page, mine, 4);
            std::memcpy(&item, mine + 8, 4);
            std::memcpy(&count, mine + 0x18, 4);
            std::memcpy(&pide, mine + 0x1c, 4);
            std::memcpy(&level, mine + 0x28, 4);
        }
        CHECK(three && page == 0x9001 && mine[6] == 1 && item == 112 && count == 1 && pide == 1201 &&
                  level == 3 && mine[0x30] == 2 && mine[4] == 0 && mine[0x2c] == 0,
              "sources (moved layout): the chest row is written at the build's offsets; the player's own key is not added twice");
        std::memset(f.state, 0, sizeof f.state);
        std::memset(f.frame, 0xEE, sizeof f.frame);
        put(f.state, 0x18, uint32_t{0x9001});
        f.state[0x1e] = 1;
        put(f.state, 0x10, uint32_t{0x5000});  // the old place: never read
        f.state[0x14] = 3;
        put(f.selected(), 8, uint32_t{0});
        KilnRegisters regs{};
        regs.rdi = addr(f.state);
        regs.rbp = addr(f.frame) + 0x40;
        if (auto fn = f.mid("ui.values/GemForgeSelectResolve")) fn(&regs, nullptr);
        CHECK(f.selected_u32(8) == 112 && f.selected_u32(0x1c) == 1201 && f.selected()[6] == 1 && regs.rcx == 112,
              "sources (moved layout): the resolve reads the key at the captured selection and fills the view's own fields");
    }
    {
        SourcesFixture f;
        fake::constants["ui/view.slotIndex"] = 8;  // a key field at or after the item: not the key the selection holds
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 110, 1201, 3)}) == KILN_ERR_UNAVAILABLE && fake::mids.empty(),
              "sources: a view key that does not come before the item: off");
    }
    {
        SourcesFixture f;
        fake::constants["ui/view.rarity"] = 0x48;  // outside the view
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 110, 1201, 3)}) == KILN_ERR_UNAVAILABLE && fake::mids.empty(),
              "sources: a view field outside the view: off");
    }
    {
        SourcesFixture f;
        env().gemforge_abi = +[] { return false; };  // a foreign detour on the grid's entry
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 110, 1201, 3)}) == KILN_ERR_UNAVAILABLE && fake::raws.empty(),
              "sources: a grid entry that is not the measured function (and not Kiln's own link): off");
    }
    {
        SourcesFixture f;
        // a server offered two chest gems (one with a payer group) and one the player's own list holds already
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 112, 1201, 3, 1), SourcesFixture::row(0x9001, 4, 113, 1202, 7),
                     SourcesFixture::row(0x5000, 3, 111, 902, 1)}) == KILN_OK,
              "sources: the first rows install the hooks");
        CHECK(f.raw() && f.raw()->target == 0x140caefc0ull && f.raw()->priority < 0 && fake::mids.size() == 3,
              "sources: one grid link after the snapshot's, three mids");
        CHECK(fake::mids[0].target == f.resolve && fake::mids[1].target == f.slot && fake::mids[2].target == f.upgrade,
              "sources: the mids sit on the resolve and the two price tests");
        f.draw();
        auto key = [](const std::vector<uint8_t>& rows, size_t i) {
            uint32_t page = 0;
            std::memcpy(&page, rows.data() + i * 0x48, 4);
            return std::pair<uint32_t, uint8_t>{page, rows[i * 0x48 + 4]};
        };
        CHECK(src_test::seen.calls == 1 && src_test::seen.count == 4 && src_test::seen.header != f.header,
              "sources: the grid draws the game's two rows and the two chest rows (the duplicate key is not added)");
        using Key = std::pair<uint32_t, uint8_t>;
        const bool order = src_test::seen.count == 4 && key(src_test::seen.rows, 0) == Key(0x5000, 2) &&
                           key(src_test::seen.rows, 1) == Key(0x5000, 3) && key(src_test::seen.rows, 2) == Key(0x9001, 1) &&
                           key(src_test::seen.rows, 3) == Key(0x9001, 4);
        CHECK(order, "sources: the player's rows first, in the game's order, then the chest rows");
        uint32_t item = 0, count = 0, pide = 0, level = 0;
        std::memcpy(&item, src_test::seen.rows.data() + 2 * 0x48 + 8, 4);
        std::memcpy(&count, src_test::seen.rows.data() + 2 * 0x48 + 0x10, 4);
        std::memcpy(&pide, src_test::seen.rows.data() + 2 * 0x48 + 0x14, 4);
        std::memcpy(&level, src_test::seen.rows.data() + 2 * 0x48 + 0x24, 4);
        CHECK(item == 112 && count == 1 && pide == 1201 && level == 3 && src_test::seen.rows[2 * 0x48 + 0x2c] == 2,
              "sources: a chest row is the view the game would hold: item, count 1, item entity, level, rarity");
        uint64_t game_count = 0;
        std::memcpy(&game_count, reinterpret_cast<const uint8_t*>(f.header) + 8, 8);
        CHECK(game_count == 2 && f.header[0] == addr(f.game.data()), "sources: the game's own array and header are untouched");
        f.draw(1);
        CHECK(src_test::seen.header == f.header, "sources: the WEAPONS grid is never touched");

        // the selected-row resolve
        KilnRegisters r = f.resolve_with(0x9001, 4, 0);
        CHECK(f.selected_u32(8) == 113 && f.selected_u32(0x14) == 1202 && r.rcx == 113 && f.frame[0x40 - 0x20] != 0xEE,
              "sources: a chest key the model does not hold resolves to its view at rbp-0x20; rcx is its item");
        r = f.resolve_with(0x5000, 2, 110);
        CHECK(f.selected_u32(8) == 110 && r.rcx == 110 && f.frame[0x20] == 0xEE, "sources: a key the player's model resolved is left alone");
        r = f.resolve_with(0x9002, 1, 0);
        CHECK(f.selected_u32(8) == 0 && r.rcx == 0, "sources: an unknown key stays unresolved (as the game)");

        // the price tests: group 1 pays from containers that hold 40 of the material; the player's 3 do not count
        CHECK(f.price("ui.values/GemForgeAffordUpgrade", 0x9001, 1, 0x2b0cf1d5, 3) == 3,
              "sources: before the server said what the payers hold, the price test is the game's");
        KilnUiGemForgeSourcesState st{};
        st.size = sizeof st;
        CHECK(T()->gemforge_sources_state(&st) == KILN_OK && st.installed && st.rows == 3 && st.wanted_count == 1 &&
                  st.wanted[0] == 0x2b0cf1d5, "sources: the material the price test asked about is wanted");
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 112, 1201, 3, 1), SourcesFixture::row(0x9001, 4, 113, 1202, 7)},
                    {payer(1, 0x2b0cf1d5, 40)}) == KILN_OK, "sources: the server's payer counts arrive");
        CHECK(f.price("ui.values/GemForgeAffordUpgrade", 0x9001, 1, 0x2b0cf1d5, 3) == 40 &&
                  f.price("ui.values/GemForgeAffordSlot", 0x9001, 1, 0x2b0cf1d5, 0) == 40,
              "sources: a chest row of a payer group: have = what the group holds (both price tests)");
        CHECK(f.price("ui.values/GemForgeAffordSlot", 0x9001, 4, 0x2b0cf1d5, 3) == 3, "sources: a row the player pays for: the game's test");
        CHECK(f.price("ui.values/GemForgeAffordSlot", 0x5000, 2, 0x2b0cf1d5, 3) == 3, "sources: the player's own gem: the game's test");
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 112, 1201, 3, 1)}, {payer(1, 0x2b0cf1d5, 40, true)}) == KILN_OK &&
                  f.price("ui.values/GemForgeAffordUpgrade", 0x9001, 1, 0x2b0cf1d5, 3) == 43,
              "sources: player first: the player's own count is added");
        st = {};
        st.size = sizeof st;
        T()->gemforge_sources_state(&st);
        CHECK(st.wanted_count == 0 && st.injected >= 1 && st.resolved >= 1 && st.priced >= 1, "sources: the state counts what the hooks did");

        // lifetime: expiry, another client world, the owner
        fake::ticks = 30000;
        f.draw();
        CHECK(src_test::seen.header == f.header, "sources: expired rows are gone: the game's array again");
        r = f.resolve_with(0x9001, 1, 0);
        CHECK(r.rcx == 0, "sources: an expired row does not resolve");
        fake::ticks = 10000;
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 112, 1201, 3)}) == KILN_OK, "sources: new rows");
        fake::client.session = 4;
        f.draw();
        CHECK(src_test::seen.header == f.header, "sources: another client world drops the rows");
        fake::client.session = 3;
        CHECK(f.set({SourcesFixture::row(0x9001, 1, 112, 1201, 3)}) == KILN_OK, "sources: rows of this world again");
        fake::revoke(f.owner);
        f.draw();
        CHECK(src_test::seen.header == f.header, "sources: a retired owner's rows go with it");
    }
    sources_counted_tests();
    sources_linked_stock_tests();
}
