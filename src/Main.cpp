#include "rendering/GL.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "core/Camera.h"
#include "core/OpenGL_3D.h"

#include "models/VertexData.h"

#include "debug/ChunkDebug.h"
#include "debug/Profiler.h"

#include "world/Raycast.h"
#include "world/World.h"
#include "world/Chunk.h"
#include "world/BlockRegistry.h"
#include "world/LightingSystem.h"

#include "player/Player.h"
#include "player/Inventory.h"

#include "physics/WorldPhysics.h"

#include "rendering/VertexArray.h"
#include "rendering/VertexBuffer.h"
#include "rendering/BufferLayout.h"
#include "rendering/UIRenderer.h"
#include "rendering/Sun.h"
#include "world/DayNightCycle.h"

#include "imgui/imgui_includes.h"
#include "imgui/imgui_internal.h"

#include <iostream>
#include <iomanip>
#include <string>
#include <chrono>

class Window : public OpenGL_3D
{
private:
	// Axes
	VertexArray axesVAO;
	VertexBuffer<float> axesVBO;
	BufferLayout axesLayout;

	// Quad
	VertexArray quadVAO;
	VertexBuffer<float> quadVBO;
	BufferLayout quadLayout;

	// Crosshair
	VertexArray crosshairVAO;
	VertexBuffer<float> crosshairVBO;
	BufferLayout crosshairLayout;

	// Shaders
	Shader axesShader;
	Shader framebufferShader;
	Shader crosshairShader;
	Shader chunkMeshShader;
	Shader skyShader;

	// Player
	Player player;

	// World
	World world;

	// Sky
	Sun sun;
	Sun moon;
	DayNightCycle dayCycle;
	float minLight = 0.115f;

	// Chunk outlines for debugging
	ChunkDebug chunkDebug;

	// Hotbar & Inventory
	UIRenderer uiRenderer;
	Inventory inventory;

	// Framebuffer variables
	unsigned int framebuffer = 0;
	unsigned int textureColorBuffer = 0;
	unsigned int rbo = 0;

	// Jump fly
	const float DOUBLE_TAP_WINDOW = 0.3f;
	float spaceTimer = 0.0f;
	bool waitingForSecondTap = false;
	
	bool isAOEnabled = true;
	bool shouldDrawAsWireframe = false;
	bool spectatorMode = false;
	bool openDebugWindow = true;

	// Profiler
	bool openProfiler = false;

	Ring<4096> frameRing, updateRing, tickRing, gpuRing;	// Ring array data structure
	std::vector<float> frameTimeWindow;						// Vector holding the ring data (for calculating stats)
	Stats frameStats, cpuStats, tickStats, gpuStats;		// Struct containing all profiling values for this profiler
	float statsTimer = 0.0f;
	GpuTimer gpuTimer;										// To actually measure the time taken for OpenGL to draw things on the screen

	static constexpr size_t SEC_COUNT = static_cast<size_t>(Sec::Count);
	std::array<float, SEC_COUNT> secAccumulator{};			// This frame's ms per section, zeroed at frame end
	std::array<Ring<4096>, SEC_COUNT> secRings;				// Rings for each section
	std::array<Stats, SEC_COUNT> secStats;					// Stats for each section

	std::chrono::steady_clock::time_point frameT0;			// Timestamp before running the current frame
	std::chrono::steady_clock::time_point drawT0;			// Timestamp before drawing things on screen

	// Store time elapsed after running each section in the accmulator array
	float& Acc(Sec s) { return secAccumulator[static_cast<size_t>(s)]; }

	template<size_t N>
	Stats StatsOf(const Ring<N>& r) { r.CopyTo(frameTimeWindow); return ComputeStats(frameTimeWindow); }
	static float MsSince(std::chrono::steady_clock::time_point t0) { return std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count(); }

	// Profiling for load and mesh workers
	static constexpr size_t JOB_COUNT = static_cast<size_t>(Job::Count);
	std::array<Ring<2048>, JOB_COUNT> jobRings;				// Pooled across all worker threads
	std::array<Stats, JOB_COUNT> jobStats;					// Stats for worker
	std::vector<float> drained;

