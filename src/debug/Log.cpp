#include "debug/Log.h"

#include <cstdio>
#include <mutex>
#include <print>

void Log::Write(Level level, std::string_view message)
{
	static constexpr std::string_view PREFIX[] = { "[info]", "[warn]", "[error]" };
	
	static std::mutex mutex;
	std::lock_guard lock(mutex);

	// stderr is unbuffered, ensuring logs flush immediately before crashes
	std::println(stderr, "{} {}", PREFIX[static_cast<int>(level)], message);
}