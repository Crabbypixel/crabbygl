#include "core/Camera.h"
#include "core/OpenGL_3D.h"

#include "debug/FrameProfiler.h"
#include "debug/Log.h"

#include "game/Game.h"

#include "rendering/Renderer.h"
#include "rendering/UIRenderer.h"

#include "imgui/imgui_includes.h"


#include <cstdlib>
#include <exception>
#include <cmath>
#include <optional>

class Window : public OpenGL_3D
{
private:
	// Player, World, Inventory, day/night cycle, raycast + block edits.
	// World keeps a pointer to Renderer's chunk shader (SetChunkShader). Nothing draws after Destroy(), so resetting Renderer there is safe
	Game m_game;

	// All GL objects. Created in Setup(), reset in Destroy(): both on the renderer thread, context current
	std::optional<Renderer> m_renderer;

	bool openDebugWindow = true;

	// Profiler
	bool openProfiler = false;
	FrameProfiler m_profiler;

	// Jump fly
	const float DOUBLE_TAP_WINDOW = 0.3f;
	float spaceTimer = 0.0f;
	bool waitingForSecondTap = false;

public:
	bool Setup() override
	{
		// Interesting location, keep here for now: 1589 193 1813
		glm::vec3 playerSpawnPos(35.0f, 200.0f, 77.0f);
		glm::vec3 playerSpawnViewDir(0.0f, 0.0f, -1.0f);
		m_game.Init(playerSpawnPos);
		camera.Init(m_game.GetPlayer().GetPos(), playerSpawnViewDir, ScreenWidth(), ScreenHeight());

		// ----- World ------------------------------------------------
		m_game.GetWorld().SetChunkShader(m_renderer->ChunkShader());
		m_game.GetWorld().LoadAtlasTexture("assets/textures/textures.png");

		// Start load and mesh workers
		m_game.StartWorkers();

		// ImGui context + GLFW backend are created on the main thread (OpenGL_3D::Start);
		// only the GL backend belongs here, where the context is current
#ifdef __EMSCRIPTEN__
		ImGui_ImplOpenGL3_Init("#version 300 es");
#else
		ImGui_ImplOpenGL3_Init("#version 330");
#endif
		// Initialize GPU timer
		m_profiler.Init();

		return true;
	}

