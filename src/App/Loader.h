#ifndef ML_LOADER_H
#define ML_LOADER_H

#include <functional>
#include <string>

namespace ML::Loader
{

/**
 * Does @p work in another thread (it can't use anything of this one). Its result is given to @p done
 * in this one, and kept for a while: the same @p key again isn't done twice.
 */
void Run(const std::string &key, std::function<std::string()> work, std::function<void(const std::string &result)> done) noexcept;

/// Waits for the threads (before quitting).
void Stop() noexcept;

}

#endif // ML_LOADER_H