	std::array<float, JOB_COUNT> jobsPerSecond{};			// Jobs per second for this window
	std::array<float, JOB_COUNT> busyMs{};					// Sum of job ms this window
	float genUtil = 0.0f, meshUtil = 0.0f;
	World::QueueDepths queues;

public:
	bool Setup() override
	{
		// Interesting location, keep here for now: 1589 193 1813
		glm::vec3 playerSpawnPos(35.0f, 200.0f, 77.0f);
		glm::vec3 playerSpawnViewDir(0.0f, 0.0f, -1.0f);
		player.SetPos(playerSpawnPos);
		camera.Init(player.GetPos(), playerSpawnViewDir, ScreenWidth(), ScreenHeight());

		// Axes
		axesVAO.generate();
		axesVBO.generate(3);		// 3 floats per vertex
		axesVBO.setBuffer(sizeof(line_vertices), (const void*)line_vertices);
		axesLayout.setBufferLayout(axesVAO, axesVBO, 3, BufferType::FLOAT);
		axesShader.load("assets/shaders/Line.glsl");

		// Quad
		quadVAO.generate();
		quadVBO.generate(4);		// 4 floats per vertex
		quadVBO.setBuffer(sizeof(quadVertices), (const void*)quadVertices);
		quadLayout.setBufferLayout(quadVAO, quadVBO, 2, BufferType::FLOAT);			// 2 for NDC vertices
		quadLayout.setBufferLayout(quadVAO, quadVBO, 2, BufferType::FLOAT);			// 2 for texture coords

		// Crosshair
		crosshairVAO.generate();
		crosshairVBO.generate(2);	// 2 floats per vertex
		crosshairVBO.setBuffer(sizeof(crosshairVertices), (const void*)crosshairVertices);
		crosshairLayout.setBufferLayout(crosshairVAO, crosshairVBO, 2, BufferType::FLOAT);	// 2 for positions (NDC)
		crosshairShader.load("assets/shaders/Crosshair.glsl");

		// Chunk boundaries
		chunkDebug.Init("assets/shaders/ChunkDebug.glsl");

		// UI Renderer
		uiRenderer.Init(ScreenWidth(), ScreenHeight());
		uiRenderer.LoadIcons("assets/textures/icons.png");
		uiRenderer.LoadASCII("assets/textures/ascii.png");

		// Inventory
		if (!inventory.Load("saves/player_inventory.bin"))
			std::cout << "Error loading player inventory\n";

		// ----- World ------------------------------------------------
		chunkMeshShader.load("assets/shaders/ChunkMesh.glsl");

		world.SetChunkShader(chunkMeshShader);
		world.LoadAtlasTexture("assets/textures/textures.png");

		// ----- Sky, Sun & Moon ------------------------------------------------
		sun.Init("assets/shaders/Sun.glsl");
		moon.Init("assets/shaders/Sun.glsl");
		skyShader.load("assets/shaders/Sky.glsl");

		moon.size = 20.0f;
		moon.coreColor = glm::vec3(0.85f, 0.88f, 0.95f);	// Pale blue-white
		moon.color = glm::vec3(0.6f, 0.65f, 0.8f);			// Cool halo
		moon.haloStrength = 0.08f;

		// Spawn 4 threads for loading chunks and 4 threads for generating meshes
		// This is the optimal spot for good performance without overly increasing number of threads
		world.StartChunkLoadWorkers(4);
		world.StartMeshWorkers(4);

		// ----- Shaders ------------------------------------------------
		InitShaders();

		{
			// ----- Framebuffers ------------------------------------------------
			// Generate and bind the framebuffer
			framebufferShader.load("assets/shaders/Framebuffer.glsl");

			// Generate and bind the framebuffer
			glGenFramebuffers(1, &framebuffer);
			glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);

			// Create a texture attachment for color attachment
			glGenTextures(1, &textureColorBuffer);
			glBindTexture(GL_TEXTURE_2D, textureColorBuffer);
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, ScreenWidth(), ScreenHeight(), 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glBindTexture(GL_TEXTURE_2D, 0);
			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textureColorBuffer, 0);			// Finally attach the texture attachment to the currently bound framebuffer as color attachment

			// Create a renderbuffer object for depth and stencil attachments (as we won't be sampling these, renderbuffer is a better choice)
			glGenRenderbuffers(1, &rbo);
			glBindRenderbuffer(GL_RENDERBUFFER, rbo);
			glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, ScreenWidth(), ScreenHeight());
			glBindRenderbuffer(GL_RENDERBUFFER, 0);
			glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, rbo);				// Finally attach the renderbuffer to the currently bound framebuffer as depth & stencil attachment

			// Check if the custom framebuffer is complete
			if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
				std::cerr << "ERROR::FRAMEBUFFER:: Framebuffer is not complete!" << std::endl;

			// Bind back to the default framebuffer
			glBindFramebuffer(GL_FRAMEBUFFER, 0);

			// ------------------------------------------------------

			// ----- UBOs ------------------------------------------------
			// UBOs to unnecessarily avoid settings uniforms in shaders repeatedly
			// Bind "Matrices" uniform to binding index 0 in every shader
			glUniformBlockBinding(axesShader.getID(), glGetUniformBlockIndex(axesShader.getID(), "Matrices"), 0);
			glUniformBlockBinding(chunkMeshShader.getID(), glGetUniformBlockIndex(chunkMeshShader.getID(), "Matrices"), 0);

			ErrorLog();

			// Same for the other side
			glGenBuffers(1, &uboMatrices);
			glBindBuffer(GL_UNIFORM_BUFFER, uboMatrices);
			glBufferData(GL_UNIFORM_BUFFER, 2 * sizeof(glm::mat4), NULL, GL_STATIC_DRAW);
			glBindBuffer(GL_UNIFORM_BUFFER, 0);

			glBindBufferBase(GL_UNIFORM_BUFFER, 0, uboMatrices);
			// ------------------------------------------------------
		}

		// ImGui context + GLFW backend are created on the main thread (OpenGL_3D::Start);
		// only the GL backend belongs here, where the context is current
#ifdef __EMSCRIPTEN__
		ImGui_ImplOpenGL3_Init("#version 300 es");
#else
		ImGui_ImplOpenGL3_Init("#version 330");
