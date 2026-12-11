#include "core/Camera.h"
#include "core/OpenGL_3D.h"
#include "core/Settings.h"

#include "debug/DebugUI.h"
#include "debug/FrameProfiler.h"
#include "debug/Log.h"

#include "game/Game.h"

#include "rendering/Renderer.h"

#include <cstdlib>
#include <exception>
#include <optional>

class Window : public OpenGL_3D
{
private:
	// Settings imported from config.ini file
	const Settings& m_settings;

	// Player, World, Inventory, day/night cycle, raycast + block edits.
	Game m_game;

	// All GL objects. Created in Setup(), reset in Destroy(): both on the renderer thread, context current.
	std::optional<Renderer> m_renderer;

	// ImGui debug window + profiler panel.
	DebugUI m_debugUI;
	FrameProfiler m_profiler;

	bool m_sprinting = false;

public:
	explicit Window(const Settings& settings) : m_settings(settings)
	{
		// Before Start(): the first projection matrix is built from fov.
		fov = defaultFov = settings.fov;
		camera.sensitivity = settings.mouseSensitivity;
	}

	bool Setup() override
	{
		glm::vec3 playerSpawnPos(380.0f, 91.0f, 329.0f);		// feet position
		glm::vec3 playerSpawnViewDir(0.0f, 0.0f, -1.0f);

		// Set world spawn and player camera.
		m_game.Init(playerSpawnPos, m_settings);
		camera.Init(m_game.GetPlayer().GetPos(), playerSpawnViewDir, ScreenWidth(), ScreenHeight());

		// Setup debug axes, crosshair, UI, sun, moon, shaders and framebuffer.
		m_renderer.emplace(ScreenWidth(), ScreenHeight(), uboMatrices);

		// Catch OpenGL errors during setup
		ErrorLog();

		// Set chunk renderer shader
		m_game.GetWorld().SetChunkShader(m_renderer->ChunkShader());
		m_game.GetWorld().LoadAtlasTexture("assets/textures/textures.png");

		// Start load and mesh workers
		m_game.StartWorkers(m_settings.loadWorkers, m_settings.meshWorkers);

		// Initialize UI and Profiler
		m_debugUI.Init();
		m_profiler.Init();

		return true;
	}

	bool Update(float dt) override
	{
		// Start profiler
		m_profiler.BeginFrame();

		// Replays this frame's GLFW input into ImGui, then starts the ImGui frame.
		DrainUiEvents();
		m_debugUI.NewFrame(dt, ScreenWidth(), ScreenHeight());		// new frame settings

		if (!paused)
			m_game.GetDayCycle().Update(dt);

		// Setup framebuffer (to which everything will be drawn).
		m_renderer->BeginFramebuffer(m_game.GetDayCycle());

		// Get user controls
		UserControls(dt);

		// Player, raycast, edits, world physics, lighting, streaming, commit, mesh sync.
		m_game.Tick(dt, paused, ReadGameInput(), camera, m_profiler);

		// Update inventory clicks before drawing
		m_game.UpdateInventory({ GetMousePosX(), ScreenHeight() - GetMousePosY(), GetKey('Q').pressed, GetMouseButton(Mouse::LEFT).pressed });

		// Draw the world
		m_profiler.StartRenderTimer();
		m_renderer->DrawWorld(m_game, camera, projection);

		// Inventory
		Inventory& inventory = m_game.GetInventory();
		m_renderer->BeginUI(inventory);			// draw hotbar, inventory items and cursor

		if (inventory.IsOpen())					// draw inventory if inventory is open
			m_renderer->DrawInventory(inventory, GetMousePosX(), ScreenHeight() - GetMousePosY());

		// Draw the framebuffer
		m_renderer->EndFramebuffer();

		// Debug window and profiler
		m_debugUI.Draw(m_game, *m_renderer, m_profiler);		// draw debug window and profiler (if open)
		m_profiler.EndGpuTimer();								// end GPU profiling timer
		m_profiler.EndFrame(dt, m_game.GetWorld());				// per-frame performance stats calculated at the end of every frame

		return true;
	}

	// Map this frame's keys to game actions. Edits need an unpaused game and a free camera (inventory closed).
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
		input.booster = GetKey(GLFW_KEY_LEFT_CONTROL).held || m_sprinting;

