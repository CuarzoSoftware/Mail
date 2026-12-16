#ifndef ML_LOADER_H
#define ML_LOADER_H

#include <functional>
#include <string>

namespace ML::Loader
{

/**
 * Downloads @p url (a picture of a message) in another thread. @p done is called in this one, with
 * nothing if it couldn't be. The same one twice is downloaded once.
 */
void Get(const std::string &url, std::function<void(const std::string &data)> done) noexcept;

/// Waits for the threads (before quitting).
void Stop() noexcept;

}

#endif // ML_LOADER_H
