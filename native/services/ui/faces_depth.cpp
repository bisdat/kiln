// SPDX-License-Identifier: MIT
// gate: binder localRender (kiln.ui's own drawing and the game client's window, UI, render and upscaler memory it
// hooks or reads: the client-owned kind localRender, schema/registry/localRender.json (outlines, the overlay, Kiln's
// menu lines; nothing of it reaches another player); DESIGN 8.1 G15)
// kiln.render v7's world faces (0.2.0-dev.32.16): the depth tap. The game's scene depth, read where its upscaler pass
// reads it (sigdb feature ui.world_faces.depth, client.d/world-faces.json; docs/kiln/render.md "World faces").
//
// PassRecord(pass context, upscaler state, inputs) records the game's upscaler pass (FSR 3, DLSS/DLAA or the game's third
// kind; state byte 0: no upscaler pass). Kiln's link runs the game's pass first, then:
//  - declares the depth texture (the inputs' handle) with the use the FSR 3 branch gives its inputs (DeclareUse with the
//    captured kind and use: SHADER_READ_ONLY_OPTIMAL, proven for the depth by the upscaler swap's spike B0), so the
//    game's own barrier tracker knows the state and the game's next use declares its own;
//  - flushes the pending barriers (FlushBarriers, the DLSS branch's mask) and writes a 32-byte command of Kiln's, type
//    0xF1 (above the game's last type and apart from the upscaler swap's 0xF0), into the pass context's writer the way the
//    DLSS branch writes its command (a new chunk from the game's CmdChunkAlloc when the current one is full).
// Kiln's CmdExecute link takes that command when the game's executor reaches it (the same thread, the frame's command
// buffer, after the flushed barriers) and records the copy of the depth into Kiln's image (faces.cpp copy_depth); every
// other command goes on to the game. Nothing here writes game memory but the command chunk the game's own writer owns.
//
// The links are installed on demand: the first batch whose depth mode wants depth (faces.cpp calls want()); nothing is
// hooked for a player whose mods never ask. Each read of game memory and each game call is guarded: a fault stops the tap
// for the session (the row says why) and the faces draw as their depth mode says without depth.
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "faces.h"
#include "game_functions/render.g.h"
#include "ui.h"
#include "vk_work_gate.h"

