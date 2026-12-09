// SPDX-License-Identifier: MIT
#pragma once
#include "services/kiln_preview.h"
#include "character_preview_core.h"
#include "character_preview_inputs.h"

namespace kui {
const KilnPreviewApi* preview_table();
void preview_ready(const KilnApi* api, KilnOwner owner);
void preview_note_ui_slot(uintptr_t slot);
// Main/client thread only (the recording hook in step 2c). Fresh singleton lookup every call, a completely owned
// copy under SEH; false leaves an empty snapshot. No rendering, engine preview calls or UI play-data writes here.
bool preview_snapshot(kpreview::Inputs* out);
// Step 2c: the last target the backend successfully produced for a live handle (frame, slot, live size and engine
// format, the engine reference, step 3: its overlay texture). Native-internal; false when there is none.
bool preview_published(KilnHandle handle, kpreview::PublishedTarget* out);
// Step 3, the overlay's present thread inside its frame (style.cpp's image draws): the texture id (a descriptor set)
// of a kiln.preview image's newest published target, marking this overlay frame its last use. False: nothing to draw
// (nothing published, or not the thread that recorded it).
bool preview_texture(KilnHandle image, uint64_t* tex_id);
uint64_t vk_presents();  // vk.cpp: presents seen by Kiln's present hook (a second fence clock for the targets)
// Image-source records only: a preview's kiln.ui image has no pixels or texture of its own (style.cpp asks
// preview_texture when it is drawn).
KilnHandle image_create_preview(KilnOwner owner, uint32_t width, uint32_t height);
void image_preview_resize(KilnHandle image, uint32_t width, uint32_t height);
void image_free(KilnHandle image);
}
