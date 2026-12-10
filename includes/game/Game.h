// Game: the simulation side of a frame. World, Player, Inventory, day/night cycle, the block the player
// looks at, and the edit rules (pick/break/place). No GL calls of its own: World still owns its
// ChunkRenderer (CP7), so SyncRenderer uploads meshes from inside Tick.
// Renderer thread only. Window maps keys to GameInput; Renderer and DebugUI read Game through the getters.
#pragma once
#include "core/Camera.h"
#include "core/Settings.h"

#include "player/Player.h"
#include "player/Inventory.h"
#include "world/World.h"
#include "world/DayNightCycle.h"
#include "world/Raycast.h"

#include <glm/glm.hpp>

class FrameProfiler;

// One frame of input, already mapped from keys by Window.
struct GameInput
{
	// Movement (held)
	bool forward = false, back = false, left = false, right = false;
	bool jump = false, crouch = false, booster = false;

	// Block edits (pressed this frame). Window leaves them false while paused or while the camera is locked (inventory open).
	bool pick = false, breakBlock = false, place = false;
};

// One frame of inventory-screen input. Mouse in UI pixels, origin bottom-left (UIRenderer's slot space).
struct InventoryInput
{
	float mouseX = 0.0f, mouseY = 0.0f;
	bool remove = false;	// Q: drop the dragged item, else empty the hovered slot
	bool click = false;		// left click: pick up / place / swap on the hovered slot
};

class Game
{
public:
	Game() = default;

	Game(const Game&) = delete;
	Game& operator=(const Game&) = delete;

	// Spawn the player, load the inventory, apply view distance + day length.
	// This runs before the Renderer exists.
	void Init(const glm::vec3& spawnPos, const Settings& settings);

	// Load + Mesh workers
	void StartWorkers(int loadWorkerCount, int meshWorkerCount);

	// Player -> Raycast -> edits -> physics -> lighting -> streaming/autosave -> commit -> mesh sync.
	void Tick(float dt, bool paused, const GameInput& input, Camera& camera, FrameProfiler& profiler);

	// Inventory screen click, runs before drawing, so the frame shows the result. No-op while the inventory is closed.
	void UpdateInventory(const InventoryInput& input);

	// Save the inventory, stop every worker, unload (and save) all chunks. Needs the GL context (mesh delete).
	void Shutdown();

	[[nodiscard]] World& GetWorld() noexcept { return world; }
	[[nodiscard]] Player& GetPlayer() noexcept { return player; }
	[[nodiscard]] Inventory& GetInventory() noexcept { return inventory; }
	[[nodiscard]] DayNightCycle& GetDayCycle() noexcept { return dayCycle; }

	// The block under the crosshair, from this frame's Tick.
	[[nodiscard]] const RaycastHit& GetHit() const noexcept { return hit; }

	bool spectatorMode = false;

private:
	Player player;

	World world;

	DayNightCycle dayCycle;

	Inventory inventory;
	
	RaycastHit hit{};
};