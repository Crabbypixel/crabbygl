#include "debug/Log.h"

#include <cstdio>
#include <fstream>
#include <ostream>
#include <mutex>
#include <print>

void Log::Write(Level level, std::string_view message)
{
	static constexpr std::string_view PREFIX[] = { "[Info]", "[Warn]", "[Error]" };
	
	static std::mutex mutex;
	std::lock_guard lock(mutex);

	// Opened on first use, truncated each run
	static std::ofstream file("crabbygl.log");

	// stderr is unbuffered, ensuring logs flush immediately before crashes
	std::println(stderr, "{} {}", PREFIX[static_cast<int>(level)], message);

	if (file)
	{
		std::println(file, "{} {}", PREFIX[static_cast<int>(level)], message);
		file.flush();
	}
}