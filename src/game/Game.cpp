#include "game/Game.h"

#include "debug/FrameProfiler.h"
#include "debug/Log.h"

#include "rendering/UIRenderer.h"

#include <chrono>
#include <cmath>

void Game::Init(const glm::vec3& spawnPos, const Settings& settings)
{
	player.SetPos(spawnPos);

	// Before any worker starts or the first streaming pass runs, so the first load ring already uses it.
	if (settings.viewDistance > 0)
		world.SetViewDistance(settings.viewDistance);
	dayCycle.dayLengthSec = settings.dayLength;

	// Inventory. No save file (first run, and always on web): hand out the starter kit instead.
	if (auto loaded = inventory.Load("saves/player_inventory.bin"); !loaded)
	{
		Log::Info("Inventory not loaded, giving starter kit: {}", loaded.error());
		inventory.GiveStarterKit();
	}
}

void Game::StartWorkers(int loadWorkerCount, int meshWorkerCount)
{
	world.StartChunkLoadWorkers(loadWorkerCount);
	world.StartMeshWorkers(meshWorkerCount);
}

void Game::Tick(float dt, bool paused, const GameInput& input, Camera& camera, FrameProfiler& profiler)
{
	if (!paused)
	{
		bool shouldUpdatePlayerMovement = !inventory.IsOpen();

		player.Update(
			dt,
			camera.front,
			input.forward,
			input.back,
			input.left,
			input.right,
			input.jump,
			input.crouch,
			input.booster,
			shouldUpdatePlayerMovement,
			spectatorMode,
			world
		);

		// Camera tracks player head
		camera.position = player.EyePos();
	}

	// Raycast
	hit = RaycastDDA(camera.position, camera.front, world);
	const glm::ivec3 raycastHitPos = hit.blockPos;
	const glm::ivec3 raycastPlacePos = hit.blockPos + hit.normal;
	glm::ivec3 playerPos = { (int)std::floor(player.GetPos().x), (int)std::floor(player.GetPos().y), (int)std::floor(player.GetPos().z) };

	// Select block
	if (input.pick && hit.hit)
	{
		BlockType picked = world.GetBlock(raycastHitPos.x, raycastHitPos.y, raycastHitPos.z);
		inventory.AddBlock(picked);
	}

	// Break block
	if (input.breakBlock && hit.hit)
	{
		bool isBlockBreakValid = world.BreakBlock(hit);

		// Lighting is notified inside World::SetBlock.
		if (isBlockBreakValid)
			world.GetWorldPhysics().NotifyBlockChanged(raycastHitPos.x, raycastHitPos.y, raycastHitPos.z);
	}

	// Place block
	if (input.place && (playerPos != raycastPlacePos) && (glm::ivec3(playerPos.x, playerPos.y + 1, playerPos.z) != raycastPlacePos) && hit.hit)
	{
		bool isBlockPlaceValid = world.PlaceBlock(hit, inventory.GetHeldBlock());

		// Lighting is notified inside World::SetBlock (with the oriented log type, not the held one).
		if (isBlockPlaceValid)
			world.GetWorldPhysics().NotifyBlockChanged(raycastPlacePos.x, raycastPlacePos.y, raycastPlacePos.z);
	}

	// Update world physics & world lighting.
	if (!paused)
	{
		// Calculate profile for total physics updates.
		const auto t0 = std::chrono::steady_clock::now();
		const int ticks = world.GetWorldPhysics().Update(dt);
		profiler.AddPhysics(FrameProfiler::MsSince(t0), ticks);
	}

	{ ScopedTimer t(profiler.Acc(Sec::Lighting)); world.GetLightingSystem().Update(); }

	// ----- Rendering ------------------------------------------------
	// Update chunk streaming state based on player position:
	// - Enqueue new chunks for generation within view distance
	// - Identify chunks outside unload distance for removal
	// - Maintains streaming window around the player
	{ ScopedTimer t(profiler.Acc(Sec::Streaming)); world.UpdateChunkStreaming(player.GetPos()); world.AutosaveTick(); }

	// Promote fully generated chunks from staging into the main world:
	// - Transfers ownership into `chunks` map (renderer thread)
	// - Ensures chunks become visible/usable only after complete generation
	{ ScopedTimer t(profiler.Acc(Sec::Commit)); world.CommitGeneratedChunks(); }

	// Synchronize CPU-side world state with GPU rendering:
	// - Enqueue dirty chunks for meshing
	// - Upload completed mesh data to GPU buffers
	{ ScopedTimer t(profiler.Acc(Sec::Sync)); world.SyncRenderer(); }
}

void Game::UpdateInventory(const InventoryInput& input)
{
	if (!inventory.IsOpen())
		return;

	// Get inventory slot under mouse cursor.
	int inventoryMouseHoverIndex = UIRenderer::GetMouseInventorySlot(input.mouseX, input.mouseY);
	if (inventoryMouseHoverIndex != -1)
	{
		// Remove item if Q selected while hovering over inventory slot.
		if (input.remove)
		{
			if (!inventory.GetDragItem().IsEmpty())
				inventory.ClearHeld();
			else
				inventory.RemoveFromSlot(inventoryMouseHoverIndex);
		}
	}

	// If item clicked while inventory is open.
	if (input.click)
	{
		int slot = UIRenderer::GetMouseInventorySlot(input.mouseX, input.mouseY);
		if (slot >= 0) inventory.ClickSlot(slot);
	}
}

void Game::Shutdown()
{
	if (inventory.IsOpen())
		inventory.Dump();

	if (auto saved = inventory.Save(); !saved)
		Log::Error("Saving player inventory failed: {}", saved.error());

	world.StopAllWorkers();		// stop all threads
	world.UnloadChunks();		// unload all chunks
}