namespace {

using kfaces::TapLayout;

TapLayout L;
struct FacesDepthSubs {
    kiln::gate::functions::Subscription record;
    kiln::gate::functions::Subscription exec;
};
FacesDepthSubs& depth_subs() {
    static auto* s = new FacesDepthSubs;  // never destroyed: static dtors must not call into kiln-core at process exit
    return *s;
}
const KilnGateFunctionsApi* depth_gf_api(const KilnApi* api) noexcept {
    if (const auto* t = kiln::gate::functions::bound()) return t;
    if (api && api->size >= offsetof(KilnApi, service) + sizeof(api->service) && api->service) {
        return kiln::gate::functions::bind_from(api);
    }
    return nullptr;
}

std::mutex g_mu;  // g_state, g_skip, the install
kfaces::DepthState g_state;
char g_skip[128] = "no frame has asked for the depth yet";
std::atomic<bool> g_on{false};         // the links are in and the tap runs
std::atomic<bool> g_installed{false};  // want() finished setting depth_subs()
std::atomic<bool> g_tried{false};      // want() tried to install once
std::atomic<bool> g_wanted{false};     // a drawable batch wants depth now (faces.cpp): without one the links pass through
std::atomic<uint32_t> g_seq{0};
std::atomic<uint32_t> g_pending_cmds{0};  // Kiln depth commands emitted in PassRecord and not yet consumed in CmdExecute

void dec_pending() noexcept {
    uint32_t cur = g_pending_cmds.load(std::memory_order_relaxed);
    while (cur > 0 && !g_pending_cmds.compare_exchange_weak(cur, cur - 1, std::memory_order_acq_rel,
                                                            std::memory_order_relaxed)) {
    }
}

// The frames recorded, for the executor (a small ring keyed by the command's slot; g_rec_mu: the executor may run on
// another thread than the pass's recording).
struct Recorded {
    uint32_t seq = 0;
    VkImageView view = VK_NULL_HANDLE;
    kfaces::DepthFrame frame;
};
constexpr uint32_t kRecords = 8;
Recorded g_rec[kRecords];
std::mutex g_rec_mu;

void skip(const char* why) {
    std::lock_guard lk(g_mu);
    kfaces::copy_text(g_skip, sizeof g_skip, why);
}
void stop(const char* why) {
    g_on.store(false);
    {
        std::lock_guard lk(g_mu);
        g_state.faulted = true;
        kfaces::copy_text(g_state.why, sizeof g_state.why, why);
        kfaces::copy_text(g_skip, sizeof g_skip, why);
    }
    kui::logf(KILN_LOG_ERROR, "render: world faces: %s: the scene depth is off for this session (faces draw as their depth mode says)", why);
    kui::faces::depth_changed();
}

// ---- guarded game memory reads (no C++ objects in these frames: SEH); game calls go through kiln.gate.functions ----
bool copy_guarded(void* dst, const void* src, size_t n) {
    __try {
        std::memcpy(dst, src, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool write_chunk_head(void* ctx, uint8_t** out_writer, uint8_t** out_chunk, uint8_t** out_wp, uint8_t** out_end) {
    __try {
        uint8_t* writer = *reinterpret_cast<uint8_t**>(static_cast<uint8_t*>(ctx) + L.writer);
        uint8_t* chunk = *reinterpret_cast<uint8_t**>(writer + L.chunk);
        *out_writer = writer;
        *out_chunk = chunk;
        *out_wp = *reinterpret_cast<uint8_t**>(chunk + L.chunk_write);
        *out_end = *reinterpret_cast<uint8_t**>(chunk + L.chunk_end);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool read_writer_alloc(uint8_t* writer, void** out_alloc) {
    __try {
        *out_alloc = *reinterpret_cast<void**>(writer);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool link_fresh_chunk(uint8_t* writer, uint8_t* old_chunk, uint8_t* fresh, uint8_t** out_wp, uint8_t** out_end) {
    __try {
        *reinterpret_cast<uint8_t**>(old_chunk) = fresh;
        *reinterpret_cast<uint8_t**>(writer + L.chunk) = fresh;
        *out_wp = *reinterpret_cast<uint8_t**>(fresh + L.chunk_write);
        *out_end = *reinterpret_cast<uint8_t**>(fresh + L.chunk_end);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool commit_chunk_cmd(uint8_t* chunk, uint8_t* wp, const uint8_t* cmd) {
    __try {
        std::memcpy(wp, cmd, kfaces::kTapBytes);
        *reinterpret_cast<uint8_t**>(chunk + L.chunk_write) = wp + kfaces::kTapBytes;
        ++*reinterpret_cast<uint64_t*>(chunk + L.chunk_count);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// The command into the pass context's writer: its current chunk (the chunk's next pointer at +0 and the writer's
// allocator at +0 as the DLSS branch's code has them: pinned by sigdb's pattern upscale/client.DlssChunkAdvance).
bool write_guarded(void* ctx, const uint8_t* cmd) {
    uint8_t *writer = nullptr, *chunk = nullptr, *wp = nullptr, *end = nullptr;
    if (!write_chunk_head(ctx, &writer, &chunk, &wp, &end)) return false;
    if (!kfaces::tap_room(reinterpret_cast<uintptr_t>(wp), reinterpret_cast<uintptr_t>(end))) {
        void* allocator = nullptr;
        if (!read_writer_alloc(writer, &allocator)) return false;
        const auto alloc_res = kiln::gate::functions::render::cmdChunkAlloc::call(kui::g_owner, allocator);
        uint8_t* fresh = alloc_res.ok() ? static_cast<uint8_t*>(alloc_res.value) : nullptr;
        if (!fresh) return false;
        if (!link_fresh_chunk(writer, chunk, fresh, &wp, &end)) return false;
        chunk = fresh;
        if (!kfaces::tap_room(reinterpret_cast<uintptr_t>(wp), reinterpret_cast<uintptr_t>(end))) return false;
    }
    return commit_chunk_cmd(chunk, wp, cmd);
}

// The depth texture of this frame's inputs: its view and the frame's sizes and planes. False: skipped, `why` says so.
bool read_frame(const uint8_t* in, uint8_t (&handle)[16], VkImageView* view, kfaces::DepthFrame* df, const char** why) {
    uint8_t inputs[kfaces::kInMax] = {};
    if (!copy_guarded(inputs, in, kfaces::inputs_read(L))) return *why = "the upscaler inputs could not be read", false;
    std::memcpy(handle, inputs + L.in_depth, sizeof handle);
    uint32_t render[2] = {};
    float plane_a = 0, plane_b = 0;
    std::memcpy(render, inputs + L.in_render, sizeof render);
    std::memcpy(&plane_a, inputs + L.in_near, sizeof plane_a);
    std::memcpy(&plane_b, inputs + L.in_far, sizeof plane_b);
    const auto resolved = kiln::gate::functions::render::resolveHandle::call(kui::g_owner, handle);
    const uint8_t* tex = resolved.ok() ? static_cast<const uint8_t*>(resolved.value) : nullptr;
    if (!tex) return *why = "the depth texture's handle did not resolve", false;
    uint64_t v = 0;
    uint32_t w = 0, h = 0;
    uint8_t format = 0;
    if (!copy_guarded(&v, tex + L.tex_view, sizeof v) || !copy_guarded(&w, tex + L.tex_width, sizeof w) ||
        !copy_guarded(&h, tex + L.tex_height, sizeof h) || !copy_guarded(&format, tex + L.tex_format, sizeof format) || !v)
        return *why = "the depth texture could not be read", false;
    if (!kfaces::depth_frame(render[0], render[1], plane_a, plane_b, w, h, format, df))
        return *why = "this frame's depth is not one Kiln reads (its format, size or planes)", false;
    *view = reinterpret_cast<VkImageView>(v);
    return true;
}

void tap(void* ctx, const uint8_t* state, const uint8_t* in) {
    uint8_t mode = 0;
    if (!copy_guarded(&mode, state, 1)) return stop("the upscaler state could not be read");
    if (!kfaces::upscaler_on(mode)) return skip("the game's anti-aliasing does not upscale (no upscaler pass): no scene depth");
    uint8_t handle[16];
    VkImageView view = VK_NULL_HANDLE;
    kfaces::DepthFrame df;
    const char* why = "";
    if (!read_frame(in, handle, &view, &df, &why)) return skip(why);
    const uint64_t use = static_cast<uint64_t>(L.input_use);
    if (!kiln::gate::functions::render::passDeclareUse::call(kui::g_owner, ctx, handle, static_cast<uint8_t>(L.input_kind), &use).ok())
        return stop("a fault in the game's DeclareUse");
    if (!kiln::gate::functions::render::passFlushBarriers::call(kui::g_owner, ctx, L.flush_mask).ok())
        return stop("a fault in the game's FlushBarriers");
    const uint32_t seq = g_seq.fetch_add(1) + 1;
    const uint32_t slot = seq % kRecords;
    {
        std::lock_guard lk(g_rec_mu);
        g_rec[slot] = Recorded{seq, view, df};
    }
    uint8_t cmd[kfaces::kTapBytes];
    kfaces::make_tap(L, seq, slot, cmd);
    g_pending_cmds.fetch_add(1, std::memory_order_release);
    if (!write_guarded(ctx, cmd)) {
        dec_pending();
        return stop("Kiln's command could not be written into the game's command chunk");
    }
    skip("");
}

void on_exec_before(kiln::gate::functions::render::cmdExecute::BeforeEvent& ev);

bool ensure_exec_subscribed() {
    if (depth_subs().exec.ok()) return true;
    namespace gf = kiln::gate::functions;
    const KilnGateFunctionsApi* gf_api = depth_gf_api(kui::g_api);
    auto exec_sub = gf::render::cmdExecute::before(
        gf_api, kui::g_owner, &on_exec_before, /*priority=*/0, /*flags=*/0, "kiln.render/world faces (CmdExecute)");
    if (!exec_sub) return false;
    depth_subs().exec = std::move(exec_sub);
    return true;
}

void on_record_after(const kiln::gate::functions::render::passRecord::AfterEvent& ev) {
    if (!g_installed.load(std::memory_order_acquire)) return;
    // only while a batch that draws wants depth: once the last one goes, the game's pass is left as it is (no declare,
    // flush, command or copy) and CmdExecute is unsubscribed once no Kiln depth commands remain in flight.
    if (g_on.load(std::memory_order_acquire) && g_wanted.load(std::memory_order_acquire) && !kui::vkwork::gate.stopped()) {
        if (!ensure_exec_subscribed()) {
            stop("re-subscribing upscale/client.CmdExecute failed");
            return;
        }
        tap(ev.ctx, static_cast<const uint8_t*>(ev.state), static_cast<const uint8_t*>(ev.input));
    } else if (depth_subs().exec.ok() && g_pending_cmds.load(std::memory_order_acquire) == 0) {
        depth_subs().exec.reset();
    }
}

// Kiln's copy into the game's command buffer under a fault guard (the image view came from the game's memory): -1 a
// fault, 0 nothing recorded, 1 recorded. No C++ object in this frame (SEH); /EHa unwinds copy_depth's lock.
int record_copy_guarded(VkCommandBuffer cb, VkImageView view, const kfaces::DepthFrame* frame, uint32_t seq) {
    __try {
        return kui::faces::copy_depth(cb, view, *frame, seq) ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

void on_exec_before(kiln::gate::functions::render::cmdExecute::BeforeEvent& ev) {
    if (g_pending_cmds.load(std::memory_order_acquire) == 0) return;
    const auto* cmd = static_cast<const uint8_t*>(ev.cmd);
    uint8_t c[kfaces::kTapBytes];
    kfaces::Tap t;
    if (cmd && copy_guarded(c, cmd, L.type_at + 1) && c[L.type_at] == kfaces::kTapType && copy_guarded(c, cmd, sizeof c) &&
        kfaces::read_tap(L, c, &t)) {
        dec_pending();
        Recorded r;
        {
            std::lock_guard lk(g_rec_mu);
            r = g_rec[t.slot % kRecords];
        }
        if (g_on.load(std::memory_order_relaxed) && !kui::vkwork::gate.stopped() && r.seq == t.seq && r.view) {
            const int rc = record_copy_guarded(static_cast<VkCommandBuffer>(ev.cmdBuf), r.view, &r.frame, t.seq);
            if (rc < 0) stop("a fault while recording Kiln's depth copy in the game's command buffer");
            else if (!rc) skip("the depth copy was not recorded (no overlay device yet, or an image)");
        }
        ev.cancel();  // Kiln's: never the game's
    }
}

bool cst(const char* n, int64_t* out) { return kui::g_api->constant(KilnStr{n, std::strlen(n)}, out) == KILN_OK; }
bool feat(const char* n) { return kui::g_api->feature(KilnStr{n, std::strlen(n)}); }

}  // namespace

namespace kui::faces_depth {

void start(const KilnApi* api, KilnOwner) {
    if (!api || !api->constant || !api->feature) return;
    namespace gf = kiln::gate::functions;
    const KilnGateFunctionsApi* gf_api = depth_gf_api(api);
    int64_t lo = 0, hi = 0;
    const bool ok = feat("ui.world_faces.depth") && gf::render::passRecord::is_resolved(gf_api) &&
                    gf::render::cmdExecute::is_resolved(gf_api) && gf::render::passDeclareUse::is_resolved(gf_api) &&
                    gf::render::passFlushBarriers::is_resolved(gf_api) && gf::render::cmdChunkAlloc::is_resolved(gf_api) &&
                    gf::render::resolveHandle::is_resolved(gf_api) && cst("upscale/client.in.depth", &L.in_depth) &&
                    cst("upscale/client.in.render", &L.in_render) && cst("upscale/client.in.near", &L.in_near) &&
                    cst("upscale/client.in.far", &L.in_far) && cst("upscale/client.fsr.input_kind", &L.input_kind) &&
                    cst("upscale/client.fsr.input_use", &L.input_use) && cst("upscale/client.flush.mask_lo", &lo) &&
                    cst("upscale/client.flush.mask_hi", &hi) && cst("upscale/client.chunk.write", &L.chunk_write) &&
                    cst("upscale/client.chunk.end", &L.chunk_end) && cst("upscale/client.chunk.count", &L.chunk_count) &&
                    cst("upscale/client.cmd.type_at", &L.type_at) && cst("upscale/client.cmd.last", &L.cmd_last) &&
                    cst("upscale/client.ctx.writer", &L.writer) && cst("upscale/client.writer.chunk", &L.chunk) &&
                    cst("upscale/client.tex.view", &L.tex_view) && cst("upscale/client.tex.width", &L.tex_width) &&
                    cst("upscale/client.tex.height", &L.tex_height) && cst("upscale/client.tex.format", &L.tex_format);
    L.flush_mask = (static_cast<uint64_t>(hi) << 32) | static_cast<uint32_t>(lo);
    std::lock_guard lk(g_mu);
    g_state.feature = ok;
    if (!ok) return;
    g_state.layout_ok = kfaces::tap_layout_ok(L, g_state.why);
    if (!g_state.layout_ok) {
        logf(KILN_LOG_WARN, "render: world faces: the depth tap's layout check failed (%s): faces draw without the scene depth", g_state.why);
        return;
    }
}

void want() {
    if (g_tried.exchange(true)) return;
    {
        std::lock_guard lk(g_mu);
        if (!g_state.feature || !g_state.layout_ok) return;
    }
    namespace gf = kiln::gate::functions;
    const KilnGateFunctionsApi* gf_api = depth_gf_api(g_api);
    // the executor first (it must know Kiln's command before one is written), the record side last
    auto exec_sub = gf::render::cmdExecute::before(
        gf_api, g_owner, &on_exec_before, /*priority=*/0, /*flags=*/0, "kiln.render/world faces (CmdExecute)");
    if (!exec_sub) {
        std::lock_guard lk(g_mu);
        g_state.hook_failed = true;
        std::snprintf(g_state.why, sizeof g_state.why, "hooking upscale/client.CmdExecute failed (%d)",
                      static_cast<int>(exec_sub.status()));
    } else {
        depth_subs().exec = std::move(exec_sub);
        auto record_sub = gf::render::passRecord::after(
            gf_api, g_owner, &on_record_after, /*priority=*/0, /*flags=*/0, "kiln.render/world faces (PassRecord)");
        if (!record_sub) {
            depth_subs().exec.reset();
            std::lock_guard lk(g_mu);
            g_state.hook_failed = true;
            std::snprintf(g_state.why, sizeof g_state.why, "hooking upscale/client.PassRecord failed (%d)",
                          static_cast<int>(record_sub.status()));
        } else {
            depth_subs().record = std::move(record_sub);
            g_on.store(true, std::memory_order_release);
            g_installed.store(true, std::memory_order_release);
            logf(KILN_LOG_INFO, "render: world faces: the scene depth tap is in (links on the game's upscaler pass and command executor)");
        }
    }
    {
        std::lock_guard lk(g_mu);
        if (g_state.hook_failed) logf(KILN_LOG_ERROR, "render: world faces: %s: faces draw without the scene depth", g_state.why);
    }
    kui::faces::depth_changed();
}

void wanted(bool on) { g_wanted.store(on, std::memory_order_release); }

void reset_pending() { g_pending_cmds.store(0, std::memory_order_release); }

kfaces::DepthState state() {
    std::lock_guard lk(g_mu);
    return g_state;
}

void last_skip(char (&out)[128]) {
    std::lock_guard lk(g_mu);
    kfaces::copy_text(out, sizeof out, g_skip);
}

}  // namespace kui::faces_depth
