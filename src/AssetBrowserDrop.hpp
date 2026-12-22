#pragma once
#include <vector>
#include <string>
namespace Canis::Browser
{
// SDL events are collected and consumed on the editor thread.
inline std::vector<std::string> dropped;
} // namespace Canis::Browser