	bool Update(float dt) override
	{
		m_profiler.BeginFrame();

		// ImGui - new frame settings
		ImGui_ImplOpenGL3_NewFrame();
		DrainUiEvents();
		// Replaces ImGui_ImplGlfw_NewFrame() : it polls glfwGetCursorPos / glfwGetInputMode from this (non - main)
		// thread, racing glfwPollEvents, all it provided is either already queued (input) or known here
		ImGuiIO& io = ImGui::GetIO();
		io.DisplaySize = ImVec2((float)ScreenWidth(), (float)ScreenHeight());	// Window is non-resizable
		io.DeltaTime = dt > 0.0f ? dt : 1.0f / 60.0f;							// NewFrame asserts > 0
		ImGui::NewFrame();

		if (!paused)
			m_game.GetDayCycle().Update(dt);

		m_renderer->BeginFrame(m_game.GetDayCycle());

		// Get user controls
		UserControls(dt);

		// Player, raycast, edits, world physics, lighting, streaming, commit, mesh sync
		m_game.Tick(dt, paused, ReadGameInput(), camera, m_profiler);

		m_profiler.BeginDraw();

		m_renderer->DrawWorld(m_game, camera, projection);

		Inventory& inventory = m_game.GetInventory();
		m_renderer->BeginUI(inventory);

		// Inventory
		if (inventory.IsOpen())
		{
			float mouseX = GetMousePosX();
			float mouseY = ScreenHeight() - GetMousePosY();

			int inventoryMouseHoverIndex = m_renderer->DrawInventory(inventory, mouseX, mouseY);
			if (inventoryMouseHoverIndex != -1)
			{
				// Remove item if Q selected while hovering over inventory slot
				if (GetKey('Q').pressed)
				{
					if (!inventory.GetDragItem().IsEmpty())
						inventory.ClearHeld();
					else
						inventory.RemoveFromSlot(inventoryMouseHoverIndex);
				}
			}

			// If item clicked while inventory is open
			if (GetMouseButton(Mouse::LEFT).pressed)
			{
				int slot = UIRenderer::GetMouseInventorySlot(mouseX, mouseY);
				if (slot >= 0) inventory.ClickSlot(slot);
			}

			// Draw held item above all
			m_renderer->DrawHeldItem(inventory, mouseX, mouseY);
		}

		Player& player = m_game.GetPlayer();
		World& world = m_game.GetWorld();
		DayNightCycle& dayCycle = m_game.GetDayCycle();
		const RaycastHit& hit = m_game.GetHit();
		const glm::ivec3 raycastHitPos = hit.blockPos;
		glm::ivec3 playerPos = { (int)floor(player.GetPos().x), (int)floor(player.GetPos().y), (int)floor(player.GetPos().z) };

		// ----- ImGui ------------------------------------------------
		BlockType raycastHitBlock = hit.hit ? world.GetBlock(raycastHitPos.x, raycastHitPos.y, raycastHitPos.z) : BlockType::AIR;
		const TerrainGen::ColumnInfo col = world.GetTerrainGen().SampleColumn((int)std::floor(player.GetPos().x), (int)std::floor(player.GetPos().z));
		const TerrainGen::Climate climate = world.GetTerrainGen().ClimateAt((int)std::floor(player.GetPos().x), (int)std::floor(player.GetPos().z));
		glm::vec3 playerVelocity = player.GetVelocity();
		float playerSpeed = std::sqrtf(playerVelocity.x * playerVelocity.x + playerVelocity.y * playerVelocity.y + playerVelocity.z * playerVelocity.z);

		if (openDebugWindow)
		{
			ImGui::Begin("Debug Console");
			ImGui::Text("Player position: %d %d %d", (int)player.GetPos().x, (int)player.GetPos().y, (int)player.GetPos().z);
			ImGui::Text("Player speed: %.2f blocks/s", playerSpeed);
			ImGui::Text("Held item: %s", GetDef(m_game.GetInventory().GetHeldBlock()).name);
			ImGui::Text("Targeted block: %s", GetDef(raycastHitBlock).name);
			ImGui::Text("Terrain C %.2f  E %.2f  PV %.2f  offset %.1f  squash %.2f", col.continentalness, col.erosion, col.peaksValleys, col.offset, col.squash);
			ImGui::Text("Biome: %s	  T %.2f	H %.2f", TerrainGen::BiomeName(climate.biome), climate.temperature, climate.humidity);
			ImGui::Text("Chunk borders (G to toggle): %s", m_renderer->GetChunkDebug().visible ? "On" : "Off");
			ImGui::Text("Wireframe mode (J to toggle): %s", m_renderer->shouldDrawAsWireframe ? "On" : "Off");
			ImGui::Text("Advance time (L to toggle): %s", dayCycle.paused ? "Off" : "On");
			ImGui::Text("AO (H to toggle): %s", m_renderer->isAOEnabled ? "On" : "Off");
			ImGui::Text("Spectator mode (X to toggle): %s", m_game.spectatorMode ? "On" : "Off");
			ImGui::Text("'K' for Profiler Statistics");

			float solarAngle = dayCycle.CelestialAngle() * 180.0f / PI;
			if (solarAngle >= 90.0f && solarAngle <= 270.0f)
				solarAngle = 180.0f - solarAngle;
			ImGui::Text("Solar angle: %.2f degrees", solarAngle);

			static int teleportX = 0;
			static int teleportY = 0;
			static int teleportZ = 0;

			// Offsets from the current block, not absolute coordinates
			ImGui::InputInt("Offset X", &teleportX);
			ImGui::InputInt("Offset Y", &teleportY);
			ImGui::InputInt("Offset Z", &teleportZ);

			if (ImGui::Button("Teleport"))
				player.SetPos(glm::vec3(playerPos.x + teleportX, playerPos.y + teleportY, playerPos.z + teleportZ));

			ImGui::SliderFloat("Time of day", &dayCycle.time, 0.0f, 0.999f);
			ImGui::SliderFloat("Min light", &m_renderer->minLight, 0.05f, 1.0f);

			int viewDist = world.GetViewDist();
			if (ImGui::SliderInt("View distance", &viewDist, World::MIN_VIEW_DIST, World::MaxViewDist()))
				world.SetViewDistance(viewDist);

			ImGui::End();
		}

		if(openProfiler)
			m_profiler.DrawWindow();

		ImGui::Render();
		ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

		m_profiler.EndGpu();
		m_profiler.EndFrame(dt, m_game.GetWorld());

		return true;
	}

	// Map this frame's keys to game actions. Edits need an unpaused game and a free camera (inventory closed)
	GameInput ReadGameInput() const
	{
		const bool canEdit = !paused && shouldUpdateCamera;

		GameInput input;
		input.forward = GetKey('W').held;
		input.back    = GetKey('S').held;
		input.left    = GetKey('A').held;
		input.right   = GetKey('D').held;
		input.jump    = GetKey(GLFW_KEY_SPACE).held;
		input.crouch  = GetKey(GLFW_KEY_LEFT_SHIFT).held;
		input.booster = GetKey(GLFW_KEY_LEFT_CONTROL).held;

		input.pick       = canEdit && GetMouseButton(Mouse::MIDDLE).pressed;
		input.breakBlock = canEdit && GetMouseButton(Mouse::LEFT).pressed;
		input.place      = canEdit && GetMouseButton(Mouse::RIGHT).pressed;
		return input;
	}