#endif
		// Initialize GPU timer
		gpuTimer.Init();

		// Enable transparency
		glEnable(GL_BLEND);

		return true;
	}

	bool Update(float dt) override
	{
		frameT0 = std::chrono::steady_clock::now();

		// ImGui - new frame settings
		ImGui_ImplOpenGL3_NewFrame();
		DrainUiEvents();
		// Replaces ImGui_ImplGlfw_NewFrame() : it polls glfwGetCursorPos / glfwGetInputMode from this (non - main)
		// thread, racing glfwPollEvents, all it provided is either already queued (input) or known here
		ImGuiIO& io = ImGui::GetIO();
		io.DisplaySize = ImVec2((float)ScreenWidth(), (float)ScreenHeight());	// Window is non-resizable
		io.DeltaTime = dt > 0.0f ? dt : 1.0f / 60.0f;							// NewFrame asserts > 0
		ImGui::NewFrame();

		// Bind to the custom framebuffer
		glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);

		// Clear colorbuffer
		if (!bIsPaused)
			dayCycle.Update(dt);

		const glm::vec3 horizon = dayCycle.HorizonColor();
		glClearColor(horizon.r, horizon.g, horizon.b, 1.0f);

		// Default skycolor used before introducing day-night cycle
		//glClearColor(0.227f, 0.757f, 1.0f, 1.0f);

		// Clear depthbuffer and stencilbuffer
		glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

		// Use the depth buffer
		glEnable(GL_DEPTH_TEST);
		glDepthMask(GL_TRUE);

		// Get user controls
		UserControls(dt);

		// ----- Physics ------------------------------------------------
		if (!bIsPaused)
		{
			bool shouldUpdatePlayerMovement = !inventory.IsOpen();

			player.Update(
				dt,
				camera.front,
				GetKey('W').bHeld,
				GetKey('S').bHeld,
				GetKey('A').bHeld,
				GetKey('D').bHeld,
				GetKey(GLFW_KEY_SPACE).bHeld,
				GetKey(GLFW_KEY_LEFT_SHIFT).bHeld,
				GetKey(GLFW_KEY_LEFT_CONTROL).bHeld,
				shouldUpdatePlayerMovement,
				spectatorMode,
				world
			);

			// Camera tracks player head
			camera.position = player.EyePos();

			// Physics test - generate a gravel platform to test physics (in development - prone to bugs)
			glm::ivec2 startPos = { 0, 0 };
			int height = 60;
			int c = 2;
			if (GetKey(GLFW_KEY_LEFT_CONTROL).bHeld && GetKey('U').bPressed)
			{
				for (int x = 0; x < c; ++x)
				{
					for (int z = 0; z < c; ++z)
						world.SetBlock(startPos.x + x, height, startPos.y + z, BlockType::GRAVEL);
				}
			}

			// Debug for now
			if (GetKey(GLFW_KEY_LEFT_CONTROL).bHeld && GetKey('I').bPressed)
			{
				const BlockType testBlocks[] = {
					BlockType::SNOW,
					BlockType::ICE,
					BlockType::CLAY,
					BlockType::SANDSTONE,
					BlockType::CACTUS,
					BlockType::DEAD_BUSH,
					BlockType::FERN,
					BlockType::OXEYE_DAISY,
					BlockType::BLUE_ORCHID,
					BlockType::CORNFLOWER,
					BlockType::RED_TULIP,
					BlockType::ORANGE_TULIP,
					BlockType::WHITE_TULIP,
					BlockType::PINK_TULIP,
					BlockType::SPRUCE_LOG_X,
					BlockType::SPRUCE_LOG_Y,
					BlockType::SPRUCE_LOG_Z,
					BlockType::SPRUCE_LEAVES,
					BlockType::BIRCH_LOG_X,
					BlockType::BIRCH_LOG_Y,
					BlockType::BIRCH_LOG_Z,
					BlockType::BIRCH_LEAVES,
					BlockType::GRAVEL
				};

				const int count = sizeof(testBlocks) / sizeof(testBlocks[0]);

				// Grass platform at (0, 100, 0) wide enough for all blocks (with 1-block spacing)
				for (int x = -1; x < count * 2; ++x)
				{
					for (int z = -1; z < 3; ++z)
					{
						world.SetBlock(x, 100, z, BlockType::GRASS_BLOCK);
						world.SetBlock(x, 101, z, BlockType::AIR);
					}
				}

				// Place each test block at Y = 101, Z = 1
				for (int i = 0; i < count; ++i)
				{
					world.SetBlock(i * 2, 101, 1, testBlocks[i]);
				}
			}

		}

		// Raycast
		RaycastHit m_currentHit = RaycastDDA(camera.position, camera.front, world);
		const glm::ivec3& raycastHitPos = m_currentHit.blockPos;
		const glm::ivec3& raycastPlacePos = m_currentHit.blockPos + m_currentHit.normal;
		glm::ivec3 playerPos = { (int)floor(player.GetPos().x), (int)floor(player.GetPos().y), (int)floor(player.GetPos().z) };

		// Select block
		if (!bIsPaused && shouldUpdateCamera && GetMouseButton(Mouse::MIDDLE).bPressed && m_currentHit.hit)
		{
			BlockType picked = world.GetBlock(raycastHitPos.x, raycastHitPos.y, raycastHitPos.z);
			inventory.AddBlock(picked);
		}

		// Break block
		if (!bIsPaused && shouldUpdateCamera && GetMouseButton(Mouse::LEFT).bPressed && m_currentHit.hit)
		{
			bool isBlockBreakValid = world.BreakBlock(m_currentHit);

			if (isBlockBreakValid)
			{
				world.GetWorldPhysics().NotifyBlockChanged(raycastHitPos.x, raycastHitPos.y, raycastHitPos.z);
				world.GetLightingSystem().NotifyBlockRemoved(raycastHitPos.x, raycastHitPos.y, raycastHitPos.z);
			}
		}

		// Place block
		if (!bIsPaused && shouldUpdateCamera && GetMouseButton(Mouse::RIGHT).bPressed && (playerPos != raycastPlacePos) && (glm::ivec3(playerPos.x, playerPos.y + 1, playerPos.z) != raycastPlacePos) && m_currentHit.hit)
		{
			bool isBlockPlaceValid = world.PlaceBlock(m_currentHit, inventory.GetHeldBlock());

			if (isBlockPlaceValid)
			{
				world.GetWorldPhysics().NotifyBlockChanged(raycastPlacePos.x, raycastPlacePos.y, raycastPlacePos.z);
				world.GetLightingSystem().NotifyBlockPlaced(raycastPlacePos.x, raycastPlacePos.y, raycastPlacePos.z, inventory.GetHeldBlock());
			}
		}

		// Update world physics & world lighting
		if (!bIsPaused)
		{
			// Calculate profile for total physics updates
			const auto t0 = std::chrono::steady_clock::now();
			const int ticks = world.GetWorldPhysics().Update(dt);
			const float ms = MsSince(t0);
			Acc(Sec::Physics) += ms;

			// Calculate profile for each tick update during one physics simulation run
			for (int i = 0; i < ticks; ++i)
				tickRing.Push(ms / ticks);
		}

		{ ScopedTimer t(Acc(Sec::Lighting)); world.GetLightingSystem().Update(); }

		// ----- Rendering ------------------------------------------------
		// Update chunk streaming state based on player position:
		// - Enqueue new chunks for generation within view distance
		// - Identify chunks outside unload distance for removal
		// - Maintains streaming window around the player
		{ ScopedTimer t(Acc(Sec::Streaming)); world.UpdateChunkStreaming(player.GetPos()); world.AutosaveTick(); }

		// Promote fully generated chunks from staging into the main world: 
		// - Transfers ownership into `chunks` map (main thread)
		// - Ensures chunks become visible/usable only after complete generation
		{ ScopedTimer t(Acc(Sec::Commit)); world.CommitGeneratedChunks(); }

		// Synchronize CPU-side world state with GPU rendering:
		// - Enqueue dirty chunks for meshing
		// - Upload completed mesh data to GPU buffers
		// - Remove meshes for unloaded chunks
		{ ScopedTimer t(Acc(Sec::Sync)); world.SyncRenderer(); }

		// Check for any errors
		Debug(dt, world);

		// Timestamp time before drawing
		drawT0 = std::chrono::steady_clock::now();
		
		// Actual GPU work starts here
		gpuTimer.Begin(gpuRing);		

		// Highlight targeted block
		chunkMeshShader.use();
		if (m_currentHit.hit)
		{
			chunkMeshShader.setBool("u_isSelected", true);
			chunkMeshShader.setIvec3("u_selectedBlock", m_currentHit.blockPos);
		}
		else
			chunkMeshShader.setBool("u_isSelected", false);

		// Toggle AO
		chunkMeshShader.setBool("u_isAOEnabled", isAOEnabled);

		// ----- Sky ------------------------------------------------
		// Sky - Day/night: per-frame uniforms only, world/lighting state untouched
		const glm::vec3 lightDir = dayCycle.LightDir();
		//chunkMeshShader.setVec3("u_lightDir", lightDir);
		chunkMeshShader.setVec3("u_lightDir", glm::vec3(0.0f, -1.0f, 0.0f));
		chunkMeshShader.setFloat("u_skyFactor", dayCycle.SkyFactor());
		chunkMeshShader.setFloat("u_minLight", minLight);
		
		// Fog
		const float fogEnd = glm::max(static_cast<float>(world.GetViewDist() * CX - 24), 8.0f);
		chunkMeshShader.setVec3("u_cameraPos", camera.position);
		chunkMeshShader.setFloat("u_fogEnd", fogEnd);
		chunkMeshShader.setFloat("u_fogStart", fogEnd * 0.7f);
		chunkMeshShader.setVec3("u_zenithColor", dayCycle.ZenithColor());
		chunkMeshShader.setVec3("u_horizonColor", dayCycle.HorizonColor());
		chunkMeshShader.setVec3("u_sunDir", dayCycle.SunDir());
		chunkMeshShader.setVec4("u_sunsetColor", dayCycle.SunsetColor());

		// Sky gradient + sunset fan
		{
			// This converts camera space coords containing rotation but no translation
			const glm::mat4 skyView = glm::mat4(glm::mat3(camera.getLookAt()));

			glDisable(GL_DEPTH_TEST);
			glDepthMask(GL_FALSE);

			skyShader.use();
			skyShader.setMat4("uInvViewProj", glm::inverse(matProjection * skyView));
			skyShader.setVec3("uZenithColor", dayCycle.ZenithColor());
			skyShader.setVec3("uHorizonColor", dayCycle.HorizonColor());
			skyShader.setVec3("uSunDir", dayCycle.SunDir());
			skyShader.setVec4("uSunsetColor", dayCycle.SunsetColor());
			skyShader.setFloat("uSkyAngle", dayCycle.CelestialAngle());
			skyShader.setFloat("uStarStrength", dayCycle.StarStrength());

			quadVAO.bind();
			glDrawArrays(GL_TRIANGLES, 0, 6);

			glDepthMask(GL_TRUE);
			glEnable(GL_DEPTH_TEST);
		}

		// Draw sun & moon
		sun.Draw(camera.position, -dayCycle.SunDir());
		moon.Draw(camera.position, dayCycle.SunDir());		// Draw opposite of sun

		// Draw world