		input.pick       = canEdit && GetMouseButton(Mouse::MIDDLE).pressed;
		input.breakBlock = canEdit && GetMouseButton(Mouse::LEFT).pressed;
		input.place      = canEdit && GetMouseButton(Mouse::RIGHT).pressed;
		return input;
	}

	void UserControls(float dt)
	{
		// Jump fly
		static const float DOUBLE_TAP_WINDOW = 0.3f;
		static float spaceTimer = 0.0f;
		static bool waitingForSecondTap = false;

		Inventory& inventory = m_game.GetInventory();

		// Fly and jump mechanics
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
						// Too late -> restart as first tap.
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

		// Sprint: a second W press within the double-tap window starts sprinting, releasing W stops it.
		// Same window as the space double-tap so both feel alike.
		{
			static float wTimer = DOUBLE_TAP_WINDOW + 1.0f;		// time since the last W press; starts "expired"
			wTimer += dt;

			if (GetKey('W').pressed)
			{
				if (wTimer <= DOUBLE_TAP_WINDOW)
					m_sprinting = true;
				wTimer = 0.0f;
			}

			if (!GetKey('W').held)
				m_sprinting = false;
		}

		// Toggle rendering chunk borders
		if (GetKey('G').pressed)
			m_renderer->GetChunkDebug().visible = !m_renderer->GetChunkDebug().visible;

		// Toggle player inventory
		if (GetKey('E').pressed)
		{
			// If inventory closes, dump the held item on the inventory.
			if (inventory.IsOpen())
				inventory.Dump();

			// Toggle open and close
			inventory.Toggle();

			// If inventory is closed, make last mouse coords as
			// current mouse coords to avoid jump spikes.
			if (!inventory.IsOpen())
			{
				camera.lastX = GetMousePosX();
				camera.lastY = GetMousePosY();
			}
		}

		// Derived every frame instead of toggled: unpause (P) sets it true unconditionally,
		// so a toggle could invert it while the inventory is open.
		shouldUpdateCamera = !paused && !inventory.IsOpen();

		// Remove item from hotbar
		if (GetKey('Q').pressed && !inventory.IsOpen())
			inventory.RemoveFromSlot(inventory.GetHotbarIndex());

		// Scroll hotbar cursor
		if (GetMouseScroll() == Mouse::SCROLL_DOWN)
			inventory.Scroll(1);
		else if (GetMouseScroll() == Mouse::SCROLL_UP)
			inventory.Scroll(-1);

		// Toggle draw as wireframes or entire block.
		if (GetKey('J').pressed)
			m_renderer->shouldDrawAsWireframe = !m_renderer->shouldDrawAsWireframe;

		// Toggle AO
		if (GetKey('H').pressed)
			m_renderer->isAOEnabled = !m_renderer->isAOEnabled;

		// Toggle fog
		if (GetKey('F').pressed)
			m_renderer->isFogEnabled = !m_renderer->isFogEnabled;

		// Toggle daycycle update
		if (GetKey('L').pressed)
			m_game.GetDayCycle().paused = !m_game.GetDayCycle().paused;

		// Toggle profiler statistics
		if (GetKey('K').pressed)
			m_debugUI.openProfiler = !m_debugUI.openProfiler;

		// Toggle spectator mode
		if (GetKey('X').pressed)
			m_game.spectatorMode = !m_game.spectatorMode;

		// Toggle debug window
		if (GetKey(GLFW_KEY_F3).pressed)
			m_debugUI.openDebugWindow = !m_debugUI.openDebugWindow;

		RequestCursor(paused || inventory.IsOpen());
	}

	void Destroy() override
	{
		m_game.Shutdown();				// save inventory, stop all threads & unload all chunks
		m_profiler.Destroy();			// delete GPU timer queries while the GL context is current

		m_debugUI.Shutdown();

		// Every GL object of the frame, while the context is still current.
		m_renderer.reset();

		// Check for any errors - debug.
		ErrorLog("Window::Destroy()");

		Log::Info("Duration: {:.2f} s", timeSinceStart);
	}
};

int main()
{
	/* The single endpoint for startup failures (window, GL loader, shader, asset, framebuffer).
	 * ConstructWindow throws on the main thread; Setup() throws on the renderer thread, and
	 * Start() rethrows it here after the join. Runtime failures (disk, saves) never throw:
	 * they log and fall back where they happen. */
	try
	{
#ifdef __EMSCRIPTEN__
		// The main loop leaves Start() by unwinding, which would destroy a stack Window while the
		// browser keeps calling WebTick on it. Statics survive the unwind and live for the whole page.
		static const Settings settings = Settings::Load("config.ini");
		static Window window(settings);
#else
		const Settings settings = Settings::Load("config.ini");
		Window window(settings);
#endif
		window.ConstructWindow(settings.windowWidth, settings.windowHeight, "CrabbyGL", settings.vsync);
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