# Dear ImGui (vendored for kiln.ui)

- Dear ImGui **1.93.0** (https://github.com/ocornut/imgui, tag v1.93.0, MIT, `LICENSE.txt`): the core files and
  `backends/imgui_impl_win32.*` unmodified; `backends/imgui_impl_vulkan.*` carry Kiln patches (marked `// Kiln:`):
  - Fail-fast OOM/memory-budget preflight hooks and `ImGui_ImplVulkan_ScopeExit` unwind guards (partial resources freed, no driver calls after failure).
  - SDR/PQ/scRGB output mode pipelines and `ImGui_ImplVulkan_KilnSetTextureOutputMode` native-capture passthrough tagging.
  - Async 16-slot multi-buffered texture upload ring (`vkGetFenceStatus` retirement, backpressure deferral without blocking `vkQueueWaitIdle`, `ImTextureID_Invalid` draw-skip guard, `ImGui_ImplVulkan_KilnSetQueue` so uploads follow the frame's present queue (a texture still uploading on another queue is neither drawn nor updated), and `ImGui_ImplVulkan_KilnDrainUploads` bounded teardown drain).
- `vulkan-headers/`: the Khronos Vulkan C headers from Vulkan-Headers tag `vulkan-sdk-1.4.363.0`
  (`SPDX-License-Identifier: Apache-2.0 OR MIT`; used under MIT, `vulkan-headers/LICENSE-MIT.txt`). Only the C headers
  (`include/vulkan/*.h`, `include/vk_video/*.h`); the backend needs them and the xwin SDK has none.
- Kiln compiles them with `IMGUI_IMPL_VULKAN_NO_PROTOTYPES` (function pointers come from the game's own Vulkan
  device) and `IMGUI_IMPL_WIN32_DISABLE_GAMEPAD` (see `native/services/ui/CMakeLists.txt`).