#ifndef __EMSCRIPTEN__
		// WebGL2 has no glPolygonMode: wireframe toggle is desktop-only (debug feature).
		glPolygonMode(GL_FRONT_AND_BACK, shouldDrawAsWireframe ? GL_LINE : GL_FILL);
#endif
		world.DrawAll(matProjection, camera.getLookAt());
#ifndef __EMSCRIPTEN__
		glPolygonMode(GL_FRONT_AND_BACK, GL_FILL); // restore for UI/other draws
#endif

		// Draw chunk boundaries if enabled
		chunkDebug.DrawChunkBoundary(camera.position);

		// Coordinate axis
		RenderAxis();

		// ----- UI pass ------------------------------------------------
		// Disable writing & using the depth buffer
		glDisable(GL_DEPTH_TEST);
		glDepthMask(GL_FALSE);
		glEnable(GL_BLEND);
		glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

		// Crosshair
		RenderCrosshair();

		// Hotbar
		uiRenderer.DrawHotbar();

		// Hotbar icons
		uiRenderer.DrawHotbarIcons(inventory);

		// Hotbar selector
		uiRenderer.DrawHotbarCursor(inventory.GetHotbarIndex());

		// Inventory
		if (inventory.IsOpen())
		{
			// Draw inventory screen
			uiRenderer.DrawInventory();

			// Draw items
			uiRenderer.DrawInventoryIcons(inventory);

			// Get inventory slot under mouse cursor
			int inventoryMouseHoverIndex = UIRenderer::GetMouseInventorySlot(GetMousePosX(), ScreenHeight() - GetMousePosY());
			if (inventoryMouseHoverIndex != -1)
			{
				glm::vec2 highlightPos = uiRenderer.GetInventorySlotPos(inventoryMouseHoverIndex);
				
				// Highlight the slot under the mouse cursor
				uiRenderer.DrawHighlightRect(highlightPos.x, highlightPos.y, 32, 32, glm::vec4(0.7f, 0.7f, 0.7f, 0.6f));

				// Remove item if Q selected while hovering over inventory slot
				if (GetKey('Q').bPressed)
				{
					if (!inventory.GetDragItem().IsEmpty())
						inventory.ClearHeld();
					else
						inventory.RemoveFromSlot(inventoryMouseHoverIndex);
				}
			}

			float mouseX = GetMousePosX();
			float mouseY = ScreenHeight() - GetMousePosY();

			// If item clicked while inventory is open
			if (GetMouseButton(Mouse::LEFT).bPressed)
			{
				int slot = UIRenderer::GetMouseInventorySlot(mouseX, mouseY);
				if (slot >= 0) inventory.ClickSlot(slot);
			}

			// Draw held item above all
			uiRenderer.DrawHeldItem(inventory, mouseX, mouseY);
		}

		// Write and use the depth buffer
		glDepthMask(GL_TRUE);
		glEnable(GL_DEPTH_TEST);
		glDisable(GL_BLEND);	// Disable alpha blending

		// Bind back to the default framebuffer & draw quad keeping the texture rendered in the custom framebuffer bounded
		glBindFramebuffer(GL_FRAMEBUFFER, 0);
		glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
		glClearColor(0.0f, 0.0f, 0.0f, 1.0f);

		quadVAO.bind();
		framebufferShader.use();
		framebufferShader.setInt("uScreenTexture", 0);
		glActiveTexture(GL_TEXTURE0);
		glBindTexture(GL_TEXTURE_2D, textureColorBuffer);

		glDrawArrays(GL_TRIANGLES, 0, 6);

		// ----- ImGui ------------------------------------------------
		glm::ivec2 playerChunk = World::ChunkCoord(player.GetPos().x, player.GetPos().z);
		glm::ivec3 playerLocalChunk = World::ChunkLocalCoord(player.GetPos().x, player.GetPos().y, player.GetPos().z);
		BlockType raycastHitBlock = m_currentHit.hit ? world.GetBlock(raycastHitPos.x, raycastHitPos.y, raycastHitPos.z) : BlockType::AIR;
		const TerrainGen::ColumnInfo col = world.GetTerrainGen().SampleColumn((int)std::floor(player.GetPos().x), (int)std::floor(player.GetPos().z));

		if (openDebugWindow)
		{
			ImGui::Begin("Debug Console");
			ImGui::Text("Hello World!");
			ImGui::Text("Player Position: %d %d %d", (int)player.GetPos().x, (int)player.GetPos().y, (int)player.GetPos().z);
			ImGui::Text("Held item: %s", GetDef(inventory.GetHeldBlock()).name);
			ImGui::Text("Targeted block: %s", GetDef(raycastHitBlock).name);
			ImGui::Text("Terrain C %.2f  E %.2f  PV %.2f  offset %.1f  squash %.2f", col.continentalness, col.erosion, col.peaksValleys, col.offset, col.squash);
			ImGui::Text("Chunk borders (G to toggle): %s", chunkDebug.visible ? "Enabled" : "Disabled");
			ImGui::Text("Wireframe mode (J to toggle): %s", shouldDrawAsWireframe ? "Enabled" : "Disabled");
			ImGui::Text("Advance time? (L to toggle): %s", dayCycle.paused ? "No" : "Yes");
			ImGui::Text("AO (H to toggle): %s", isAOEnabled ? "Enabled" : "Disabled");
			ImGui::Text("Spectator mode (X to toggle): %s", spectatorMode ? "True" : "False");
			ImGui::Text("'K' for Profiler Statistics");
			//ImGui::Text("Currently at chunk: %d %d", playerChunk.x, playerChunk.y);
			//ImGui::Text("Local chunk coord: %d %d", playerLocalChunk.x, playerLocalChunk.z);
			//ImGui::Text("Raycast place position: %d %d %d", raycastPlacePos.x, raycastPlacePos.y, raycastPlacePos.z);

			float solarAngle = dayCycle.CelestialAngle() * 180.0f / PI;
			if (solarAngle >= 90.0f && solarAngle <= 270.0f)
				solarAngle = 180.0f - solarAngle;
			ImGui::Text("Solar angle: %.2f degrees", solarAngle);

			static int teleportX = 0;
			static int teleportY = 0;
			static int teleportZ = 0;

			ImGui::InputInt("X", &teleportX);
			ImGui::InputInt("Y", &teleportY);
			ImGui::InputInt("Z", &teleportZ);

			if (ImGui::Button("Teleport"))
				player.SetPos(glm::vec3(playerPos.x + teleportX, playerPos.y + teleportY, playerPos.z + teleportZ));

			ImGui::SliderFloat("Time of day", &dayCycle.time, 0.0f, 0.999f);
			ImGui::SliderFloat("Min light", &minLight, 0.05f, 1.0f);

			ImGui::End();
		}

		if(openProfiler)
			DrawProfilerWindow();
		ImGui::Render();
		ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
		gpuTimer.End();

		// ----- Profiler -------------------------------------------------------------
		Acc(Sec::Draw) += MsSince(drawT0);

		frameRing.Push(dt * 1000.0f);
		updateRing.Push(MsSince(frameT0));

		// Push all time taken by each section into their respective array rings
		for (size_t i = 0; i < SEC_COUNT; ++i)
		{
			secRings[i].Push(secAccumulator[i]);
			secAccumulator[i] = 0.0f;
		}

		statsTimer += dt;
		if (statsTimer >= 0.5f)
		{
			const float windowS = statsTimer;
			statsTimer = 0.0f;

			// Get stats for each section
			frameStats = StatsOf(frameRing);
			cpuStats   = StatsOf(updateRing);
			tickStats  = StatsOf(tickRing);
			gpuStats = StatsOf(gpuRing);
			for (size_t i = 0; i < SEC_COUNT; ++i)
				secStats[i] = StatsOf(secRings[i]);

			// Calculate the time taken for each thread job type, pooled across all workers (Terrain gen, DiskLoad, Lighting or Meshing)
			for (size_t j = 0; j < JOB_COUNT; ++j)
			{
				world.JobSink(static_cast<Job>(j)).Drain(drained);

				jobsPerSecond[j] = drained.size() / windowS;		// Jobs completed per second

				// Worker-ms spent on this job type this window (all workers)
				float busy = 0.0f;
				for (float ms : drained)
				{
					busy += ms;
					jobRings[j].Push(ms);
				}

				busyMs[j] = busy;
				jobStats[j] = StatsOf(jobRings[j]);
			}

			// Calculate worker thread utilization
			auto J = [](Job j) { return static_cast<size_t>(j); };
			const float windowMs = windowS * 1000.0f;

			const int genWorkers = world.LoadWorkerCount();
			const int meshWorkers = world.MeshWorkerCount();

			genUtil = genWorkers > 0 ? (busyMs[J(Job::Terrain)] + busyMs[J(Job::DiskLoad)] + busyMs[J(Job::Light)]) / (windowMs * genWorkers) : 0.0f;
			meshUtil = meshWorkers > 0 ? busyMs[J(Job::Mesh)] / (windowMs * meshWorkers) : 0.0f;

			queues = world.GetQueueDepths();
		}

		return true;
	}

	void UserControls(float dt)
	{
		// Fly & jump mechanics
		{
			if (GetKey(GLFW_KEY_SPACE).bPressed)
			{
				if (waitingForSecondTap)
				{
					if (spaceTimer <= DOUBLE_TAP_WINDOW)
					{
						// Double
						player.ToggleFly();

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

			// Temp
			if(GetKey(GLFW_KEY_RIGHT_CONTROL).bPressed)
			{
				glm::vec3 pos = player.GetPos();
				player.SetPos(glm::vec3(pos.x, pos.y + 100.0f, pos.z));
			}
		}

		// Toggle rendering chunk borders
		if (GetKey('G').bPressed)
			chunkDebug.visible = !chunkDebug.visible;

		// Toggle player inventory
		if (GetKey('E').bPressed)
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
				camera.fLastX = (float)GetMousePosX();
				camera.fLastY = (float)GetMousePosY();
			}

			shouldUpdateCamera = !shouldUpdateCamera;
		}

		// Remove item from hotbar
		if (GetKey('Q').bPressed && !inventory.IsOpen())
			inventory.RemoveFromSlot(inventory.GetHotbarIndex());

		// Scroll hotbar cursor
		if (GetMouseScroll() == Mouse::SCROLL_DOWN)
			inventory.Scroll(1);
		else if (GetMouseScroll() == Mouse::SCROLL_UP)
			inventory.Scroll(-1);

		// Toggle draw as wireframes or entire block
		if (GetKey('J').bPressed)
			shouldDrawAsWireframe = !shouldDrawAsWireframe;

		// Toggle AO
		if (GetKey('H').bPressed)
			isAOEnabled = !isAOEnabled;

		// Toggle daycycle update
		if (GetKey('L').bPressed)
			dayCycle.paused = !dayCycle.paused;

		// Toggle profiler statistics
		if (GetKey('K').bPressed)
			openProfiler = !openProfiler;

		// Toggle spectator mode
		if (GetKey('X').bPressed)
			spectatorMode = !spectatorMode;

		if (GetKey(GLFW_KEY_F3).bPressed)
			openDebugWindow = !openDebugWindow;

		RequestCursor(bIsPaused || inventory.IsOpen());
	}

	void DrawProfilerWindow()
	{
		auto StatRow = [](const char* name, const Stats& s) {
			ImGui::TableNextRow();
			ImGui::TableNextColumn(); ImGui::TextUnformatted(name);
			for (float v : { s.mean, s.p50, s.p95, s.p99, s.p999, s.max })
			{
				ImGui::TableNextColumn();
				ImGui::Text("%.2f", v);
			}
		};

		ImGui::Begin("Profiler Statistics");
		ImGui::Text("Frames: %d", frameStats.n);
		ImGui::Text("Mean: %.2f ms (%.0f FPS)", frameStats.mean, (frameStats.mean > 0.0f) ? 1000.0f / frameStats.mean : 0.0f);

		const float chunksPerSec = jobsPerSecond[static_cast<size_t>(Job::Terrain)] + jobsPerSecond[static_cast<size_t>(Job::DiskLoad)];
		ImGui::Text("Gen:  %4.0f chunks/s  util %3.0f%%  queue %d", chunksPerSec, std::min(genUtil, 9.99f) * 100.0f, queues.load);
		ImGui::Text("Mesh: %4.0f meshes/s  util %3.0f%%  queue %d  staged %d", jobsPerSecond[static_cast<size_t>(Job::Mesh)], std::min(meshUtil, 9.99f) * 100.0f, queues.mesh, queues.meshStaged);
		ImGui::Text("Save: %4.0f chunks/s  pending %d", jobsPerSecond[static_cast<std::size_t>(Job::DiskSave)], queues.save);
		const float yMax = 66.67f; // Keeps 120, 60, 30, and 15 FPS clearly readable
		ImGui::PlotLines("##frametime", frameRing.Data(), frameRing.Count(), frameRing.Oldest(),
			nullptr, 0.0f, yMax, ImVec2(-1.0f, 100.0f));

		const ImGuiStyle& st = ImGui::GetStyle();
		const ImVec2 lo(ImGui::GetItemRectMin().x + st.FramePadding.x, ImGui::GetItemRectMin().y + st.FramePadding.y);
		const ImVec2 hi(ImGui::GetItemRectMax().x - st.FramePadding.x, ImGui::GetItemRectMax().y - st.FramePadding.y);
		ImDrawList* dl = ImGui::GetWindowDrawList();

		for (float ms : { 8.33f, 16.67f, 33.3f, 66.67f }) // 120 / 60 / 30 / 15 FPS
		{
			const float y = hi.y - (ms / yMax) * (hi.y - lo.y);
			dl->AddLine(ImVec2(lo.x, y), ImVec2(hi.x, y), IM_COL32(255, 255, 255, 50));
			char label[24];
			std::snprintf(label, sizeof(label), "%.1f ms (%.0f FPS)", ms, 1000.0f / ms);
			dl->AddText(ImVec2(lo.x + 2.0f, y), IM_COL32(255, 255, 255, 140), label);
		}

		// Red warning banner if your worst frame hit <= 1 FPS (1000 ms)
		if (frameStats.max >= 1000.0f)
		{
			dl->AddText(ImVec2(hi.x - 150.0f, lo.y + 2.0f), IM_COL32(255, 80, 80, 220), "SPIKE >= 1000ms (1 FPS)");
		}

		if (ImGui::BeginTable("stats", 7, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg))
		{
			for (const char* h : { "ms", "mean", "p50", "p95", "p99", "p99.9", "max" })
				ImGui::TableSetupColumn(h);
			ImGui::TableHeadersRow();                  // headers BEFORE any row

			StatRow("Frame", frameStats);
			StatRow("CPU (Update)", cpuStats);
			StatRow("Physics tick", tickStats);
			StatRow("GPU (draw)", gpuStats);

			static constexpr const char* SEC_NAMES[] = { "Physics", "Lighting", "Streaming", "Commit", "Sync", "Draw" };
			static_assert(std::size(SEC_NAMES) == SEC_COUNT);
			for (std::size_t i = 0; i < SEC_COUNT; ++i)
				StatRow(SEC_NAMES[i], secStats[i]);

			static constexpr const char* JOB_NAMES[] = { "Terrain gen", "Disk load", "Local light", "Mesh build", "Disk Save" };
			static_assert(std::size(JOB_NAMES) == JOB_COUNT);
			for (size_t j = 0; j < JOB_COUNT; ++j)
				StatRow(JOB_NAMES[j], jobStats[j]);

			ImGui::EndTable();
		}

		if (ImGui::Button("Reset"))
		{
			frameRing.Clear(); updateRing.Clear(); tickRing.Clear(); gpuRing.Clear();
			for (auto& r : secRings) r.Clear();

			statsTimer = 0.5f;
		}

		ImGui::End();
	}

	void InitShaders()
	{
		chunkMeshShader.use();
		// "u_lightDir" is now done by the day-night cycle
		chunkMeshShader.setVec3("u_ambient", glm::vec3(0.45f));
		chunkMeshShader.setVec3("u_diffuse", glm::vec3(0.6f));
	}

	void Debug(float dt, const World& world)
	{
		static float fDebugTimer = 0.5f;

		// Prints on the screen every 500ms
		// Nothing as of now - be happy!
		fDebugTimer += dt;

		if (fDebugTimer >= 0.5f)
		{
			fDebugTimer = 0.0f;
		}
	}

	void RenderAxis()
	{
		/*
		* Rendering process
		*	1) Bind shader
		*   2) Bind vertex array
		*   3) Activate and use shaders
		*	4) Set uniforms in shaders
		*	5) Compute model matrix
		*	6) Call glDrawElements() or glDrawArrays() to draw
		*/

		axesShader.use();
		axesVAO.bind();

		glm::mat4 matModel = glm::mat4(1.0f);
		matModel = glm::scale(matModel, glm::vec3(5.0f, 5.0f, 5.0f));
		axesShader.setMat4("matModel", matModel);

		// Increase line width
		glLineWidth(2.0f);

		// Draw axes lines
		axesShader.setVec3("uColor", 1.0f, 0.0f, 0.0f);
		glDrawArrays(GL_LINES, 0, 2);
		axesShader.setVec3("uColor", 0.0f, 1.0f, 0.0f);
		glDrawArrays(GL_LINES, 2, 2);
		axesShader.setVec3("uColor", 0.0f, 0.0f, 1.0f);
		glDrawArrays(GL_LINES, 4, 2);

		// Set line width back to normal
		glLineWidth(1.0f);
	}

	void RenderCrosshair()
	{
		glDisable(GL_DEPTH_TEST);
		glLineWidth(2.0f);

		crosshairShader.use();
		crosshairVAO.bind();
		crosshairShader.setFloat("uAspect", static_cast<float>(ScreenWidth()) / static_cast<float>(ScreenHeight()));

		glDrawArrays(GL_LINES, 0, 4);
		glEnable(GL_DEPTH_TEST);

		glLineWidth(1.0f);
	}

	void Destroy() override
	{
		if(inventory.IsOpen())
			inventory.Dump();

		if (!inventory.Save())
			std::cerr << "Error saving player inventory.\n";

		world.StopAllWorkers();			// Stop all threads
		world.UnloadChunks();			// Unload all chunks

		gpuTimer.Destroy();				// Destroy GPU timer's OpenGL context before OpenGL goes out of scope

		ImGui_ImplOpenGL3_Shutdown();

		glDeleteFramebuffers(1, &framebuffer);
		glDeleteRenderbuffers(1, &rbo);
		glDeleteTextures(1, &textureColorBuffer);

		// Check for any errors - debug
		ErrorLog("Destroy()");

		std::cout << "\nDuration: " << std::fixed << std::setprecision(2) << fTimeSinceStart << 's' << std::endl;
	}
};

int main()
{
	Window window;
	//window.ConstructWindow(1200, 675, "OpenGL");
	window.ConstructWindow(1600, 900, "OpenGL");
	window.Start();

	std::cout << "Goodbye!" << std::endl;

	return 0;
}

/*
* To be added in Github:
* Lighting: https://www.reddit.com/r/gamedev/comments/2iru8i/fast_flood_fill_lighting_in_a_blocky_voxel_game/
* Ambient Occlusion: https://0fps.net/2013/07/03/ambient-occlusion-for-minecraft-like-worlds/
* OpenGL: https://learnopengl.com/
* 
* Binary Greedy Meshing: https://www.youtube.com/watch?v=qnGoGq7DWMc
* 
* Terrain:
* https://www.youtube.com/watch?v=ob3VwY4JyzE (Mojang developer Henrik Kniberg explaining how Minecraft terrain works in a high-level)
* https://www.redblobgames.com/maps/terrain-from-noise/ (Perlin noise and world generation)
*/