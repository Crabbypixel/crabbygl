// Settings: player preferences read once from config.ini at startup.
// Loaded in main() before the window and every thread exist, then passed by const&: immutable
// after load, so any thread may read it without a lock. Runtime changes (view-distance slider)
// go to World, never back into Settings.
// Seed and spawn are NOT here: they belong to the world save, not to the player.
#pragma once
#include <filesystem>

struct Settings
{
	// Window (main thread, ConstructWindow)
	int windowWidth = 1600;
	int windowHeight = 900;
	bool vsync = false;					// off: uncapped frame rate for profiling

	// Camera
	float fov = 80.0f;					// degrees. C-zoom narrows it and springs back to this
	float mouseSensitivity = 0.2f;		// degrees per pixel

	// World
	// Chunks. 0 = World's build default (Release 16; Debug and web 8). Not a number here: Debug and
	// Release share one config.ini in the working directory, and each must keep its own default.
	int viewDistance = 0;
	int loadWorkers = 2;				// number of threads to chunk load workers
	int meshWorkers = 4;				// number of threads to chunk mesh workers
	float dayLength = 600.0f;			// seconds per full day/night cycle

	/* Never throws, never fails: a bad line must not stop the game.
	 * Missing file -> defaults, and the file is written with them (desktop only: the web build has no user file).
	 * Unknown key, bad value -> Log::Warn + default. Out of range -> Log::Warn + clamped.
	 * An existing file is never rewritten, so the user's edits and comments survive. */
	static Settings Load(const std::filesystem::path& path);
};