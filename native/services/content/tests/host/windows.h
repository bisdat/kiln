// SPDX-License-Identifier: MIT
// refs.cpp only asks whether the dedicated-server module exists; newcontent.cpp's game texts ask which thread calls
// (text_test.cpp sets host_thread_id to play the main thread or another one). No other Windows API runs in the host tests.
// host_is_server false plays a game client (no enshrouded_server.exe module): itemtag_test.cpp's UI image checks.
#pragma once
inline bool host_is_server = true;
inline void* GetModuleHandleA(const char*) { return host_is_server ? reinterpret_cast<void*>(1) : nullptr; }
inline unsigned long host_thread_id = 1;
inline unsigned long GetCurrentThreadId() { return host_thread_id; }
