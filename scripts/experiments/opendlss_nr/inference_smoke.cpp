#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "kernels.h"
#include "nr_graph.h"
#include "nr_model.h"
#include "numeric.h"
#include "reference.h"
#include "sha256.h"
#include "vk_context.h"

namespace {

void run(const std::string& modelDirectory, const std::string& shaderDirectory) {
  vk::Context context;
  nr::Model model(context, modelDirectory, true);
  nr::Kernels kernels(context, shaderDirectory);
  kernels.setSiluTable(ref::siluTable());
  const nr::Geometry geometry = nr::Geometry::fromValid(256, 256);
  nr::Graph graph(context, model, kernels, geometry, {});

  const uint32_t rows = geometry.fullWidth * geometry.fullHeight;
  nr::Activation* features = graph.allocate("inference smoke features", rows, 16, nr::Format::F32);
  std::vector<float> synthetic((size_t)rows * 16);
  for (size_t i = 0; i < synthetic.size(); ++i)
    synthetic[i] = num::roundF16(std::sin(i * 0.0017f) * 0.125f);
  context.upload(features->buffer, synthetic.data(), synthetic.size() * sizeof(float));

  std::vector<uint8_t> firstHead;
  for (int iteration = 0; iteration < 2; ++iteration) {
    context.resetDescriptorPool();
    VkCommandBuffer commands = context.beginCommands();
    graph.record(commands, *features);
    context.endAndSubmit(commands, true);

    const nr::Kernels::ChainTimeouts timeouts = kernels.chainTimeouts();
    if (timeouts.waits)
      throw std::runtime_error(std::to_string(timeouts.waits) + " chained wait(s) timed out, first on " + timeouts.counter);

    std::vector<uint8_t> head = context.download(graph.head().buffer, graph.head().validBytes());
    if (iteration == 0) {
      firstHead = std::move(head);
      continue;
    }
    if (head != firstHead) throw std::runtime_error("repeated graph execution produced a different head");

    bool nonzero = false;
    for (size_t offset = 0; offset < head.size(); offset += sizeof(float)) {
      float value;
      std::memcpy(&value, head.data() + offset, sizeof(value));
      if (!std::isfinite(value)) throw std::runtime_error("head contains a non-finite value");
      nonzero = nonzero || value != 0.0f;
    }
    if (!nonzero) throw std::runtime_error("head is entirely zero");
    if (vk::Context::validationErrors()) throw std::runtime_error("Vulkan validation reported errors");

    printf("PASS: complete 71-block inference at valid %ux%u (full %ux%u), repeated head is byte-identical, finite and nonzero\n",
           geometry.validWidth, geometry.validHeight, geometry.fullWidth, geometry.fullHeight);
    printf("head bytes: %zu\nhead SHA-256: %s\n", head.size(), sha256Hex(head.data(), head.size()).c_str());
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 3) {
    fprintf(stderr, "usage: inference_smoke <modeldir> <shaderdir>\n");
    return 2;
  }
  try {
    run(argv[1], argv[2]);
  } catch (const std::exception& error) {
    fprintf(stderr, "FAIL: %s\n", error.what());
    return 1;
  }
  return 0;
}
