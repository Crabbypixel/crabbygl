#pragma once
/* One logging path for the whole engine.
 * Format strings are checked at compile time (std::format_string): a missing argument
 * or wrong type is a build error (extra arguments are silently ignored).
 * Thread-safe: load, mesh and save workers log too, and each line is written whole. */
#include <format>
#include <string_view>
#include <utility>

namespace Log
{
	enum class Level { Info, Warn, Error };

	// Writes "[time] [level] message" to stderr and crabbygl.log under one mutex.
	void Write(Level level, std::string_view message);

	template<class... Args>
	void Info(std::format_string<Args...> fmt, Args&&... args)
	{
		Log::Write(Log::Level::Info, std::format(fmt, std::forward<Args>(args)...));
	}

	template<class... Args>
	void Warn(std::format_string<Args...> fmt, Args&&... args)
	{
		Log::Write(Log::Level::Warn, std::format(fmt, std::forward<Args>(args)...));
	}

	template<class... Args>
	void Error(std::format_string<Args...> fmt, Args&&... args)
	{
		Log::Write(Log::Level::Error, std::format(fmt, std::forward<Args>(args)...));
	}
}