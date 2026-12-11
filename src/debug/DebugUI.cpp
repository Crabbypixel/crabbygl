#include "debug/DebugUI.h"

#include "debug/FrameProfiler.h"
#include "game/Game.h"
#include "rendering/Renderer.h"
#include "world/BlockRegistry.h"

#include "imgui/imgui_includes.h"

#include <cmath>
#include <numbers>

void DebugUI::Init()
{
	// The ImGui context is created on the main thread (OpenGL_3D::Start);
	// only the GL backend belongs here, where the context is current.
#ifdef __EMSCRIPTEN__
	ImGui_ImplOpenGL3_Init("#version 300 es");
#else
	ImGui_ImplOpenGL3_Init("#version 330");
#endif
}

void DebugUI::Shutdown()
{
	ImGui_ImplOpenGL3_Shutdown();
}

void DebugUI::NewFrame(float dt, int screenWidth, int screenHeight)
{
	// ImGui - new frame settings.
	ImGui_ImplOpenGL3_NewFrame();
	// Replaces ImGui_ImplGlfw_NewFrame(): that polls glfwGetCursorPos / glfwGetInputMode, which are
	// main-thread-only, from this (non-main) thread, racing glfwPollEvents. All it provided is either
	// already queued (input) or known here.
	ImGuiIO& io = ImGui::GetIO();
	io.DisplaySize = ImVec2((float)screenWidth, (float)screenHeight);	// window is non-resizable
	io.DeltaTime = dt > 0.0f ? dt : 1.0f / 60.0f;							// NewFrame asserts > 0
	ImGui::NewFrame();
}

void DebugUI::Draw(Game& game, Renderer& renderer, FrameProfiler& profiler)
{
	Player& player = game.GetPlayer();
	World& world = game.GetWorld();
	DayNightCycle& dayCycle = game.GetDayCycle();
	const RaycastHit& hit = game.GetHit();

	const glm::ivec3 raycastHitPos = hit.blockPos;
	glm::ivec3 playerPos = { (int)floor(player.GetPos().x), (int)floor(player.GetPos().y), (int)floor(player.GetPos().z) };
	BlockType raycastHitBlock = hit.hit ? world.GetBlock(raycastHitPos.x, raycastHitPos.y, raycastHitPos.z) : BlockType::AIR;
	const TerrainGen::ColumnInfo col = world.GetTerrainGen().SampleColumn((int)std::floor(player.GetPos().x), (int)std::floor(player.GetPos().z));
	const TerrainGen::Climate climate = world.GetTerrainGen().ClimateAt((int)std::floor(player.GetPos().x), (int)std::floor(player.GetPos().z));
	glm::vec3 playerVelocity = player.GetVelocity();
	float playerSpeed = std::sqrtf(playerVelocity.x * playerVelocity.x + playerVelocity.y * playerVelocity.y + playerVelocity.z * playerVelocity.z);

	if (openDebugWindow)
	{
		// First use only (no imgui.ini entry yet, and always on web): pin to the top-left corner.
		ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_FirstUseEver);
		ImGui::Begin("Debug Console");
		ImGui::Text("Player position: %d %d %d", (int)player.GetPos().x, (int)player.GetPos().y, (int)player.GetPos().z);
		ImGui::Text("Player speed: %.2f blocks/s", playerSpeed);
		ImGui::Text("Held item: %s", GetDef(game.GetInventory().GetHeldBlock()).name);
		ImGui::Text("Targeted block: %s", GetDef(raycastHitBlock).name);
		ImGui::Text("Terrain C %.2f  E %.2f  PV %.2f  offset %.1f  squash %.2f", col.continentalness, col.erosion, col.peaksValleys, col.offset, col.squash);
		ImGui::Text("Biome: %s      T %.2f    H %.2f", TerrainGen::BiomeName(climate.biome), climate.temperature, climate.humidity);
		ImGui::Text("Chunk borders (G to toggle): %s", renderer.GetChunkDebug().visible ? "On" : "Off");
		ImGui::Text("Wireframe mode (J to toggle): %s", renderer.shouldDrawAsWireframe ? "On" : "Off");
		ImGui::Text("Advance time (L to toggle): %s", dayCycle.paused ? "Off" : "On");
		ImGui::Text("AO (H to toggle): %s", renderer.isAOEnabled ? "On" : "Off");
		ImGui::Text("Fog (F to toggle): %s", renderer.isFogEnabled ? "On" : "Off");
		ImGui::Text("Spectator mode (X to toggle): %s", game.spectatorMode ? "On" : "Off");
		ImGui::Text("Debug screen (F3 to toggle): %s", openDebugWindow ? "On" : "Off");
		ImGui::Text("'K' for Profiler Statistics");

		float solarAngle = dayCycle.CelestialAngle() * 180.0f / std::numbers::pi_v<float>;
		if (solarAngle >= 90.0f && solarAngle <= 270.0f)
			solarAngle = 180.0f - solarAngle;
		ImGui::Text("Solar angle: %.2f degrees", solarAngle);

		// Offsets from the current block, not absolute coordinates.
		ImGui::InputInt("Offset X", &teleportX);
		ImGui::InputInt("Offset Y", &teleportY);
		ImGui::InputInt("Offset Z", &teleportZ);

		if (ImGui::Button("Teleport"))
			player.SetPos(glm::vec3(playerPos.x + teleportX, playerPos.y + teleportY, playerPos.z + teleportZ));

		ImGui::SliderFloat("Time of day", &dayCycle.time, 0.0f, 0.999f);
		ImGui::SliderFloat("Min light", &renderer.minLight, 0.05f, 1.0f);

		int viewDist = world.GetViewDist();
		if (ImGui::SliderInt("View distance", &viewDist, World::MIN_VIEW_DIST, World::MaxViewDist()))
			world.SetViewDistance(viewDist);

		ImGui::End();
	}

	if (openProfiler)
		profiler.DrawWindow();

	ImGui::Render();
	ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}