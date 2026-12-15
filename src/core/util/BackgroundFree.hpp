#pragma once

#include <memory>
#include <utility>

namespace fo4mx {

// Frees large results (a scanned load order holds millions of records and analysis entries) on a thread of
// its own, so starting the next scan or build does not wait for them. One worker frees them in the order
// handed over; at program exit it finishes before the program ends. waitForBackgroundFree() waits for what
// was handed over so far (tests, and before measuring memory).
void freeInBackground(std::shared_ptr<void> holder);
void waitForBackgroundFree();

template <class T>
void freeInBackground(std::unique_ptr<T> object)
{
    if (object)
        freeInBackground(std::shared_ptr<void>(std::move(object)));
}

} // namespace fo4mx
