#pragma once
#include <stdexcept>

namespace canis::graph {
struct Cancelled : std::runtime_error {
    Cancelled() : runtime_error("Cancelled") {}
};
} // namespace canis::graph
