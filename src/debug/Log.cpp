#include "debug/Log.h"

#include <cstdio>
#include <fstream>
#include <ostream>
#include <mutex>
#include <chrono>
#include <print>

void Log::Write(Level level, std::string_view message)
{
	static constexpr std::string_view PREFIX[] = { "[Info]", "[Warn]", "[Error]" };

	static std::mutex mutex;
	std::lock_guard lock(mutex);

	const auto now = std::chrono::floor<std::chrono::milliseconds>(std::chrono::system_clock::now());

#ifdef __EMSCRIPTEN__
	const std::string line = std::format("[{:%T}] {} {}", now, PREFIX[static_cast<int>(level)], message);
#else

	const std::chrono::zoned_time local{ std::chrono::current_zone(), now };
	const std::string line = std::format("[{:%T}] {} {}", local, PREFIX[static_cast<int>(level)], message);
#endif

	static std::ofstream file("crabbygl.log");

	// stderr is unbuffered, ensuring logs flush immediately before crashes.
	std::println(stderr, "{}", line);		// console
	if (file)								// file
	{
		std::println(file, "{}", line);
		file.flush();
	}
}