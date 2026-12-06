#include "imgui.h"

// Per-thread current ImGui context; see the Krisp section of imconfig.h.
thread_local ImGuiContext* KrispImGuiContext = nullptr;