	void UserControls(float dt)
	{
		Inventory& inventory = m_game.GetInventory();

		// Fly & jump mechanics
		{
			if (GetKey(GLFW_KEY_SPACE).pressed)
			{
				if (waitingForSecondTap)
				{
					if (spaceTimer <= DOUBLE_TAP_WINDOW)
					{
						// Double
						m_game.GetPlayer().ToggleFly();

						waitingForSecondTap = false;
						spaceTimer = DOUBLE_TAP_WINDOW + 1.0f;	// invalidate
					}
					else
					{
						// Too late -> restart as first tap
						spaceTimer = 0.0f;
					}
				}
				else
				{
					// First tap
					waitingForSecondTap = true;
					spaceTimer = 0.0f;
				}
			}

			// Fly toggle - timer update
			if (waitingForSecondTap)
			{
				spaceTimer += dt;

				if (spaceTimer > DOUBLE_TAP_WINDOW)
				{
					waitingForSecondTap = false;
				}
			}
		}

		// Toggle rendering chunk borders
		if (GetKey('G').pressed)
			m_renderer->GetChunkDebug().visible = !m_renderer->GetChunkDebug().visible;

		// Toggle player inventory
		if (GetKey('E').pressed)
		{
			// If inventory closes, dump the held item on the inventory
			if (inventory.IsOpen())
				inventory.Dump();

			// Toggle open and close
			inventory.Toggle();

			// If inventory is closed, make last mouse coords as
			// current mouse coords to avoid jump spikes
			if (!inventory.IsOpen())
			{
				camera.lastX = (float)GetMousePosX();
				camera.lastY = (float)GetMousePosY();
			}

			shouldUpdateCamera = !shouldUpdateCamera;
		}

		// Remove item from hotbar
		if (GetKey('Q').pressed && !inventory.IsOpen())
			inventory.RemoveFromSlot(inventory.GetHotbarIndex());

		// Scroll hotbar cursor
		if (GetMouseScroll() == Mouse::SCROLL_DOWN)
			inventory.Scroll(1);
		else if (GetMouseScroll() == Mouse::SCROLL_UP)
			inventory.Scroll(-1);

		// Toggle draw as wireframes or entire block
		if (GetKey('J').pressed)
			m_renderer->shouldDrawAsWireframe = !m_renderer->shouldDrawAsWireframe;

		// Toggle AO
		if (GetKey('H').pressed)
			m_renderer->isAOEnabled = !m_renderer->isAOEnabled;

		// Toggle daycycle update
		if (GetKey('L').pressed)
			m_game.GetDayCycle().paused = !m_game.GetDayCycle().paused;

		// Toggle profiler statistics
		if (GetKey('K').pressed)
			openProfiler = !openProfiler;

		// Toggle spectator mode
		if (GetKey('X').pressed)
			m_game.spectatorMode = !m_game.spectatorMode;

		if (GetKey(GLFW_KEY_F3).pressed)
			openDebugWindow = !openDebugWindow;

		RequestCursor(paused || inventory.IsOpen());
	}

	void Destroy() override
	{
		m_game.Shutdown();				// Save inventory, stop all threads & unload all chunks 
		m_profiler.Destroy();			// Destroy GPU timer's OpenGL context before OpenGL goes out of scope

		ImGui_ImplOpenGL3_Shutdown();

		// Every GL objecy of the frame, while the context is still current
		m_renderer.reset();

		// Check for any errors - debug
		ErrorLog("Window::Destroy()");

		Log::Info("Duration: {:.2f} s", timeSinceStart);
	}
};

int main()
{
	/* The single endpoint for startup failures (window, GL loader, shader, asset, framebuffer).
	 * ConstructWindow throws on the main thread; Setup() throws on the renderer thread, and
	 * Start() rethrows it here after the join. Runtime failures (disk, saves) never throw:
	 * they log and fall back where they happen */
	try
	{
		Window window;
		window.ConstructWindow(1600, 900, "CrabbyGL");
		window.Start();
	}
	catch (const std::exception& e)
	{
		Log::Error("Fatal: {}", e.what());
		return EXIT_FAILURE;
	}

	Log::Info("Goodbye!");
	return EXIT_SUCCESS;
}