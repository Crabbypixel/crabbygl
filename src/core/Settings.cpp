#include "core/Settings.h"

#include "debug/Log.h"
#include "world/World.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <variant>

namespace
{
	// One row per key: the parser, the range check and the default file are all driven by this table.
	struct Field
	{
		std::string_view key;
		std::variant<int Settings::*, float Settings::*, bool Settings::*> member;
		double min, max;			// ignored for bool
		std::string_view comment;	// written above the key in the default file
	};

	const Field FIELDS[] =
	{
		{ "window_width",      &Settings::windowWidth,      320,  7680,  "Window size in pixels" },
		{ "window_height",     &Settings::windowHeight,     240,  4320,  "" },
		{ "vsync",             &Settings::vsync,            0,    1,     "true caps the frame rate to the monitor, false = uncapped (profiling)" },
		{ "fov",               &Settings::fov,              30,   110,   "Vertical field of view in degrees" },
		{ "mouse_sensitivity", &Settings::mouseSensitivity, 0.01, 2,     "Degrees per pixel" },
		{ "view_distance",     &Settings::viewDistance,     0,    World::MaxViewDist(), "Chunks, 0 = build default (Release 16, Debug and web 8). The F3 slider changes it at runtime" },
		{ "load_workers",      &Settings::loadWorkers,      1,    16,    "Threads that generate or load chunks" },
		{ "mesh_workers",      &Settings::meshWorkers,      1,    16,    "Threads that build chunk meshes" },
		{ "day_length",        &Settings::dayLength,        10,   86400, "Seconds per full day/night cycle" },
	};

	std::string_view Trim(std::string_view s)
	{
		// '\r' too: a CRLF file read on Linux keeps it at the end of every line.
		constexpr std::string_view SPACE = " \t\r";

		const size_t first = s.find_first_not_of(SPACE);
		if (first == std::string_view::npos)
			return {};

		const size_t last = s.find_last_not_of(SPACE);
		return s.substr(first, last - first + 1);
	}

	// from_chars: no locale, no exceptions, and the whole value must be 
	// consumed, so "16abc" is rejected instead of silently read as 16.
	// "nan" parses as a float but slips through std::clamp (every comparison is false): reject it here.
	template<class T>
	bool ParseNumber(std::string_view text, T& out)
	{
		const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), out);
		return ec == std::errc{} && end == text.data() + text.size() && out == out;
	}

	bool ParseBool(std::string_view text, bool& out)
	{
		if (text == "true" || text == "1") { out = true;  return true; }
		if (text == "false" || text == "0") { out = false; return true; }
		return false;
	}

	// Parse one value into its member. Bad value keeps the default; out of range is clamped.
	void Apply(Settings& s, const Field& field, std::string_view text, const std::string& file, int lineNumber)
	{
		std::visit([&](auto member)
		{
			using T = std::remove_reference_t<decltype(s.*member)>;

			T value{};
			const bool parsed = [&]
			{
				if constexpr (std::is_same_v<T, bool>)
					return ParseBool(text, value);
				else
					return ParseNumber(text, value);
			}();

			if (!parsed)
			{
				Log::Warn("{}:{}: '{}' is not a valid {} value, using default", file, lineNumber, text, field.key);
				return;
			}

			if constexpr (!std::is_same_v<T, bool>)
			{
				const T clamped = std::clamp(value, static_cast<T>(field.min), static_cast<T>(field.max));
				if (clamped != value)
					Log::Warn("{}:{}: {} = {} is out of range [{}, {}], using {}", file, lineNumber, field.key, value, field.min, field.max, clamped);
				value = clamped;
			}

			s.*member = value;
		}, field.member);
	}

#ifndef __EMSCRIPTEN__
	// Default file, generated from FIELDS so it always matches the struct's defaults.
	// Desktop only: the web build's filesystem is in-memory and gone on reload, so a file there helps nobody.
	void WriteDefaults(const std::filesystem::path& path)
	{
		const Settings defaults;

		std::ofstream file(path);
		if (!file)
		{
			Log::Warn("Could not write default {}, running on defaults", path.string());
			return;
		}

		file << "# CrabbyGL settings, read once at startup. Delete this file to get the defaults back.\n";
		for (const Field& field : FIELDS)
		{
			if (!field.comment.empty())
				file << "\n# " << field.comment << '\n';

			std::visit([&](auto member) { file << std::format("{} = {}\n", field.key, defaults.*member); }, field.member);
		}

		Log::Info("Wrote default {}", path.string());
	}
#endif
}

Settings Settings::Load(const std::filesystem::path& path)
{
	Settings s;

	std::ifstream file(path);
	if (!file)
	{
#ifndef __EMSCRIPTEN__
		WriteDefaults(path);
#endif
		return s;
	}

	const std::string fileName = path.filename().string();	// for warnings: "config.ini:12: ..."

	std::string line;
	int lineNumber = 0;
	while (std::getline(file, line))
	{
		++lineNumber;

		// Strip the comment first, so "fov = 90  # wider" works.
		std::string_view text = line;
		text = Trim(text.substr(0, text.find('#')));
		if (text.empty())
			continue;

		const size_t eq = text.find('=');
		if (eq == std::string_view::npos)
		{
			Log::Warn("{}:{}: expected 'key = value', got '{}'", fileName, lineNumber, text);
			continue;
		}

		const std::string_view key = Trim(text.substr(0, eq));
		const std::string_view value = Trim(text.substr(eq + 1));

		const auto field = std::ranges::find(FIELDS, key, &Field::key);
		if (field == std::end(FIELDS))
		{
			Log::Warn("{}:{}: unknown key '{}', ignored", fileName, lineNumber, key);
			continue;
		}

		Apply(s, *field, value, fileName, lineNumber);
	}

	Log::Info("Loaded {}", path.string());
	return s;
}