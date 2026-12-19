// Standalone loopback peer for the Python adapter's desktop transport tests.
#include "../tools/mcp/Transport.hpp"

int main() {
  using namespace Canis::Mcp;
  Transport transport;
  transport.start();
  auto deadline = Clock::now() + 30s;
  while (Clock::now() < deadline) {
    auto request = transport.take();
    if (!request) {
      std::this_thread::sleep_for(2ms);
      continue;
    }
    auto method = request->message.at("method");
    if (method == "capture_viewport") {
      request->pixels.assign(256 * 256 * 4, 255);
      request->response["result"] = {{"width", 256}, {"height", 256}};
    } else {
      request->response["result"] = {{"received", method}};
    }
    request->complete = true;
    if (method == "shutdown") {
      std::this_thread::sleep_for(300ms);
      return 0;
    }
  }
  return 1;
}
