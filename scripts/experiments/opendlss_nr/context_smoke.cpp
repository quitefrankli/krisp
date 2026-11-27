#include "src/vk_context.h"
#include <cstdio>
int main() {
  try { vk::Context context; auto commands = context.beginCommands(); context.endAndSubmit(commands, true); puts("PASS: NR Vulkan device creation and empty command submission"); }
  catch (const std::exception& error) { fprintf(stderr, "%s\n", error.what()); return 1; }
}
