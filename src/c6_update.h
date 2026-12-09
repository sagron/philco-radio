#pragma once
// Keeps the Wi-Fi co-processor's firmware at the version this build expects (src/c6_update.cpp).

namespace c6update {

// Call while the radio is online (often is fine): checks once per start, does nothing if the
// co-processor is up to date, and tries again every 10 minutes if a download fails.
void startOnce();

}  // namespace c6update
