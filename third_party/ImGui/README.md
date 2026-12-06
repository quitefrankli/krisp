# Dear ImGui (vendored)

Dear ImGui v1.93.1-docking core and the GLFW and Vulkan backends, taken
unmodified from https://github.com/ocornut/imgui except for the
Krisp-marked sections listed below. Update core and backends together to one
upstream docking tag, then reapply:

- `imconfig.h`: per-thread current context (`KrispImGuiContext`), defined in
  `krisp_imgui_context.cpp`.
- `imgui_impl_vulkan.{h,cpp}`: `ImGui_ImplVulkan_SetImageCount()`.
